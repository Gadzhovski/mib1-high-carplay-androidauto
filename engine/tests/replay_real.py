#!/usr/bin/env python3
"""
replay_real.py - a real CPC200-CCPA session (cpcapture's raw_in.bin, recorded
on the laptop with the owner's dongle and iPhone) through carplayd on the PC,
in the car's mode (own screen -o 250, the HMI's audio manager answering):
the mock USB stack serves the recorded bytes, the mock decoder takes the
video, music goes to a WAV. Checks that carplayd understands the real
dongle: the phone connects, the real video arrives and a keyframe is asked
for when the screen shows, the real music comes out bit-exact (48 kHz
stereo, no conversion).

    replay_real.py builddir capture_dir     (needs make carplayd-test first)
"""
import os
import re
import subprocess
import sys
import wave

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from carplayd_test import OwnHook  # noqa: E402

PORT = 17690


def main():
    b, cap = sys.argv[1], sys.argv[2]
    raw = os.path.join(cap, "raw_in.bin")
    wav = os.path.join(b, "replay_music.wav")
    navwav = os.path.join(b, "replay_nav.wav")
    for f in (wav, navwav, os.path.join(b, "replay_usbout.txt")):
        if os.path.exists(f):
            os.remove(f)
    # real time: the recording's average byte rate (its messages.log ends at
    # the last message, in ms since the start)
    last = [l.split()[0] for l in open(os.path.join(cap, "messages.log"), errors="replace")
            if l.strip() and l.split()[0].isdigit()]
    secs = max(5, int(last[-1]) / 1000.0) if last else 60
    bps = int(os.path.getsize(raw) / secs)
    hook = OwnHook(PORT)
    hook.start()
    dmrc = os.path.join(b, "replay_DMRCClient")
    with open(dmrc, "w") as f:  # the display switches always work here
        f.write("#!/bin/sh\nif [ \"$1\" = -gcs ]; then echo 'Contexts List:'; echo '\t0 \t\t0'; fi\nexit 0\n")
    os.chmod(dmrc, 0o755)
    env = dict(os.environ, MOCKUSB_STREAM=raw, MOCKUSB_OUTLOG=os.path.join(b, "replay_usbout.txt"),
               MOCKOMX_YUV=os.path.join(b, "mock_U10.yuv"), LD_LIBRARY_PATH=os.path.join(b, "mockgfx"),
               MOCKUSB_BPS=str(bps), MOCKUSB_KEYFRAME="1", ASAN_OPTIONS="detect_leaks=0")
    cmd = [os.path.join(b, "carplayd_host"), "-o", "250", "-M", dmrc, "-p", str(PORT), "-t", str(int(secs) + 8),
           "-s", "10", "-l", os.path.abspath(os.path.join(b, "libmockomx.so")), "-m", "none",
           "-A", "media=wav:%s:48000:2" % wav, "-A", "nav=wav:%s:48000:1" % navwav, "-A", "call=none", "-A", "siri=none",
           "-A", "alert=none"]
    p = subprocess.run(cmd, env=env, capture_output=True, text=True, timeout=int(secs) + 60)
    out = p.stdout + p.stderr
    open(os.path.join(b, "replay_real.log"), "w").write(out)
    fails = 0

    def check(ok, what):
        nonlocal fails
        print(("PASS " if ok else "FAIL ") + what)
        fails += 0 if ok else 1

    check(p.returncode in (0, 3) and "AddressSanitizer" not in out and "runtime error" not in out,
          "carplayd ran the real session cleanly (3 = no decoded frame: no keyframe after visible, see below)")
    check("phone connected: CarPlay (type 3)" in out, "the real dongle's PLUGGED understood (CarPlay)")
    res = [l for l in out.splitlines() if l.startswith("RESULT carplayd")]
    print("     " + (res[0] if res else "no RESULT line"))
    vin = int(res[0].split("video in ")[1].split()[0]) if res else 0
    check(vin > 50, "real video access units received (%d)" % vin)
    # the real dongle sends ONE keyframe per session (at the connection); the
    # replay plays it before the screen is visible, so carplayd must ask for a
    # new one (command 12; the live dongle answers in 150-250 ms, laptop test
    # 2026-11-03); the stand-in answers with the recording's keyframe
    usb = open(os.path.join(b, "replay_usbout.txt")).read()
    check("command 12" in usb, "keyframe requested when the screen became visible (command 12)")
    fed = int(res[0].split(" fed ")[1].split()[0]) if res else 0
    shown = int(res[0].split(" shown ")[1].split(",")[0]) if res else 0
    check("keyframe answer" in out and fed > 50 and shown > 50 and "picture: on screen" in out,
          "the answered keyframe -> the real video decoded and on screen (fed %d, shown %d)" % (fed, shown))
    m = re.search(r"RESULT h264wp: .* (\d+) SPS / (\d+) slices to POC type 2, (\d+) errors", out)
    check(m and int(m.group(1)) >= 1 and int(m.group(2)) >= fed and m.group(3) == "0",
          "the real stream rewritten to POC type 2 in carplayd (%s)" % (m.group(0) if m else "no h264wp line"))
    # run 21: the car's mode (window closed until the phone is there) must
    # still get the zero-copy pictures (the copy path leaks in libnvomx)
    zr = next((l for l in out.splitlines() if l.startswith("RESULT zero-copy:")), "no RESULT zero-copy")
    check("zero-copy: decoder writes into 6 EGL image buffers 800x480" in out and zr.startswith("RESULT zero-copy: used")
          and "RESULT zero-copy: refused" not in out, "the real stream in the car's mode: zero-copy used (%s)" % zr)
    # run 23 (cluster): the phone's now-playing as the dongle sends it, logged
    if "MediaData" in open(os.path.join(cap, "messages.log"), errors="replace").read():
        pm = [l for l in out.splitlines() if l.startswith("phone media: {")]
        check(bool(pm) and "Media" in pm[0], "the phone's now-playing logged (%s)" % (pm[0][:90] if pm else "none"))
        # the song to the hook for the cluster, in Latin letters, while the music plays
        songs = [l for l in hook.lines if l.startswith("CL_SONG ")]
        if any('"MediaSongName":"' in l and '"MediaSongName":""' not in l for l in pm):
            check(bool(songs) and all(all(32 <= ord(ch) < 127 for ch in l) for l in songs) and "RESULT cluster: song sent" in out,
                  "the song handed to the hook for the cluster (%s)" % (songs[0][:80] if songs else "none"))
    out = out.replace("RESULT verdict: NO_OUTPUT", "")
    src = os.path.join(cap, "audio_4_1.pcm")
    music = open(src, "rb").read() if os.path.exists(src) else b""
    got = b""
    if os.path.exists(wav):
        with wave.open(wav) as w:
            got = w.readframes(w.getnframes())
    # 1 s from 6 s before the end: in the last song (the WAV output starts over
    # whenever music starts again after a pause or a track change)
    off = max(0, len(music) - 6 * 192000) // 4 * 4
    probe = music[off:off + 192000]
    at = got.find(probe) if probe else -1
    check(bool(probe) and at >= 0 and at % 4 == 0,
          "real music bit-exact in carplayd's output (1 s of the last song found at byte %d)" % at)
    dropped = int(res[0].split("dropped ")[1].split()[0]) if res else -1
    # at most one packet: replayed at the average rate the data comes in
    # bursts, and the first packet after a resume can arrive before the HMI
    # granted the channel again (the phone fades in: inaudible). replay_ctl
    # (exact clock, instant grant) requires 0.
    check(0 <= dropped <= 4800, "at most 0.1 s of music dropped at the recording's real speed (%d frames)" % dropped)
    # navigation prompts (audio_type 2): each asks for the car's nav channel
    # (label 117) and gives it back; the voice reaches the nav output
    log = open(os.path.join(cap, "messages.log"), errors="replace").read()
    prompts = log.count("audio cmd 6 (")
    if prompts:
        reqs, rels = hook.lines.count("AM_REQ 117"), hook.lines.count("AM_REL 117")
        check(reqs == prompts and rels == prompts,
              "%d navigation prompts: label 117 requested %d times, released %d times" % (prompts, reqs, rels))
        nframes = 0
        if os.path.exists(navwav):
            with wave.open(navwav) as w:
                nframes = w.getnframes()
        check(nframes > prompts * 48000, "navigation voice played (%.1f s)" % (nframes / 48000.0))
    unknown = sorted({l.split("Unknown")[1].split()[0] for l in out.splitlines() if "Unknown (" in l})
    print("     message types carplayd does not name: %s" % (unknown or "none"))
    print("replay_real: %d failure(s)" % fails)
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
