#!/usr/bin/env python3
"""
nvaudio_test.py build_dir - target/audio_out.c "nv:" outputs against
tests/mocknvaudio.c (the MIB's libnvaudio.so calls as nvaudio_play makes them):
nvplay plays WAVs; the mock records what the "device" got.
"""
import os
import struct
import subprocess
import sys
import tempfile
import wave


def wav(path, rate, ch, frames, value):
    with wave.open(path, "wb") as w:
        w.setnchannels(ch)
        w.setsampwidth(2)
        w.setframerate(rate)
        w.writeframes(b"".join(struct.pack("<h", value + (i % 50)) * ch for i in range(frames)))


def main():
    b = sys.argv[1]
    fails = 0

    def check(ok, what):
        nonlocal fails
        print(("PASS " if ok else "FAIL ") + what)
        fails += 0 if ok else 1

    with tempfile.TemporaryDirectory() as t:
        env = dict(os.environ, MOCKNV_DIR=t, NVAUDIO_LIB=os.path.abspath(os.path.join(b, "libmocknvaudio.so")),
                   ASAN_OPTIONS="detect_leaks=0")
        nvplay = os.path.join(b, "nvplay_host")

        # 1. 48 kHz mono to ANN1: unchanged samples, whole 512-frame fragments
        src = os.path.join(t, "a.wav")
        wav(src, 48000, 1, 10000, 100)
        p = subprocess.run([nvplay, "-o", "nv:ann1", "-f", src], env=env, capture_output=True, text=True, timeout=60)
        out = p.stdout + p.stderr
        check(p.returncode == 0 and "RESULT nvplay: 10000 frames written, 0 dropped" in out,
              "ANN1: all 10000 frames written (%s)" % out.strip().splitlines()[-1:])
        raw = open(os.path.join(t, "ANN1.raw"), "rb").read() if os.path.exists(os.path.join(t, "ANN1.raw")) else b""
        log = open(os.path.join(t, "ANN1.log")).read() if os.path.exists(os.path.join(t, "ANN1.log")) else ""
        check(len(raw) == 20 * 512 * 2 and "bad 0" in log, "ANN1: 20 whole fragments, no rejected write (%d bytes, %s)" % (len(raw), log.strip()))
        got = struct.unpack("<%dh" % (len(raw) // 2), raw)
        want = [100 + (i % 50) for i in range(10000)]
        check(list(got[:10000]) == want and not any(got[10000:]), "ANN1: samples unchanged, tail padded with silence")
        check("frames/fragment" in out and "512" in out, "ANN1: fragment size taken from nvaudio_pcm_info")

        # 1b. a long file (frames * 48000 overflows 32 bits on ARM): everything played
        src = os.path.join(t, "long.wav")
        wav(src, 48000, 1, 158400, 7)
        p = subprocess.run([nvplay, "-o", "nv:ANN1", "-f", src], env=env, capture_output=True, text=True, timeout=60)
        check("RESULT nvplay: 158400 frames written, 0 dropped" in p.stdout, "3.3 s file: all 158400 frames written")

        # 1c. -n 5: the device is closed and opened five times in one process
        before = open(os.path.join(t, "ANN1.log")).read().count("close") if os.path.exists(os.path.join(t, "ANN1.log")) else 0
        src = os.path.join(t, "short.wav")
        wav(src, 48000, 1, 4800, 3)
        p = subprocess.run([nvplay, "-o", "nv:ANN1", "-f", src, "-n", "5"], env=env, capture_output=True, text=True, timeout=60)
        log = open(os.path.join(t, "ANN1.log")).read()
        check(p.returncode == 0 and "RESULT nvplay: 24000 frames written, 0 dropped" in p.stdout and
              log.count("close") - before == 5 and "AddressSanitizer" not in p.stdout + p.stderr,
              "-n 5: five open/close cycles, 5 x 4800 frames")

        # 2. 16 kHz mono (CarPlay nav/Siri) to ANN2: converted to 48 kHz
        src = os.path.join(t, "b.wav")
        wav(src, 16000, 1, 1600, 1000)
        p = subprocess.run([nvplay, "-o", "nv:ANN2", "-f", src], env=env, capture_output=True, text=True, timeout=60)
        raw = open(os.path.join(t, "ANN2.raw"), "rb").read() if os.path.exists(os.path.join(t, "ANN2.raw")) else b""
        check(p.returncode == 0 and 4600 * 2 <= len(raw) <= 5120 * 2, "ANN2: 16 kHz resampled to 48 kHz (%d bytes)" % len(raw))

        # 3. stereo music to MPL1 with metadata (channel mask 0xC0)
        src = os.path.join(t, "c.wav")
        wav(src, 44100, 2, 4410, 500)
        p = subprocess.run([nvplay, "-o", "nv:MPL1:48000:2", "-f", src], env=env, capture_output=True, text=True, timeout=60)
        log = open(os.path.join(t, "MPL1.log")).read() if os.path.exists(os.path.join(t, "MPL1.log")) else ""
        raw = open(os.path.join(t, "MPL1.raw"), "rb").read() if os.path.exists(os.path.join(t, "MPL1.raw")) else b""
        check(p.returncode == 0 and "bad 0" in log and len(raw) % (512 * 4) == 0 and len(raw) >= 4800 * 4,
              "MPL1: stereo with metadata, whole fragments (%s)" % log.strip())

        # 4. unsupported device: clean failure, no crash
        p = subprocess.run([nvplay, "-o", "nv:MPL2", "-f", src], env=env, capture_output=True, text=True, timeout=60)
        out = p.stdout + p.stderr
        check(p.returncode != 0 and "open failed" in out and "AddressSanitizer" not in out, "MPL2: open refused, reported")

        # 5. library missing: reported, no crash
        env2 = dict(env, NVAUDIO_LIB="/nonexistent/libnvaudio.so")
        p = subprocess.run([nvplay, "-o", "nv:ANN1", "-f", src], env=env2, capture_output=True, text=True, timeout=60)
        out = p.stdout + p.stderr
        check(p.returncode != 0 and "not usable" in out and "AddressSanitizer" not in out, "no libnvaudio: reported")
    print("nvaudio_test: %d failure(s)" % fails)
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
