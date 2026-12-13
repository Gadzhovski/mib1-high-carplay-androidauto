#!/usr/bin/env python3
"""
audio_out "iom:" output (CarPlay music -> our io-media graph -> mixer:MIX_MP1_O)
on the PC: nvplay_host feeds a WAV in real time, target/iom.c's stand-in plays
io-media and reads the FIFO at a fixed byte rate.

    iom_test.py builddir
"""
import os
import random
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


def write_wav(path, rate, ch, frames):
    with wave.open(path, "wb") as w:
        w.setnchannels(ch)
        w.setsampwidth(2)
        w.setframerate(rate)
        w.writeframes(frames)


def run(b, t, wav, bps, tag):
    out = os.path.join(t, tag + ".out")
    log = os.path.join(t, tag + ".log")
    env = dict(os.environ, IOM_MOCK_OUT=out, IOM_MOCK_LOG=log, IOM_MOCK_BPS=str(bps))
    p = subprocess.run([os.path.join(b, "nvplay_host"), "-o", "iom:MIX_MP1_O", "-f", wav],
                       env=env, capture_output=True, text=True, timeout=120)
    calls = open(log).read().splitlines() if os.path.exists(log) else []
    data = open(out, "rb").read() if os.path.exists(out) else b""
    return p, calls, data


def main():
    b = sys.argv[1]
    t = tempfile.mkdtemp(prefix="iomtest")
    rng = random.Random(7)

    # 3 s of 48 kHz stereo noise-like music, left and right different
    n = 3 * 48000
    pcm = b"".join(struct.pack("<hh", rng.randint(-20000, 20000), rng.randint(-20000, 20000)) for _ in range(n))
    src = os.path.join(t, "in48.wav")
    write_wav(src, 48000, 2, pcm)
    p, calls, data = run(b, t, src, 192000, "a")
    print(p.stdout.strip())
    names = [c.split()[0] for c in calls if not c.startswith("reader")]
    check(names == ["create", "attach_output", "attach_input", "play", "stop", "detach_input", "detach_output",
                    "destroy"], "graph calls in the MME's order (%s)" % names)
    check(any(c.startswith("create /dev/io-media/graphs/trackplayer/mibcp_nvplay_") for c in calls),
          "trackplayer graph under /dev/io-media/graphs")
    check("attach_output 100 mixer:MIX_MP1_O 1" in calls, "output = mixer:MIX_MP1_O, audio")
    check(any(c.startswith("attach_input 100 /tmp/mibcp_nvplay_") and c.endswith(".wav 1") for c in calls),
          "input = the FIFO (.wav), first input of the graph")
    hdr = data[:44]
    ok = len(hdr) == 44 and hdr[:4] == b"RIFF" and hdr[8:16] == b"WAVEfmt "
    fmt = struct.unpack("<HHIIHH", hdr[20:36]) if ok else None
    check(ok and fmt == (1, 2, 48000, 192000, 4, 16), "WAV header: PCM, 2 ch, 48 kHz, 16 bit (%s)" % (fmt,))
    check(ok and struct.unpack("<I", hdr[40:44])[0] > 3600 * 192000, "WAV data size: hours (never ends)")
    body = data[44:]
    at = body.find(pcm[:4096])
    check(at >= 0 and at % 4 == 0 and body[at:at + len(pcm)] == pcm,
          "48 kHz stereo reaches io-media bit-exact (at byte %d of %d)" % (at, len(body)))
    check(at >= 0 and body[:at].count(0) == at, "only silence before the music (prebuffer)")
    check(" 0 repeated, 0 dropped for the clock" in p.stdout, "no clock correction with equal clocks")
    check(p.returncode == 0 and "0 dropped" in p.stdout, "nvplay: every frame played, none dropped")

    # 44.1 kHz input: converted to 48 kHz once (pcm_conv), header stays 48 kHz
    n = 2 * 44100
    pcm44 = b"".join(struct.pack("<hh", int(8000 * ((i // 50) % 2 * 2 - 1)), 0) for i in range(n))
    src44 = os.path.join(t, "in44.wav")
    write_wav(src44, 44100, 2, pcm44)
    p, calls, data = run(b, t, src44, 192000, "b")
    print(p.stdout.strip())
    fmt = struct.unpack("<HHIIHH", data[20:36]) if len(data) >= 44 else None
    music = (len(data[44:].rstrip(b"\0")) - (len(data[44:]) - len(data[44:].lstrip(b"\0")))) // 4
    check(fmt == (1, 2, 48000, 192000, 4, 16) and abs(music - 96000) < 200,
          "44.1 kHz -> 48 kHz: %d frames of music (2 s = 96000)" % music)

    # car clock 3 % slower than the phone's for 10 s (real clocks: < 0.01 %):
    # frames are dropped one at a time for the clock; the queue never overflows
    n = 10 * 48000
    pcm8 = b"".join(struct.pack("<hh", rng.randint(-9000, 9000), rng.randint(-9000, 9000)) for _ in range(n))
    src8 = os.path.join(t, "in8.wav")
    write_wav(src8, 48000, 2, pcm8)
    p, calls, data = run(b, t, src8, 192000 * 0.97, "c")
    print(p.stdout.strip())
    fix = [l for l in p.stdout.splitlines() if "for the clock" in l]
    drops = int(fix[0].split(" repeated, ")[1].split()[0]) if fix else -1
    check(drops > 0, "slow car clock: single frames dropped for the clock (%d)" % drops)
    check(p.returncode == 0 and "0 dropped," in p.stdout.split("RESULT")[-1],
          "slow car clock: the queue never overflowed")
    # the WAV's data size ends (3.1 h in the car; 1 s here): a new graph takes over
    env = dict(os.environ, MIBCP_IOM_DATA_BYTES="192000", IOM_MOCK_LOG=os.path.join(t, "f.log"),
               IOM_MOCK_OUT=os.path.join(t, "f.out"), IOM_MOCK_BPS="192000")
    p = subprocess.run([os.path.join(b, "nvplay_host"), "-o", "iom:MIX_MP1_O", "-f", src],
                       env=env, capture_output=True, text=True, timeout=120)
    print(p.stdout.strip())
    calls = open(os.path.join(t, "f.log")).read().splitlines()
    creates = sum(1 for c in calls if c.startswith("create "))
    check(p.returncode == 0 and "a new io-media graph" in p.stdout and 3 <= creates <= 8 and "falling back" not in p.stdout,
          "data size reached -> a new graph, no fallback (%d graphs)" % creates)
    # run 15: a graph of ours left by a killed program holds mixer:MIX_MP1_O
    # (attach_output EIO): it is removed and the output attached again
    env = dict(os.environ, IOM_MOCK_STALE="1", IOM_MOCK_LOG=os.path.join(t, "s.log"),
               IOM_MOCK_OUT=os.path.join(t, "s.out"), IOM_MOCK_BPS="192000")
    p = subprocess.run([os.path.join(b, "nvplay_host"), "-o", "iom:MIX_MP1_O", "-f", src],
                       env=env, capture_output=True, text=True, timeout=120)
    print(p.stdout.strip())
    calls = open(os.path.join(t, "s.log")).read().splitlines()
    check(p.returncode == 0 and any(c.startswith("remove_stale trackplayer mibcp_") for c in calls)
          and "leftover graph" in p.stdout and "io-media playing" in p.stdout and "a new graph" not in p.stdout,
          "output taken by a leftover graph -> removed, music plays")
    # io-media refuses and there is no fallback (carplayd's music: stereo only):
    # a new graph every 2 s, never a mono output, the program ends normally
    env = dict(os.environ, IOM_MOCK_FAIL="1", IOM_MOCK_LOG=os.path.join(t, "g.log"))
    p = subprocess.run([os.path.join(b, "nvplay_host"), "-o", "iom:MIX_MP1_O", "-f", src],
                       env=env, capture_output=True, text=True, timeout=120)
    print(p.stdout.strip())
    calls = open(os.path.join(t, "g.log")).read().splitlines() if os.path.exists(os.path.join(t, "g.log")) else []
    creates = sum(1 for c in calls if c.startswith("create "))
    check("a new graph in 2 s" in p.stdout and creates >= 2 and "falling back" not in p.stdout and "ANN" not in p.stdout,
          "io-media refuses, no fallback -> new graphs (%d), no mono" % creates)
    # io-media refuses: the music goes on through the fallback output
    fb = os.path.join(t, "fallback.wav")
    env = dict(os.environ, IOM_MOCK_FAIL="1", IOM_MOCK_LOG=os.path.join(t, "d.log"))
    p = subprocess.run([os.path.join(b, "nvplay_host"), "-o", "iom:MIX_MP1_O|wav:%s:48000:2" % fb, "-f", src],
                       env=env, capture_output=True, text=True, timeout=120)
    print(p.stdout.strip())
    check("falling back to wav:" in p.stdout, "io-media refused -> fallback output announced")
    got = 0
    if os.path.exists(fb):
        with wave.open(fb) as w:
            got = w.getnframes()
    check(got > 2 * 48000, "fallback output got the music (%d frames of 144000)" % got)
    # no FIFO possible at all (the MIB's /tmp, run 10): fallback as well
    fb2 = os.path.join(t, "fallback2.wav")
    env = dict(os.environ, MIBCP_STREAM_DIR="/proc/nofifo", IOM_MOCK_LOG=os.path.join(t, "e.log"))
    p = subprocess.run([os.path.join(b, "nvplay_host"), "-o", "iom:MIX_MP1_O|wav:%s:48000:2" % fb2, "-f", src],
                       env=env, capture_output=True, text=True, timeout=120)
    print(p.stdout.strip())
    got = 0
    if os.path.exists(fb2):
        with wave.open(fb2) as w:
            got = w.getnframes()
    check("cannot serve the stream" in p.stdout and "falling back to wav:" in p.stdout and got > 2 * 48000,
          "stream cannot be served -> fallback output got the music (%d frames)" % got)
    p = subprocess.run([os.path.join(b, "nvplay_host"), "-o", "iom:MIX_MP1_O|bogus:x", "-f", src],
                       capture_output=True, text=True, timeout=60)
    check(p.returncode != 0 and "bad fallback" in p.stdout, "a bad fallback is refused at once")
    print("iom_test: %d failure(s)" % len(FAILS))
    return 1 if FAILS else 0


if __name__ == "__main__":
    sys.exit(main())
