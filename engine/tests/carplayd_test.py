#!/usr/bin/env python3
"""
carplayd_test.py - end-to-end test of carplayd on the PC: simulated dongle
(tests/mockusbdi.c, recorded stream), mock NVIDIA decoder (tests/mockomx.c)
and mock KD/EGL/GLES (tests/mockgfx.c), plus a fake HMI hook on TCP that
behaves like mibcp.jar (VISIBLE / TOUCH / AUDIBLE events).

    carplayd_test.py build_dir

Checks: the phone is announced to the hook and withdrawn at the end, video
reaches the screen once the HMI shows the app view, HMI touches become
dongle touch messages, media audio is requested and, once granted, written.
"""
import math
import os
import re
import struct
import socket
import subprocess
import sys
import threading
import time
import wave

PORT = 17670


class FakeHook(threading.Thread):
    """mibcp bridge stand-in: one client, records its lines, plays the HMI."""

    def __init__(self, port=None):
        super().__init__(daemon=True)
        self.lines = []
        self.srv = socket.socket()
        self.srv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        self.srv.bind(("127.0.0.1", port or PORT))
        self.srv.listen(2)

    def run(self):
        c, _ = self.srv.accept()
        self.srv.close()
        c.sendall(b"HELLO mibcp 1\n")
        f = c.makefile("rb")
        for raw in f:
            line = raw.decode().strip()
            self.lines.append(line)
            c.sendall(b"OK\n")
            if line.startswith("DEVICE"):
                # the user opens MirrorLink and launches the app (HMI side)
                c.sendall(b"EV CONNECT\nEV LAUNCH\nEV VIEWPORT 0 0 800 480\nEV VISIBLE 1\n")
                time.sleep(0.3)
                for t in ("EV TOUCH 100 100 0 255", "EV TOUCH 120 110 0 255", "EV TOUCH 120 110 0 0",
                          "EV TOUCH 700 400 0 255", "EV TOUCH 700 400 0 0"):
                    c.sendall((t + "\n").encode())
                    time.sleep(0.05)
            if line == "AUDIOREQ 0 1":
                c.sendall(b"EV AUDIBLE 0 1\n")


def main():
    b = sys.argv[1]
    hook = FakeHook()
    hook.start()
    wav = os.path.join(b, "carplayd_media.wav")
    voice = os.path.join(b, "carplayd_voice.wav")  # the "car mic" during the Siri session
    with wave.open(voice, "wb") as w:
        w.setnchannels(1)
        w.setsampwidth(2)
        w.setframerate(48000)
        w.writeframes(b"".join(struct.pack("<h", int(3000 * math.sin(2 * math.pi * 300 * i / 48000)))
                               for i in range(48000)))
    outlog = os.path.join(b, "carplayd_usbout.txt")
    for p in (wav, outlog):
        if os.path.exists(p):
            os.remove(p)
    env = dict(os.environ, MOCKUSB_STREAM=os.path.join(b, "carplayd_in.bin"), MOCKUSB_OUTLOG=outlog,
               MOCKOMX_YUV=os.path.join(b, "mock_U10.yuv"), LD_LIBRARY_PATH=os.path.join(b, "mockgfx"),
               MOCKUSB_BPS="80000", ASAN_OPTIONS="detect_leaks=0")
    vdir = os.path.join(b, "voice_rec")
    os.makedirs(vdir, exist_ok=True)
    for f in os.listdir(vdir):
        os.remove(os.path.join(vdir, f))
    cmd = [os.path.join(b, "carplayd_host"), "-p", str(PORT), "-t", "10", "-s", "2",
           "-l", os.path.abspath(os.path.join(b, "libmockomx.so")), "-A", "media=wav:%s:48000:2" % wav,
           "-m", "wav:%s:0" % voice]
    p = subprocess.run(cmd + ["-K", vdir], env=env, capture_output=True, text=True, timeout=60)
    out = p.stdout + p.stderr
    open(os.path.join(b, "carplayd_test.log"), "w").write(out)
    fails = 0

    def check(ok, what):
        nonlocal fails
        print(("PASS " if ok else "FAIL ") + what)
        fails += 0 if ok else 1

    res = [l for l in out.splitlines() if l.startswith("RESULT carplayd")]
    check(p.returncode == 0 and "ERROR: AddressSanitizer" not in out and "runtime error" not in out,
          "carplayd exits cleanly, no sanitizer findings")
    check(bool(res), "final RESULT line")
    cpu = [l for l in out.splitlines() if l.startswith("stats: cpu: process ")]
    check(bool(cpu) and all(re.search(r"process \d+ % of one core, unit \d+ % of \d+ cores busy \|", l) for l in cpu),
          "per-thread CPU line in the stats (%s)" % (cpu[-1] if cpu else "none"))
    nums = {}
    if res:
        w = res[0].replace(",", "").split()
        for i, t in enumerate(w):
            if t in ("in", "fed", "shown", "touches", "played", "dropped") and i + 1 < len(w):
                try:
                    nums.setdefault(t, int(w[i + 1]))
                except ValueError:
                    pass
    check(nums.get("fed", 0) > 100, "video fed to the decoder after VISIBLE (%s)" % nums.get("fed"))
    check(nums.get("shown", 0) > 30, "frames on screen (%s; mock decoder has 60)" % nums.get("shown"))
    dres = [l for l in out.splitlines() if l.startswith("RESULT display")]
    check("video: display thread" in out and bool(dres) and int(dres[0].split()[2]) > 30,
          "frames drawn by the display thread (default -V 1): %s" % (dres[0] if dres else "no RESULT display"))
    pic0 = [l for l in out.splitlines() if l.startswith("picture:")]
    check(bool(pic0) and "on screen" in pic0[0], "a picture on screen after showing (%s)" % (pic0[0] if pic0 else "none"))
    check(nums.get("touches", 0) == 5, "5 touch events converted (%s)" % nums.get("touches"))
    check("DEVICE iPhone (CarPlay)" in hook.lines, "phone announced to the HMI")
    check("AUDIOREQ 0 1" in hook.lines, "media audio requested from the HMI")
    check("NODEVICE" in hook.lines, "phone withdrawn at UNPLUGGED")
    usb = open(outlog).read().split() if os.path.exists(outlog) else []
    check(usb.count("05") + usb.count("0x05") + usb.count("TOUCH") >= 5 or "05" in " ".join(usb),
          "touch messages sent to the dongle")
    frames = 0
    if os.path.exists(wav):
        with wave.open(wav) as w:
            frames = w.getnframes()
            check(w.getframerate() == 48000 and w.getnchannels() == 2, "media wav 48 kHz stereo")
    check(frames > 10000, "media audio written once audible (%d frames)" % frames)
    mic = [l for l in open(outlog).read().splitlines() if l == "OUT type 0x07 len %d" % (16 + 12 + 640)] \
        if os.path.exists(outlog) else []
    check(len(mic) >= 25, "Siri: mic sent to the dongle in 20 ms packets at 16 kHz (%d packets)" % len(mic))
    check("ctl: mic on (16000 Hz)" in out and "ctl: mic off (16000 Hz)" in out, "Siri: mic on at SIRI_START, off at SIRI_STOP")
    # run 21 (Siri never answered): the log names every audio command, counts
    # the mic packets, and -K keeps exactly what the mic sent
    mk = re.search(r"mic: (\d+) packets \(([\d.]+) s of audio at 16000 Hz\) sent to the dongle", out)
    micraw = os.path.join(vdir, "mcp_mic_16000.raw")
    msize = os.path.getsize(micraw) if os.path.exists(micraw) else 0
    check("audio command SIRI_START (8" in out and "audio command SIRI_STOP (9" in out and bool(mk)
          and int(mk.group(1)) > 50 and msize == int(mk.group(1)) * 640,
          "Siri: commands named, mic packets counted, -K recorded them (%s; %d bytes)"
          % (mk.group(0) if mk else "no mic count", msize))
    check("RESULT audio in: media, decode type 4 (48000 Hz 2 ch), audio type 1:" in out,
          "audio accounting per format at the end")
    # a decoder that holds 4 frames before the first comes out (the real
    # stream's pic_order_cnt_type 0 has never been decoded in the car): the
    # picture must still come, with keyframe requests until it does
    hookh = FakeHook(PORT + 5)
    hookh.start()
    cmdh = list(cmd)
    cmdh[cmdh.index("-p") + 1] = str(PORT + 5)
    envh = dict(env, MOCKOMX_HOLD="4", MOCKUSB_OUTLOG=os.path.join(b, "carplayd_hold_usbout.txt"))
    if os.path.exists(envh["MOCKUSB_OUTLOG"]):
        os.remove(envh["MOCKUSB_OUTLOG"])
    p = subprocess.run(cmdh, env=envh, capture_output=True, text=True, timeout=60)
    outh = p.stdout + p.stderr
    pic = [l for l in outh.splitlines() if l.startswith("picture:")]
    check(p.returncode == 0 and bool(pic) and "on screen" in pic[0] and "ERROR: AddressSanitizer" not in outh,
          "decoder holding 4 frames: the picture still comes (%s)" % (pic[0] if pic else "no picture line"))

    # zero-copy (default): the decoder writes into EGL image textures; every
    # picture handed to the display thread goes back to the decoder; the
    # picture check sees a real picture (mock: the U10 frames, not black)
    zr = [l for l in out.splitlines() if l.startswith("RESULT zero-copy:")]
    m = re.search(r"RESULT zero-copy: used, (\d+) pictures, (\d+) drawn, \d+ replaced by newer, \d+ while hidden, (\d+) given back", out)
    check("video: zero-copy on" in out and "zero-copy: decoder writes into 6 EGL image buffers 800x480" in out,
          "zero-copy: on, the decoder's 800x480 buffers are EGL images")
    check(bool(m) and int(m.group(2)) > 20 and m.group(1) == m.group(3),
          "zero-copy: pictures drawn, every one given back (%s)" % (zr[0] if zr else "no RESULT zero-copy"))
    pc = re.search(r"zero-copy: picture check 1 \(frame \d+\): upper row mean (\d+) (\d+) (\d+), GL error 0x0", out)
    check(bool(pc) and sum(int(pc.group(i)) for i in (1, 2, 3)) > 30, "zero-copy: picture check shows a picture (%s)" % (pc.group(0) if pc else "none"))
    # the decoder refuses EGL images (no EGL link): the copy path by itself, picture on screen
    for k, extra, envx, want in ((9, [], {"MOCKOMX_NO_EGL": "1"}, "RESULT zero-copy: refused by the decoder - the copy path is used"),
                                 (10, ["-E", "0"], {}, "video: zero-copy off (-E 0)")):
        hookz = FakeHook(PORT + k)
        hookz.start()
        cmdz = list(cmd) + extra
        cmdz[cmdz.index("-p") + 1] = str(PORT + k)
        p = subprocess.run(cmdz, env=dict(env, **envx), capture_output=True, text=True, timeout=60)
        outz = p.stdout + p.stderr
        resz = [l for l in outz.splitlines() if l.startswith("RESULT carplayd")]
        check(p.returncode == 0 and want in outz and bool(resz) and " shown 0," not in resz[0]
              and "ERROR: AddressSanitizer" not in outz and "runtime error" not in outz,
              "zero-copy %s: the copy path shows the picture (%s)" % ("refused" if k == 9 else "off", resz[0] if resz else "no RESULT"))

    # run 18: a read whose timeout ended while data arrived lost it (framing
    # errors, broken video). The stand-in now loses data like that: carplayd
    # reads without a timeout, so nothing may be lost
    hookl = FakeHook(PORT + 4)
    hookl.start()
    cmdl = list(cmd)
    cmdl[cmdl.index("-p") + 1] = str(PORT + 4)
    p = subprocess.run(cmdl, env=dict(env, MOCKUSB_TIMEOUT_LOSS="1"), capture_output=True, text=True, timeout=60)
    outl = p.stdout + p.stderr
    resl = [l for l in outl.splitlines() if l.startswith("RESULT carplayd")]
    check(p.returncode == 0 and outl.count("framing error") == 0 and bool(resl) and " shown 0," not in resl[0],
          "USB data arriving as a read would time out: nothing lost (%d framing errors)" % outl.count("framing error"))

    # the dongle quiet for seconds (the recording ends after ~8 s) and io-usb
    # reporting timed-out reads as ABORTED: still one session, no restarts
    hooka = FakeHook(PORT + 6)
    hooka.start()
    cmda = list(cmd)
    cmda[cmda.index("-p") + 1] = str(PORT + 6)
    cmda[cmda.index("-t") + 1] = "20"
    p = subprocess.run(cmda, env=dict(env, MOCKUSB_TIMEOUT_ABORTED="1"), capture_output=True, text=True, timeout=90)
    outa = p.stdout + p.stderr
    check(p.returncode == 0 and outa.count("dongle: session started") == 1 and "ERROR: AddressSanitizer" not in outa,
          "quiet dongle, timeouts reported as aborted: one session for 20 s (%d started)"
          % outa.count("dongle: session started"))

    # demo mode (no dongle): simulated phone plays the file, tone as media audio
    hook2 = FakeHook()
    hook2.start()
    wav2 = os.path.join(b, "carplayd_demo.wav")
    if os.path.exists(wav2):
        os.remove(wav2)
    cmd = [os.path.join(b, "carplayd_host"), "-p", str(PORT), "-t", "6", "-s", "2", "-D",
           os.path.join(b, "carplayd_test.h264"), "-l", os.path.abspath(os.path.join(b, "libmockomx.so")),
           "-A", "media=wav:%s:48000:2" % wav2]
    p = subprocess.run(cmd, env=env, capture_output=True, text=True, timeout=60)
    out = p.stdout + p.stderr
    open(os.path.join(b, "carplayd_demo.log"), "w").write(out)
    check(p.returncode == 0 and "ERROR: AddressSanitizer" not in out and "runtime error" not in out,
          "demo: clean exit, no sanitizer findings")
    check("DEVICE iPhone (CarPlay)" in hook2.lines and "NODEVICE" in hook2.lines, "demo: phone announced and withdrawn")
    check(out.count("touch down") == 2 and out.count("touch up") == 2, "demo: touches logged with coordinates")
    check("touch down 1251 2087" in out, "demo: first touch at 100,100 -> 1251,2087")
    frames = 0
    if os.path.exists(wav2):
        with wave.open(wav2) as w:
            frames = w.getnframes()
    check(frames > 48000, "demo: tone played once audible (%d frames)" % frames)
    shown = [l for l in out.splitlines() if l.startswith("RESULT carplayd")]
    check(bool(shown) and " shown 0," not in shown[0], "demo: frames on screen")
    # the window cannot be made in the display thread (an NVIDIA quirk we cannot
    # see before the car): carplayd draws the proven way, the demo still runs
    hook2b = FakeHook(PORT + 3)
    hook2b.start()
    cmd2 = list(cmd[:-2])
    cmd2[cmd2.index("-p") + 1] = str(PORT + 3)
    p = subprocess.run(cmd2, env=dict(env, MOCKGFX_MAIN_ONLY="1"), capture_output=True, text=True, timeout=60)
    out = p.stdout + p.stderr
    shown = [l for l in out.splitlines() if l.startswith("RESULT carplayd")]
    check(p.returncode == 0 and "no window from the display thread" in out and bool(shown) and " shown 0," not in shown[0]
          and "ERROR: AddressSanitizer" not in out, "demo: no window in the display thread -> drawn the old way")
    own_screen_scenario(b, env, check)

    # -Q (ride supervisor after CarPlay gave up): heartbeats only, every 2 s,
    # no Open/settings/commands (laptop: the dongle then stays on and quiet)
    qlog = os.path.join(b, "carplayd_holdq_usbout.txt")
    if os.path.exists(qlog):
        os.remove(qlog)
    p = subprocess.run([os.path.join(b, "carplayd_host"), "-Q", "-t", "9"], env=dict(env, MOCKUSB_OUTLOG=qlog),
                       capture_output=True, text=True, timeout=60)
    out = p.stdout + p.stderr
    sent = open(qlog).read().splitlines() if os.path.exists(qlog) else []
    beats = [l for l in sent if l.startswith("OUT type 0xaa ")]
    check(p.returncode == 0 and "ERROR: AddressSanitizer" not in out and "runtime error" not in out
          and "RESULT hold: " in out, "hold: ends cleanly after -t (%s)" %
          ([l for l in out.splitlines() if l.startswith("RESULT hold")] or ["no RESULT"])[0])
    check(4 <= len(beats) <= 6 and len(beats) == len(sent),
          "hold: only heartbeats sent, about every 2 s (%d of %d messages)" % (len(beats), len(sent)))
    check("window" not in out and "audio" not in out and "hook" not in out,
          "hold: no screen, audio or hook touched")
    android_scenarios(b, env, check)
    early_start_scenario(b, env, check)
    decoder_pause_scenario(b, env, check, cmd)
    release_scenario(b, env, check, cmd)
    print("carplayd_test: %d failure(s)" % fails)
    return 1 if fails else 0


class OwnHook(threading.Thread):
    """mibcp stand-in for the own screen: display context, RCC audio answers,
    then touches and keys like the car sends them (runs 6/7 recordings)."""

    def __init__(self, port):
        super().__init__(daemon=True)
        self.lines = []
        self.srv = socket.socket()
        self.srv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        self.srv.bind(("127.0.0.1", port))
        self.srv.listen(2)
        self.c = None

    def send(self, line):
        if self.c:
            self.c.sendall((line + "\n").encode())

    def run(self):
        self.c, _ = self.srv.accept()
        self.srv.close()
        self.c.sendall(b"HELLO mibcp 1\nEV DM_ACTIVE_CONTEXT 0 0 0\n")
        for raw in self.c.makefile("rb"):
            line = raw.decode().strip()
            self.lines.append(line)
            self.send("OK")
            w = line.split()
            if len(w) == 2 and w[0] == "AM_REQ":
                self.send("EV AM_START %s 1" % w[1])
            elif len(w) == 2 and w[0] == "AM_FADE":
                self.send("EV AM_FADEDIN %s 1" % w[1])
            elif len(w) == 2 and w[0] == "AM_REL":
                self.send("EV AM_STOP %s 1" % w[1])


def android_scenarios(b, env, check):
    """Android Auto through the same engine (a simulated session: PLUGGED type
    5, the dongle's AndroidAuto BoxSettings, a song) and the Phones setting
    (-y): what the dongle is told, and a phone of a type not allowed ignored."""
    def run(stream, phones, port):
        hk = FakeHook(port)
        hk.start()
        log = os.path.join(b, "carplayd_android_%s_usbout.txt" % phones)
        if os.path.exists(log):
            os.remove(log)
        cmd = [os.path.join(b, "carplayd_host"), "-p", str(port), "-t", "8", "-s", "2",
               "-l", os.path.abspath(os.path.join(b, "libmockomx.so")), "-y", phones]
        p = subprocess.run(cmd, env=dict(env, MOCKUSB_STREAM=os.path.join(b, stream), MOCKUSB_OUTLOG=log),
                           capture_output=True, text=True, timeout=60)
        out = p.stdout + p.stderr
        open(os.path.join(b, "carplayd_android_%s.log" % phones), "w").write(out)
        usb = open(log).read() if os.path.exists(log) else ""
        res = [l for l in out.splitlines() if l.startswith("RESULT carplayd")]
        m = re.search(r"shown (\d+)", res[0]) if res else None
        # (no picture at all = carplayd's "no output" exit code: expected when the phone is ignored)
        clean = (p.returncode == 0 or shown_rc_ok(phones, stream)) and "AddressSanitizer" not in out \
            and "runtime error" not in out and p.returncode >= 0
        return out, usb, int(m.group(1)) if m else -1, hk, clean

    def shown_rc_ok(phones, stream):
        return (phones, stream) in (("carplay", "carplayd_in_aa.bin"), ("android", "carplayd_in.bin"))

    def told(usb, android, phone):
        """every session start: the Android side before and after Open, the
        iPhone side in Open, BoxSettings with the Android side - never another value"""
        ls = usb.splitlines()
        awm = [l for l in ls if "file /etc/android_work_mode" in l]
        opn = [l for l in ls if " phone_mode " in l]
        box = [l for l in ls if l.startswith("OUT type 0x19 ")]
        first_awm = next((i for i, l in enumerate(ls) if "file /etc/android_work_mode" in l), 10 ** 9)
        first_open = next((i for i, l in enumerate(ls) if " phone_mode " in l), -1)
        return (len(awm) >= 2 and all(l.endswith("= %d" % android) for l in awm)
                and opn and all(l.endswith("phone_mode %d" % phone) for l in opn)
                and box and all('"androidWorkMode":%d}' % android in l for l in box) and first_awm < first_open)

    out, usb, shown, hk, clean = run("carplayd_in_aa.bin", "both", PORT + 11)
    check(clean, "android: carplayd runs an Android Auto session cleanly")
    check("phones: both (dongle: iPhone side 2, Android side 1)" in out and told(usb, 1, 2),
          "android: Phones both -> the dongle gets Android side 1 (around Open), iPhone side 2")
    check("phone connected: Android Auto (type 5)" in out, "android: PLUGGED type 5 understood as Android Auto")
    check(shown > 30, "android: its picture on screen (%d frames)" % shown)
    check("DEVICE Android phone (Android Auto)" in hk.lines, "android: announced to the HMI as Android Auto")
    check('phone media: {"MediaSongName":"Test Song"' in out, "android: the phone's now-playing read")
    check("stats: dongle temperature 47 C (highest this drive 47 C)" in out, "the dongle's temperature in the stats")
    out, usb, shown, hk, clean = run("carplayd_in_aa.bin", "carplay", PORT + 12)
    check(clean and told(usb, 0, 2), "android: Phones carplay -> the dongle gets Android side 0, iPhone side 2")
    check("Android Auto (type 5) - not allowed by the Phones setting, ignored" in out and shown == 0
          and not any(l.startswith("DEVICE") for l in hk.lines),
          "android: Phones carplay -> an Android phone that connects anyway is ignored (shown %d)" % shown)
    out, usb, shown, hk, clean = run("carplayd_in.bin", "android", PORT + 13)
    check(clean and told(usb, 1, 0), "android: Phones android -> the dongle gets iPhone side 0, Android side 1")
    check("CarPlay (type 3) - not allowed by the Phones setting, ignored" in out and shown == 0,
          "android: Phones android -> an iPhone that connects anyway is ignored (shown %d)" % shown)
    p = subprocess.run([os.path.join(b, "carplayd_host"), "-y", "iphone"], capture_output=True, text=True, timeout=20)
    check(p.returncode == 2 and "-y: both, carplay or android" in p.stdout, "android: a wrong -y word refused")


def decoder_pause_scenario(b, env, check, cmd):
    """Drives 11-13 (2026-11-10, "frames missing"): the car's decoder paused
    about 1 s while the unit was busy (start, a route starting) and the 32-frame
    queue overflowed: a skipped second + a wait for a keyframe. Stand-in:
    MOCKOMX_STALL_FILE (the decoder takes no input while it exists). A pause of
    ~1 s must be caught up without a drop; a much longer one still drops and
    says how long the decoder took nothing. Since drives 17-29 (2026-11-15) the
    queue holds ~1.5 s of the rate asked from the phone (30/s here: 45), not
    96: a decoder that cannot keep up must not show pictures 3 s late."""
    import tempfile

    def run(k, start, length):
        with tempfile.TemporaryDirectory() as t:
            stall = os.path.join(t, "stall")
            hk = FakeHook(PORT + 30 + k)
            hk.start()
            c = list(cmd[:-2])
            c[c.index("-p") + 1] = str(PORT + 30 + k)
            c[c.index("-t") + 1] = "14"
            pr = subprocess.Popen(c, env=dict(env, MOCKOMX_STALL_FILE=stall), stdout=subprocess.PIPE,
                                  stderr=subprocess.STDOUT, text=True)
            time.sleep(start)
            open(stall, "w").close()
            time.sleep(length)
            os.remove(stall)
            out, _ = pr.communicate(timeout=60)
            open(os.path.join(b, "carplayd_pause_%d.log" % k), "w").write(out)
            return pr.returncode, out

    def nums(out):
        res = [l for l in out.splitlines() if l.startswith("RESULT carplayd")]
        m = re.search(r"video in (\d+) fed (\d+) shown (\d+)", res[0]) if res else None
        return tuple(int(x) for x in m.groups()) if m else (0, 0, 0)

    def clean(rc, out):
        return rc == 0 and "AddressSanitizer" not in out and "runtime error" not in out

    rc, out = run(1, 4.0, 1.0)
    vin, fed, shown = nums(out)
    most = [int(x) for x in re.findall(r"video queue most (\d+) of 45", out)]
    check(clean(rc, out) and "decoder behind" not in out and most and 16 < max(most) < 45 and fed >= vin - 40,
          "decoder pause 1 s: caught up, no frames dropped (queue most %s of 45, in %d fed %d shown %d)"
          % (max(most) if most else "?", vin, fed, shown))
    rc, out = run(2, 3.0, 7.0)
    drop = [l for l in out.splitlines() if "decoder behind" in l]
    check(clean(rc, out) and bool(drop) and re.search(r"took none for (1\.[3-9]|[2-9]\.\d) s", drop[0]) is not None,
          "decoder pause 7 s: frames dropped, a keyframe asked for (%s)" % (drop[0].strip() if drop else "no drop"))


def release_scenario(b, env, check, cmd):
    """docs/NVDEC_RESEARCH.md: the car's decoder hands a picture out only when
    the next one comes (54 ms at 30/s, 229 ms at 7/s). Stand-in:
    MOCKOMX_HOLD=1. With -r skip (-d 10: after 10 ms without a new picture)
    carplayd sends a "nothing changed" picture: the held one comes out, the
    delay drops, the extra pictures are not shown and every phone picture is."""
    def run(k, how):
        hk = FakeHook(PORT + 40 + k)
        hk.start()
        c = list(cmd[:-2])
        c[c.index("-p") + 1] = str(PORT + 40 + k)
        c[c.index("-t") + 1] = "8"
        c += ["-r", how, "-d", "10"]
        pr = subprocess.run(c, env=dict(env, MOCKOMX_HOLD="1", MOCKOMX_LOOP="1"), capture_output=True, text=True, timeout=60)
        out = pr.stdout + pr.stderr
        open(os.path.join(b, "carplayd_release_%s.log" % how), "w").write(out)
        dl = [l for l in out.splitlines() if l.startswith("stats: picture delay")]
        avg = [float(x) for x in re.findall(r"picture delay avg (\d+) ms", out)]
        res = [l for l in out.splitlines() if l.startswith("RESULT carplayd")]
        m = re.search(r"video in (\d+) fed (\d+) shown (\d+)", res[0]) if res else None
        fed, shown = (int(m.group(2)), int(m.group(3))) if m else (0, 0)
        clean = pr.returncode == 0 and "AddressSanitizer" not in out and "runtime error" not in out
        return clean, out, dl, (sum(avg) / len(avg) if avg else -1), fed, shown

    ok0, out0, dl0, avg0, fed0, shown0 = run(1, "off")
    ok1, out1, dl1, avg1, fed1, shown1 = run(2, "skip")
    sent = re.findall(r"release skip: (\d+) sent, (\d+) back, (\d+) not possible", out1)
    check(ok0 and dl0 and "release off: 0 sent" in dl0[-1] and avg0 > 30,
          "release off: picture delay measured, a picture held (avg %.0f ms)" % avg0)
    check(ok1 and "held picture released after a pause, by skip" in out1 and sent and int(sent[-1][0]) > 0
          and int(sent[-1][2]) == 0, "release skip: sent after the phone's pauses (%s)" % (dl1[-1] if dl1 else "no stats"))
    check(ok1 and 0 <= avg1 < avg0 * 0.75, "release skip: delay lower (avg %.0f ms vs %.0f ms)" % (avg1, avg0))
    # the display thread draws the newest picture only ("replaced by newer": decoded,
    # not lost; more of them on a busy PC); up to 3 still in flight when the run ends
    rp = re.search(r"RESULT zero-copy: used, \d+ pictures, \d+ drawn, (\d+) replaced by newer", out1)
    rep1 = int(rp.group(1)) if rp else 0
    check(ok1 and fed1 > 0 and fed1 - 3 <= shown1 + rep1 <= fed1 and shown1 <= fed1,
          "release skip: every phone picture shown once, the extra ones not (fed %d shown %d, %d replaced by newer)"
          % (fed1, shown1, rep1))
    c = list(cmd[:-2]) + ["-r", "fast"]
    pr = subprocess.run(c, env=env, capture_output=True, text=True, timeout=30)
    check(pr.returncode == 2 and "-r: off, aud, eoseq, eos or skip" in pr.stdout, "release: a wrong -r word refused")


def early_start_scenario(b, env, check):
    """Drives 4-7 (2026-11-06, black screen): ride mode starts carplayd before
    the HMI; the car's decoder refused Loaded -> Idle (InsufficientResources)
    while the HMI was still starting. Stand-in: MOCKOMX_BUSY_FILE exists until
    the hook (the HMI) answers. With -e the window and decoder must wait for
    the hook + settle and then show the picture; a decoder that still does not
    start ends carplayd with exit 4 (the supervisor starts it again)."""
    import tempfile

    def chk(ok, what):
        check(ok, "early start: " + what)

    with tempfile.TemporaryDirectory() as t:
        dmrc = os.path.join(t, "DMRCClient")
        with open(dmrc, "w") as f:
            f.write("#!/bin/sh\nif [ \"$1\" = -gcs ]; then echo 'Contexts List:'; fi\nexit 0\n")
        os.chmod(dmrc, 0o755)
        busy = os.path.join(t, "hmi_starting")
        open(busy, "w").close()
        port = PORT + 20
        cmd = [os.path.join(b, "carplayd_host"), "-o", "250", "-p", str(port), "-t", "14", "-s", "2", "-M", dmrc,
               "-e", "1500", "-D", os.path.join(b, "carplayd_test.h264"),
               "-l", os.path.abspath(os.path.join(b, "libmockomx.so")), "-b", "0"]
        envb = dict(env, MOCKOMX_BUSY_FILE=busy)
        p = subprocess.Popen(cmd, env=envb, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
        time.sleep(4)  # the HMI starts: no hook yet, the decoder busy
        os.remove(busy)
        hook = OwnHook(port)  # the HMI is up: its hook answers
        hook.start()
        out, _ = p.communicate(timeout=60)
        open(os.path.join(b, "carplayd_early.log"), "w").write(out)
        o = out.splitlines()
        def first(text):
            return next((i for i in range(len(o)) if text in o[i]), 10 ** 9)
        res = [l for l in o if l.startswith("RESULT carplayd")]
        chk("InsufficientResources" not in out, "the decoder not opened while the HMI starts")
        chk(first("hook bridge connected") < first("window and decoder set up now") < first("executing:") < 10 ** 9,
            "window and decoder set up after the hook answered")
        chk(bool(res) and " shown 0," not in res[0], "the picture shown (%s)" % (res[0] if res else "no RESULT"))
        chk(p.returncode in (0, 3) and "AddressSanitizer" not in out and "runtime error" not in out,
            "clean exit (rc %s)" % p.returncode)

        # the decoder still refuses after the HMI is up: no black screen kept,
        # carplayd ends with exit 4 at once (not after -t)
        open(busy, "w").close()
        hook2 = OwnHook(port + 1)
        hook2.start()
        cmd2 = list(cmd)
        cmd2[cmd2.index("-p") + 1] = str(port + 1)
        cmd2[cmd2.index("-t") + 1] = "40"
        t0 = time.time()
        p2 = subprocess.run(cmd2, env=envb, capture_output=True, text=True, timeout=60)
        o2 = p2.stdout + p2.stderr
        open(os.path.join(b, "carplayd_early_fail.log"), "w").write(o2)
        chk(p2.returncode == 4 and "the decoder did not start - carplayd ends (exit 4)" in o2 and time.time() - t0 < 30,
            "decoder refused -> carplayd ends with exit 4 in %.0f s (rc %s)" % (time.time() - t0, p2.returncode))
        chk("AddressSanitizer" not in o2 and "runtime error" not in o2, "decoder refused: no sanitizer findings")


def own_screen_scenario(b, env, check):
    """carplayd -o 250 -D: own display context, touch from KP_GESTURE, keys, nav beeps on nvaudio ANN1."""
    import tempfile

    def chk(ok, what):
        check(ok, "own: " + what)  # counted by main()'s check

    with tempfile.TemporaryDirectory() as t:
        dm_log = os.path.join(t, "dmrc.log")
        dmrc = os.path.join(t, "DMRCClient")
        state = os.path.join(t, "contexts")
        with open(dmrc, "w") as f:  # DMRCClient stand-in: -gcs lists, -dc defines, every change logged
            f.write("#!/bin/sh\n"
                    "if [ \"$1\" = -gcs ]; then echo 'Contexts List:'; i=0; for c in 0 1 2 $(cat %s 2>/dev/null); do "
                    "echo \"\t$i \t\t$c\"; i=$((i+1)); done; exit 0; fi\n"
                    "[ \"$1\" = -dc ] && echo $2 >> %s\n"
                    "if [ \"$*\" = '-sc 0' ] && [ -f %s/hang_once ]; then rm -f %s/hang_once; echo '-sc 0 HANG' >> %s; sleep 30; fi\n"
                    "echo \"$*\" >> %s\nexit 0\n" % (state, state, t, t, dm_log, dm_log))
        os.chmod(dmrc, 0o755)
        subprocess.run(["cc", "-std=gnu99", "-O1", "-fPIC", "-shared", "-o", os.path.join(t, "libnvaudio.so"),
                        os.path.join(os.path.dirname(os.path.abspath(__file__)), "mocknvaudio.c"), "-lm"], check=True)
        port = PORT + 7
        hook = OwnHook(port)
        hook.start()
        env3 = dict(env, MOCKNV_DIR=t, NVAUDIO_LIB=os.path.join(t, "libnvaudio.so"))
        last = os.path.join(t, "last_screen")
        cmd = [os.path.join(b, "carplayd_host"), "-o", "250", "-p", str(port), "-t", "22", "-s", "2", "-M", dmrc, "-J", last,
               "-D", os.path.join(b, "carplayd_test.h264"), "-l", os.path.abspath(os.path.join(b, "libmockomx.so")),
               "-A", "nav=nv:ANN1"]
        p = subprocess.Popen(cmd, env=env3, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)

        def dm():
            return open(dm_log).read().splitlines() if os.path.exists(dm_log) else []

        def wait_dm(n, secs=6):
            end = time.time() + secs
            while time.time() < end and len(dm()) < n:
                time.sleep(0.05)
            return dm()

        lines = wait_dm(2)
        chk(lines[:2] == ["-dc 250 99", "-sc 250"], "phone connected -> context 250 defined and shown (%s)" % lines)
        time.sleep(0.5)
        for g in ("13 4 400 240 0 0 0 1", "13 5 410 250 255 12 0 1", "13 3 410 250 0 0 0 1",
                  "13 4 100 100 0 0 0 1", "13 1 100 100 1 0 0 1"):
            hook.send("EV KP_GESTURE " + g)
            time.sleep(0.05)
        time.sleep(0.3)
        hook.send("EV KP_KEY 1 16 1 1")  # volume knob: stays
        hook.send("EV KP_KEY 1 16 0 1")
        time.sleep(0.3)
        chk(len(dm()) == 2, "volume knob does not leave CarPlay")
        open(os.path.join(t, "hang_once"), "w").close()  # run 8/9: DMRCClient -sc hung
        hook.send("EV KP_KEY 1 78 1 1")  # key beside the screen; the HMI does not switch this time
        hook.send("EV KP_KEY 1 78 0 1")
        time.sleep(2)
        chk(len(dm()) == 2, "MENU -> no DMRCClient of ours while the HMI switches (run 9)")
        lines = wait_dm(3)
        chk(lines[2:3] == ["-sc 0 HANG"], "no switch by the HMI in 3 s -> we switch back (DMRCClient hangs this time)")
        time.sleep(5)  # carplayd kills it after 4 s and opens the window again
        hook.send("EV KP_KEY 1 78 1 1")  # MENU again: this time the HMI switches
        hook.send("EV KP_KEY 1 78 0 1")
        time.sleep(0.3)
        hook.send("EV DM_ACTIVE_CONTEXT 0 0 0")
        time.sleep(3.5)
        chk(len(dm()) == 3, "MENU again, the HMI switched -> no DMRCClient of ours (%s)" % dm()[2:])
        hook.send("EV KP_KEY 4 36 1 1")  # hold > (right of OK)
        time.sleep(2.5)
        hook.send("EV KP_KEY 4 36 0 1")
        lines = wait_dm(4)
        chk(lines[3:4] == ["-sc 250"], "steering-wheel > held 2 s -> CarPlay again (%s)" % lines[3:])
        out, _ = p.communicate(timeout=60)
        open(os.path.join(b, "carplayd_own.log"), "w").write(out)
        lines = dm()
        chk(p.returncode in (0, 3) and "AddressSanitizer" not in out and "runtime error" not in out,
            "clean exit, no sanitizer findings (rc %s)" % p.returncode)
        chk(lines[-1:] == ["-sc 0"] and len(lines) == 5, "exit: back to the car screen (%s)" % lines)
        chk("TIMEOUT (killed after 4 s)" in out, "hanging DMRCClient killed after 4 s, carplayd went on")
        chk("start on: the screen last chosen is now the car's" in out and os.path.exists(last)
            and open(last).read().strip() == "phone",
            "start on: MENU recorded as the car's screen, > held as the phone's; the last one kept (%s)"
            % (open(last).read().strip() if os.path.exists(last) else "no file"))
        o = out.splitlines()
        def first(text, start=0):
            return next((i for i in range(start, len(o)) if text in o[i]), 10 ** 9)
        to = first("DMRCClient -sc 0 -> TIMEOUT")
        hid = first("video hidden", to)
        chk(first("window closed") < to, "window closed before the display switches back")
        chk(first("window open again", to) < hid, "switch back failed -> window open again, never a black screen (run 9)")
        chk(first("window closed", hid) < first("DMRCClient -sc 250 -> 0", hid), "HMI switched away -> our window closed")
        chk(first("window open again", hid) < first("DMRCClient -sc 250 -> 0", hid), "window open again before CarPlay is shown again")
        chk(all(lines[i] != lines[i + 1] for i in range(len(lines) - 1)), "never the same context twice in a row")
        chk(out.count("touch down") == 2 and out.count("touch move") == 1 and out.count("touch up") == 2,
            "KP_GESTURE -> 2 down, 1 move, 2 up (first 6 logged)")
        chk("touch down %d %d" % (400 * 10000 // 799, 240 * 10000 // 479) in out,
            "first touch at 400,240 scaled to 0..10000")
        chk("DEVICE" not in " ".join(hook.lines), "no MirrorLink device announced")
        hook2 = OwnHook(port + 1)
        hook2.start()
        n0 = len(dm())
        cmd2 = list(cmd)
        cmd2[cmd2.index("-p") + 1] = str(port + 1)
        cmd2[cmd2.index("-t") + 1] = "3"
        p2 = subprocess.run(cmd2 + ["-b", "0"], env=env3, capture_output=True, text=True, timeout=60)
        lines2 = dm()[n0:]
        chk(lines2 == ["-sc 250", "-sc 0"] and "context 250 already defined" in p2.stdout,
            "second carplayd in the same start: context not defined twice (%s)" % lines2)
        chk("navigation beep" not in p2.stdout and not any(l.startswith("AM_REQ") for l in hook2.lines),
            "-b 0: no beeps, no audio requests")
        # CarPlay music: the simulated phone plays a WAV; it must reach our
        # io-media graph (stand-in) on mixer:MIX_MP1_O bit-exact, with label 20
        import random
        rng = random.Random(3)
        music = b"".join(struct.pack("<hh", rng.randint(-9000, 9000), rng.randint(-9000, 9000)) for _ in range(48000 * 3))
        mw = os.path.join(t, "music.wav")
        with wave.open(mw, "wb") as w:
            w.setnchannels(2)
            w.setsampwidth(2)
            w.setframerate(48000)
            w.writeframes(music)
        hook3 = OwnHook(port + 2)
        hook3.start()
        mout, mlog = os.path.join(t, "iom_out.raw"), os.path.join(t, "iom.log")
        env4 = dict(env3, IOM_MOCK_OUT=mout, IOM_MOCK_LOG=mlog, IOM_MOCK_BPS="192000")
        cmd3 = list(cmd)
        cmd3[cmd3.index("-p") + 1] = str(port + 2)
        cmd3[cmd3.index("-t") + 1] = "6"
        p3 = subprocess.run(cmd3 + ["-b", "0", "-X", mw], env=env4, capture_output=True, text=True, timeout=60)
        o3 = p3.stdout
        open(os.path.join(b, "carplayd_music.log"), "w").write(o3)
        calls = open(mlog).read() if os.path.exists(mlog) else ""
        got = open(mout, "rb").read() if os.path.exists(mout) else b""
        # from 1 s into the first loop (its very start may come before the
        # channel is audible): 2 s that end before the clock correction may
        # start (IOM_SETTLE_S 3 s) - under load it rightly drops single frames later
        at = got.find(music[192000:196096])
        chk("AM_REQ 20" in hook3.lines and "AM_FADE 20" in hook3.lines, "music: label 20 asked for and faded in")
        chk("attach_output 100 mixer:MIX_MP1_O 1" in calls and "io-media playing" in o3,
            "music: our io-media graph plays into mixer:MIX_MP1_O")
        chk(at > 0 and got[at:at + 48000 * 4 * 2] == music[192000:192000 + 48000 * 4 * 2],
            "music: 2 s of the phone's 48 kHz stereo arrive bit-exact (at byte %d of %d)" % (at, len(got)))
        chk("falling back" not in o3, "music: no fallback while io-media plays")
        reqs = [l for l in hook.lines if l.startswith(("AM_REQ", "AM_REL", "AM_FADE"))]
        chk("AM_REQ 117" in reqs and "AM_FADE 117" in reqs and "AM_REL 117" in reqs, "nav beeps: label 117 requested and released")
        raw = os.path.join(t, "ANN1.raw")
        log = open(os.path.join(t, "ANN1.log")).read() if os.path.exists(os.path.join(t, "ANN1.log")) else ""
        size = os.path.getsize(raw) if os.path.exists(raw) else 0
        chk(size >= 2 * 48000 * 2 * 0.3 and "bad 0" in log, "nav beeps reached nvaudio ANN1 (%d bytes, %s)" % (size, log.strip()))

        # ride 1: Siri too quiet -> own screen default +6 dB: the dongle stream's
        # Siri voice (440 Hz at 3000, rms 2121) comes out ~2x, nothing limited, logged
        siri_wav = os.path.join(t, "siri.wav")
        h9 = OwnHook(PORT + 24)
        h9.start()
        c9 = [os.path.join(b, "carplayd_host"), "-o", "250", "-p", str(PORT + 24), "-t", "12", "-s", "2", "-M", dmrc,
              "-l", os.path.abspath(os.path.join(b, "libmockomx.so")), "-b", "0", "-m", "none",
              "-A", "siri=wav:%s:16000:1" % siri_wav, "-A", "media=none", "-A", "nav=none"]
        p9 = subprocess.run(c9, env=env3, capture_output=True, text=True, timeout=90)
        o9 = p9.stdout + p9.stderr
        open(os.path.join(b, "carplayd_siri.log"), "w").write(o9)
        srms = 0.0
        if os.path.exists(siri_wav):
            with wave.open(siri_wav) as w:
                raw = w.readframes(w.getnframes())
            vals = struct.unpack("<%dh" % (len(raw) // 2), raw)
            loud = [v for v in vals if v != 0]
            srms = math.sqrt(sum(v * v for v in loud) / len(loud)) if loud else 0.0
        lv = re.search(r"audio siri: level ([-\d.]+) dBFS rms, peak (\d+), gain \+6\.0 dB, (\d+) samples softly limited", o9)
        chk(p9.returncode == 0 and 4100 < srms < 4400 and bool(lv) and lv.group(3) == "0" and 5900 <= int(lv.group(2)) <= 6000,
            "Siri +6 dB by default: rms %.0f (was 2121), %s" % (srms, lv.group(0) if lv else "no level line"))

        # a big boost is limited softly, never wraps or clips hard
        h10 = OwnHook(PORT + 25)
        h10.start()
        c10 = list(c9)
        c10[c10.index("-p") + 1] = str(PORT + 25)
        os.remove(siri_wav) if os.path.exists(siri_wav) else None
        p10 = subprocess.run(c10 + ["-g", "siri=20"], env=env3, capture_output=True, text=True, timeout=90)
        o10 = p10.stdout + p10.stderr
        peak = 0
        if os.path.exists(siri_wav):
            with wave.open(siri_wav) as w:
                raw = w.readframes(w.getnframes())
            vals = struct.unpack("<%dh" % (len(raw) // 2), raw)
            peak = max(abs(v) for v in vals) if vals else 0
        lv = re.search(r"audio siri: level [-\d.]+ dBFS rms, peak (\d+), gain \+20\.0 dB, (\d+) samples softly limited", o10)
        chk(bool(lv) and int(lv.group(2)) > 0 and 26000 < peak <= 32767 and int(lv.group(1)) == peak,
            "Siri +20 dB: softly limited, peak %d <= 32767 (%s)" % (peak, lv.group(0) if lv else "no level line"))

        # run 22: after the car's MEDIA source (the iPhone over Bluetooth) the
        # car's a2dp_player kept the music mixer: EIO for our graph. After two
        # failures carplayd stops (only) that player; the music plays
        h8 = OwnHook(PORT + 23)
        h8.start()
        mlog8 = os.path.join(t, "iom8.log")
        if os.path.exists(mlog8):
            os.remove(mlog8)
        c8 = list(cmd)
        c8[c8.index("-p") + 1] = str(PORT + 23)
        c8[c8.index("-t") + 1] = "12"
        p8 = subprocess.run(c8 + ["-b", "0", "-X", mw], env=dict(env4, IOM_MOCK_A2DP="1", IOM_MOCK_LOG=mlog8),
                            capture_output=True, text=True, timeout=90)
        o8 = p8.stdout + p8.stderr
        open(os.path.join(b, "carplayd_a2dp.log"), "w").write(o8)
        calls8 = open(mlog8).read() if os.path.exists(mlog8) else ""
        chk(p8.returncode == 0 and "io-media graphs now: a2dp_player/mock_bt" in o8
            and "the car's Bluetooth player held the music mixer - stopped 1 graph(s)" in o8
            and "stop_graphs a2dp_player" in calls8 and "io-media playing" in o8,
            "music after the car's Bluetooth source: its player stopped, CarPlay music plays")

        # run 21: in the car's mode the window is closed when the decoder
        # sets up (176x144, before the phone); the NVIDIA driver makes no
        # texture without a current context, so zero-copy was refused for the
        # session. The context now stays current on a small pbuffer.
        chk("GL while hidden: pbuffer 16x16" in out and "zero-copy: decoder writes into 6 EGL image buffers 176x144" in out
            and "zero-copy: decoder writes into 6 EGL image buffers 800x480" in out and "RESULT zero-copy: used" in out,
            "zero-copy in the car's mode: images made while the window is closed (pbuffer), used")
        chk("RESULT zero-copy: refused" not in out and "texture 0" not in out, "zero-copy in the car's mode: never refused")

        def short_run(k, extra, envx, secs="8"):
            h = OwnHook(PORT + k)
            h.start()
            c = list(cmd)
            c[c.index("-p") + 1] = str(PORT + k)
            c[c.index("-t") + 1] = secs
            n0 = len(dm())
            r = subprocess.run(c + ["-b", "0"] + extra, env=dict(env3, **envx), capture_output=True, text=True,
                               timeout=120)
            return r, r.stdout + r.stderr, dm()[n0:]

        # a config without pbuffers: the images wait for the window (normal
        # buffers at 176x144), zero-copy at the 800x480 setup
        r, o5, _ = short_run(20, [], {"MOCKGFX_NO_PBUFFER": "1"})
        open(os.path.join(b, "carplayd_nopbuf.log"), "w").write(o5)
        chk(r.returncode == 0 and "no pbuffer for this config" in o5 and "zero-copy: later (176x144" in o5
            and "zero-copy: decoder writes into 6 EGL image buffers 800x480" in o5 and "RESULT zero-copy: used" in o5
            and "AddressSanitizer" not in o5,
            "no pbuffer: zero-copy postponed to the window, then used (%s)"
            % next((l for l in o5.splitlines() if l.startswith("RESULT zero-copy")), "no RESULT zero-copy"))

        # the decoder's copy path leaks mappings like libnvomx (mock: 4 MB per
        # copied frame): carplayd stops cleanly, the car's screen comes back
        r, o6, l6 = short_run(21, ["-E", "0"], {"MOCKOMX_LEAK_KB": "4096", "MIBCP_VM_STOP_MB": "150",
                                                "MOCKOMX_LOOP": "1"}, secs="40")
        open(os.path.join(b, "carplayd_leak.log"), "w").write(o6)
        stop = next((l for l in o6.splitlines() if l.startswith("RESULT memory:") and "stops cleanly" in l), "")
        chk(r.returncode == 0 and "the decoder's copy path (NVIDIA leak)" in stop and l6[-1:] == ["-sc 0"]
            and "AddressSanitizer" not in o6,
            "copy-path leak: stopped cleanly, back to the car screen (%s; %s)" % (stop or "no stop", l6))
        # zero-copy with the same leaky decoder: the blit maps nothing
        r, o7, _ = short_run(22, [], {"MOCKOMX_LEAK_KB": "4096", "MIBCP_VM_STOP_MB": "150", "MOCKOMX_LOOP": "1"},
                             secs="12")
        open(os.path.join(b, "carplayd_noleak.log"), "w").write(o7)
        mem = re.search(r"RESULT memory: address space \d+ mappings \([+-]\d+ since the start\), \d+ MB \(([+-]\d+),", o7)
        chk(r.returncode == 0 and "stops cleanly" not in o7 and bool(mem) and int(mem.group(1)) < 60
            and "video buffers: EGL images (zero-copy)" in o7,
            "zero-copy: the address space stays flat (%s)" % (mem.group(0) if mem else "no RESULT memory"))


if __name__ == "__main__":
    sys.exit(main())
