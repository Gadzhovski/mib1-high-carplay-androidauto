#!/usr/bin/env python3
"""
target/mic_in.c through mictest_host: the car mic (mock libnvaudio SSE_REC:
6 channels at 48 kHz, a 1 kHz tone on channel 0) converted to 16 kHz mono in
20 ms packets, with a "caller" playing on the mock ANN2 at the same time.

    mic_test.py builddir
"""
import math
import os
import struct
import subprocess
import sys
import tempfile
import wave

FAILS = []


def check(ok, what):
    print(("PASS " if ok else "FAIL ") + what)
    if not ok:
        FAILS.append(what)


def tone_level(samples, rate, f):
    """amplitude of frequency f (single-bin DFT) and the total rms"""
    re = sum(v * math.cos(2 * math.pi * f * i / rate) for i, v in enumerate(samples))
    im = sum(v * math.sin(2 * math.pi * f * i / rate) for i, v in enumerate(samples))
    amp = 2 * math.hypot(re, im) / len(samples)
    rms = math.sqrt(sum(v * v for v in samples) / len(samples))
    return amp, rms


def main():
    b = sys.argv[1]
    t = tempfile.mkdtemp(prefix="mictest")
    subprocess.run(["cc", "-std=gnu99", "-O1", "-fPIC", "-shared", "-o", os.path.join(t, "libnvaudio.so"),
                    os.path.join(os.path.dirname(os.path.abspath(__file__)), "mocknvaudio.c"), "-lm"], check=True)
    caller = os.path.join(t, "caller.wav")
    with wave.open(caller, "wb") as w:
        w.setnchannels(1)
        w.setsampwidth(2)
        w.setframerate(16000)
        w.writeframes(b"".join(struct.pack("<h", int(3000 * math.sin(2 * math.pi * 440 * i / 16000)))
                               for i in range(16000)))
    env = dict(os.environ, MOCKNV_DIR=t, NVAUDIO_LIB=os.path.join(t, "libnvaudio.so"))
    out = os.path.join(t, "mic.wav")
    p = subprocess.run([os.path.join(b, "mictest_host"), "-i", "nv:SSE_REC:0", "-r", "16000", "-t", "3",
                        "-o", out, "-p", "nv:ANN2", "-f", caller], env=env, capture_output=True, text=True, timeout=60)
    print(p.stdout.strip())
    check(p.returncode == 0, "mictest ran (rc %d)" % p.returncode)
    check("mic: SSE_REC open, 48000 Hz 6 ch, channel 0, 512 frames/fragment" in p.stdout,
          "SSE_REC opened like nvaudio_rec: 48 kHz, 6 channels, channel 0")
    with wave.open(out) as w:
        fmt = (w.getnchannels(), w.getframerate(), w.getsampwidth())
        n = w.getnframes()
        data = w.readframes(n)
    check(fmt == (1, 16000, 2), "mic WAV: mono, 16 kHz, 16 bit (%s)" % (fmt,))
    check(abs(n - 3 * 16000) <= 2 * 320 + 512, "3 s recorded in whole 20 ms packets (%d frames)" % n)
    check(n % 320 == 0, "frames are whole 20 ms packets (320 at 16 kHz)")
    s = struct.unpack("<%dh" % n, data)[16000:32000]  # second 2, converter settled
    amp, rms = tone_level(s, 16000, 1000)
    check(abs(amp - 3277) < 100, "1 kHz on channel 0 arrives at -20 dBFS (amplitude %.0f of 3277)" % amp)
    check(abs(rms - amp / math.sqrt(2)) < 30, "nothing else in it: other channels and noise left out (rms %.0f)" % rms)
    ann2 = os.path.join(t, "ANN2.raw")
    check(os.path.exists(ann2) and os.path.getsize(ann2) > 48000 * 2 * 2,
          "the caller played on ANN2 meanwhile (%d bytes)" % (os.path.getsize(ann2) if os.path.exists(ann2) else 0))
    log = open(os.path.join(t, "SSE_REC.log")).read() if os.path.exists(os.path.join(t, "SSE_REC.log")) else ""
    check("bad 0" in log and "reads" in log, "every read was one whole fragment (%s)" % log.strip())

    # 8 kHz (decode type 3) and a gain of +6 dB
    p = subprocess.run([os.path.join(b, "mictest_host"), "-i", "nv:SSE_REC:0", "-r", "8000", "-g", "6", "-t", "2",
                        "-o", out], env=env, capture_output=True, text=True, timeout=60)
    with wave.open(out) as w:
        rate, n = w.getframerate(), w.getnframes()
        s = struct.unpack("<%dh" % n, w.readframes(n))[8000:16000]
    amp, _ = tone_level(s, 8000, 1000)
    check(rate == 8000 and n % 160 == 0 and abs(amp - 3277 * 2) < 200,
          "8 kHz, 20 ms packets, +6 dB gain (amplitude %.0f of %d)" % (amp, 3277 * 2))
    print("mic_test: %d failure(s)" % len(FAILS))
    return 1 if FAILS else 0


if __name__ == "__main__":
    sys.exit(main())
