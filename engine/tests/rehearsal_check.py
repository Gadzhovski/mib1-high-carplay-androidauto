#!/usr/bin/env python3
"""
Judges a car rehearsal (tools/qemu/car_rehearsal.sh): the car plan run on QNX
under QEMU. Fails on what would waste a trip to the car: steps that did not
run or were skipped, crashes, missing programs, failing tools, floods of log
output, empty recordings. What only QEMU lacks (io-media, the hook's TCP)
is listed as expected.

    rehearsal_check.py console.txt plan.txt
"""
import re
import sys

# steps whose failure in QEMU is expected (no io-media-nvidia there)
QEMU_ONLY = {
    "h02_iomedia": "no io-media in QEMU",
    "h03_iomedia": "no io-media in QEMU",
    "h36_stereo_file": "no io-media in QEMU",
    "h37_stereo_fifo": "no io-media in QEMU",
    "h12_slog_iom": "no io-media in QEMU",
    "h22_slog_iom": "no io-media in QEMU",
    "h38_slog_iom": "no io-media in QEMU",
}
BAD = [
    (r"terminated SIG[A-Z]+", "a program crashed"),
    (r"cannot execute", "a program is missing"),
    (r": not found", "a command is missing"),
    (r"Unable to enter cbreak", "a tool needs a terminal"),
    (r"Memory fault", "a program crashed"),
    (r"usage:", "a program was called wrongly"),
]


def main():
    con, plan = sys.argv[1], sys.argv[2]
    text = open(con, errors="replace").read()
    steps = [l.split()[0] for l in open(plan) if re.match(r"^[a-z]\w+\s+\d+\s", l)]
    fails, notes = [], []
    # split the console into steps
    blocks, cur = {}, None
    done = {}
    for line in text.splitlines():
        m = re.match(r"^\$ (\w+): ", line)
        if m:
            cur = m.group(1)
            blocks[cur] = []
            continue
        m = re.match(r"^\s+=> (\w+)\s+(.*)$", line)
        if m:
            done[m.group(1)] = m.group(2)
            cur = None
            continue
        if cur:
            blocks[cur].append(line)
    for s in steps:
        if s not in done:
            fails.append("%s: did not run to its end" % s)
            continue
        out = "\n".join(blocks.get(s, []))
        res = done[s]
        secs = float(re.search(r"\(([\d.]+) s\)", res).group(1)) if re.search(r"\(([\d.]+) s\)", res) else 0
        if s in QEMU_ONLY:
            notes.append("%-16s %s (%s)" % (s, res, QEMU_ONLY[s]))
            if len(out) > 100000:
                fails.append("%s: %d bytes of output (flood)" % (s, len(out)))
            continue
        if "TIMEOUT" in res:
            fails.append("%s: %s" % (s, res))
        if len(out) > 100000:
            fails.append("%s: %d bytes of output (flood)" % (s, len(out)))
        for pat, why in BAD:
            if re.search(pat, out):
                fails.append("%s: %s (%s)" % (s, why, re.search(r".*" + pat + r".*", out).group(0).strip()))
        if "skipping display test" in out:
            fails.append("%s: the screen check skipped the demo" % s)
        if "_demo" in s and secs < 30:
            fails.append("%s: the demo ran only %.0f s" % (s, secs))
        if "_demo_music" in s:
            if "demo: music" not in out:
                fails.append("%s: the simulated phone played no music" % s)
            if "io-media playing" not in out or "falling back" in out or "a new graph" in out:
                fails.append("%s: the music did not play through (fake) io-media" % s)
            m = re.search(r"RESULT display: (\d+) frames drawn", out)
            if "video: display thread" not in out or not m or int(m.group(1)) < 100:
                fails.append("%s: the display thread did not draw the demo (%s)" % (s, m.group(0) if m else "no RESULT display"))
            if "MENU wait 1000 ms" not in out:
                fails.append("%s: the MENU wait is not 1 s" % s)
            if "pcmfs media:" not in out:
                fails.append("%s: no read report of the music stream" % s)
        if s.endswith("_stream") and ("io-media playing" not in out or "not playing" in out or "a new graph" in out):
            fails.append("%s: the stream did not play through (fake) io-media" % s)
        if s.endswith("_zerocopy"):
            # the normal path and zero-copy (EGL images) on the same stream: both
            # decode it all, zero-copy really uses EGL images, the same picture
            halves = out.split("zero-copy: ", 1)
            pix = [re.findall(r"PIXELS frame (\d+) mean (\d+ \d+ \d+)", h) for h in halves]
            if out.count("RESULT verdict: DECODED_OK") != 2:
                fails.append("%s: a vidplay run did not decode the stream" % s)
            if not re.search(r"zero-copy: \d+ EGL image buffers 800x480", out):
                fails.append("%s: no EGL image buffers for the decoder" % s)
            if len(halves) != 2 or len(pix[0]) != 3 or pix[0] != pix[1]:
                fails.append("%s: the zero-copy picture differs or was not checked (%s)" % (s, pix))
        if s.endswith("_carplay"):
            # real CarPlay: a real recorded session of the owner's dongle
            for want, why in (("phone connected: CarPlay (type 3)", "the phone did not connect"),
                              ("io-media playing", "the music did not reach (fake) io-media"),
                              ("audio media audible", "the music channel was not granted"),
                              ("pcmfs media:", "no read report of the music stream"),
                              ("ctl: mic on", "Siri did not switch the car mic on"),
                              ("bytes from the dongle kept", "the dongle's data was not kept (-R)")):
                if want not in out:
                    fails.append("%s: %s" % (s, why))
            for bad, why in (("a new graph", "io-media refused the music"), ("falling back", "a fallback was used"),
                             ("Input/output error", "an io-media request failed (run 15)")):
                if bad in out:
                    fails.append("%s: %s" % (s, why))
            # run 18/19: the picture - the stand-in dongle answers keyframe requests
            # like the real one; the stream is rewritten to POC type 2 on QNX
            m = re.search(r"RESULT carplayd: video in (\d+) fed (\d+) shown (\d+)", out)
            if not m or int(m.group(2)) < 50 or int(m.group(3)) < 30 or not re.search(r"on screen \d+ ms after CarPlay was shown", out):
                # (the line's start can be mixed with the mock GL's output on the
                # shared console: 2026-12-12 "FX eglSwicture: on screen 2097 ms ...")
                fails.append("%s: the real video did not reach the screen (%s)" % (s, m.group(0) if m else "no RESULT"))
            m = re.search(r"RESULT h264wp: .* (\d+) SPS / (\d+) slices to POC type 2, (\d+) errors", out)
            if not m or int(m.group(1)) < 1 or int(m.group(2)) < 50 or m.group(3) != "0":
                fails.append("%s: the stream was not rewritten to POC type 2 (%s)" % (s, m.group(0) if m else "no h264wp line"))
            if "framing error" in out:
                fails.append("%s: USB framing errors (data lost)" % s)
            # zero-copy (run 20): on, pictures drawn, every buffer back with the decoder
            m = re.search(r"RESULT zero-copy: used, (\d+) pictures, (\d+) drawn, \d+ replaced by newer, \d+ while hidden, (\d+) given back", out)
            if "video: zero-copy on" not in out or not m or int(m.group(2)) < 30 or m.group(1) != m.group(3):
                fails.append("%s: zero-copy not working (%s)" % (s, m.group(0) if m else "no RESULT zero-copy"))
            if not re.search(r"zero-copy: picture check 1 \(frame \d+\): upper row mean \d+ \d+ \d+, GL error 0x0", out):
                fails.append("%s: no zero-copy picture check" % s)
            # run 21: the car's mode starts with the window closed - the GL
            # context stays current on a pbuffer, so zero-copy is never refused
            # who uses the processor (run 23: 95 % of one core): per thread, real QNX
            cpu = [l for l in out.splitlines() if l.startswith("stats: cpu: process ")]
            if not cpu or not any(re.search(r"unit \d+ % of \d cores busy \| \w", l) for l in cpu):
                fails.append("%s: no per-thread CPU line on QNX (%s)" % (s, cpu[-1] if cpu else "none"))
            elif not any(re.search(r"(\| |, )(video|usb|main|audio \w+|stats|hook|mic|pcmfs) \d+ %", l) for l in cpu):
                fails.append("%s: CPU line without our thread names (%s)" % (s, cpu[-1]))
            if "GL while hidden: pbuffer 16x16" not in out or "RESULT zero-copy: refused" in out or "texture 0" in out:
                fails.append("%s: zero-copy refused or no pbuffer while hidden (run 21)" % s)
            m = re.search(r"RESULT memory: address space \d+ mappings \(([+-]\d+) since the start\), \d+ MB \(([+-]\d+),", out)
            if not m or int(m.group(2)) > 60 or "stops cleanly" in out:
                fails.append("%s: the address space grew (run 21 leak) or was not measured (%s)" % (s, m.group(0) if m else "no RESULT memory"))
            # run 21 (Siri silent): mic packets counted, the mic recorded (-K)
            m = re.search(r"mic: (\d+) packets \([\d.]+ s of audio at (\d+) Hz\) sent to the dongle", out)
            if not m or int(m.group(1)) < 20:
                fails.append("%s: no mic packets to the dongle counted (%s)" % (s, m.group(0) if m else "no mic line"))
            if not re.search(r"RESULT voice recording: mcp_mic_\d+\.raw, [1-9]\d* bytes", out):
                fails.append("%s: the mic was not recorded (-K)" % s)
            if 'cluster: song "' not in out or "RESULT cluster: song sent" not in out:
                fails.append("%s: the song for the cluster was not handed to the hook" % s)
            if "phone media: {" not in out:
                fails.append("%s: the phone's now-playing was not logged (cluster data)" % s)
            if "audio command SIRI_START (8" not in out:
                fails.append("%s: Siri's start command not logged by name" % s)
        nxt = steps[steps.index(s) + 1] if s in steps and steps.index(s) + 1 < len(steps) else ""
        if s.endswith("_wait_ok") and nxt.endswith("_carplay"):  # it runs usbprobe before CarPlay
            if not re.search(r"^\s*[1-9]\d*\s*$", out, re.M):  # grep -c 1314 of usbprobe's list
                fails.append("%s: usbprobe did not list the dongle (%s)" % (s, out.strip()[-80:]))
        if s.endswith("_wait_ok") or s.endswith("_done"):
            if not re.search(r"screen: h264/instr_\w+\.h264", out):
                fails.append("%s: the instruction screen was not shown (%s)" % (s, out.strip()[-120:]))
        if s.endswith("_done") and "screen: off" not in out:
            fails.append("%s: the last screen did not close" % s)
        if s.endswith("_call"):
            m = re.search(r"RESULT mictest: (\d+) frames", out)
            if not m or int(m.group(1)) < 16000 * 8:
                fails.append("%s: the mic recording is short or missing (%s)" % (s, m.group(0) if m else "no RESULT"))
            if "mic: SSE_REC open, 48000 Hz 6 ch, channel 0" not in out:
                fails.append("%s: SSE_REC was not opened as on the car" % s)
    # ride mode dry run (zz_ride): the supervisor as in the car
    rd = "\n".join(blocks.get("zz_ride", []))
    for want, why in (("drive 1: supervisor started", "the supervisor did not start a drive folder"),
                      ("hook answers", "the supervisor did not see the hook"),
                      ("options: -o 250 -w 500 -s 60 -k 1 -y both -e 5000 -j 1 -J /tmp/mcp/sdr/mibcarplay/ride/last_screen",
                       "the supervisor's options (keys, PHONES, MENU wait, HMI settle, start on the last screen = phone)"),
                      ("(start on: last, last: phone)", "the last chosen screen not read"),
                      ("carplayd ended, exit code 0", "carplayd did not run under the supervisor"),
                      ("ended 2 times - not restarted this drive", "the restart limit did not stop it"),
                      ("ride mode, unconfirmed starts before this one: 0", "boot.txt missing"),
                      ("RESULT carplayd:", "carplayd's log is not in the drive folder"),
                      ("dongle kept quiet (hold) for the rest of the drive", "no hold after CarPlay gave up"),
                      ("hold ended, exit code 0", "the hold did not run under the supervisor"),
                      ("RESULT hold: ", "the hold's result is not in the drive folder"),
                      ("== next 2", "the drive counter was not advanced")):
        if want not in rd:
            fails.append("zz_ride: %s" % why)
    # start on the last screen = the car's: the phone screen not shown by itself
    sc = "\n".join(blocks.get("zz_ride_car", []))
    if "-j 0 -J" not in sc or "(start on: last, last: car)" not in sc \
            or "start: the car's screen stays when a phone connects (after the HMI is up)" not in sc or "-sc 250" in sc:
        fails.append("zz_ride_car: last screen = car's -> -j 0 and the phone screen must not be shown")
    # a stock start (the hook not used): no phone program, the dongle kept quiet
    st = "\n".join(blocks.get("zz_ride_stock", []))
    if "this start is stock (mibcp: ride mode not used (count: timeout))" not in st or "RESULT hold: " not in st \
            or "RESULT carplayd" in st or "carplayd start" in st:
        fails.append("zz_ride_stock: a stock start must not run the phone program, only hold the dongle")
    # the picture delay test on QNX ksh with the card's omxdec (zz_vtest)
    vt = "\n".join(blocks.get("zz_vtest", []))
    for want, why in (("[  OK  ]  as now: ", "the plain run did not play"),
                      ("[  OK  ]  skip: ", "the skip run did not play or its pictures differ"),
                      ("== vtest rc 0", "vtest.sh did not end cleanly"),
                      ("== best skip", "skip (faster with a holding decoder) not chosen"),
                      ("skip: avg ", "the result file lacks the skip run")):
        if want not in vt:
            fails.append("zz_vtest: %s" % why)
    mv = re.search(r"off: avg (\d+) ms.*\n(?:.*\n)*?skip: avg (\d+) ms", vt)
    if not mv or not int(mv.group(2)) * 10 < int(mv.group(1)) * 7:
        fails.append("zz_vtest: skip not clearly faster than off (%s)" % (str(mv.groups()) if mv else "no numbers"))
    if "/tmp/mcp_bench" in vt and "No such file" not in vt:
        fails.append("zz_vtest: /tmp/mcp_bench left behind")
    # ride mode: the test's result used, the test's pause not counted as a restart
    rb = "\n".join(blocks.get("zz_ride_bench", []))
    for want, why in (("picture release: skip)", "VIDEO_RELEASE=auto did not pass the test's result (-r skip)"),
                      ("paused for the picture delay test", "the supervisor did not see the test"),
                      ("picture delay test over after", "the supervisor did not wait for the test")):
        if want not in rb:
            fails.append("zz_ride_bench: %s" % why)
    # carplayd says its release mode twice: at the video start and in its end
    # summary. Either is enough - in QEMU the log is on /dev/shmem, where two
    # threads appending at once can overwrite each other's line (seen 2026-12-12:
    # NUL bytes, the start line lost in some runs; the car logs to the SD card)
    if ("video: held picture released after a pause, by skip" not in rb
            and "RESULT release skip after" not in rb):
        fails.append("zz_ride_bench: carplayd did not get -r skip")
    if rb.count("carplayd start (restart 0 of 0") != 2:
        fails.append("zz_ride_bench: carplayd not started again after the test as the same (uncounted) start")
    m = re.search(r"RESULT hold: (\d+) heartbeats", rd)
    if m and int(m.group(1)) < 3:
        fails.append("zz_ride: the hold sent only %s heartbeats in 12 s (every 2 s expected)" % m.group(1))
    for s in done:
        if s.startswith("step") and "exit 0" not in done[s]:
            fails.append("setup %s: %s" % (s, done[s]))
    # step02: the stream played from below another root (the car starts us with
    # "on -f mmx": run 13's "does not exist") must reach io-media in full
    out2 = "\n".join(blocks.get("step02", []))
    m = re.search(r"input ended after (\d+) bytes", out2)
    if "running below the root" not in out2 or "io-media playing" not in out2 or not m or int(m.group(1)) < 2000000:
        fails.append("step02: below another root the stream did not reach io-media in full (%s)" %
                     (m.group(0) if m else "no input"))
    # every stream io-media played must have run to its stop, not ended early
    # because the player's 32 KB read came back short (run 14: no music at all)
    log = "\n".join(blocks.get("zz_fake_iomedia", []))
    ends = re.findall(r"input ended after (\d+) bytes \(([^)]*)\)", log)
    if "zz_fake_iomedia" not in done or not ends:
        fails.append("zz_fake_iomedia: no log of the (fake) io-media player")
    for n, why in ends:
        if "short read" in why or "error" in why or "no " in why or int(n) < 500000:
            fails.append("io-media player: input ended after %s bytes (%s)" % (n, why))
    usb = "\n".join(blocks.get("zz_usb_out", []))
    m1, m2 = re.search(r"keyframe requests: (\d+)", usb), re.search(r"mic packets: (\d+)", usb)
    if any(x.endswith("_carplay") for x in steps) and (not m1 or int(m1.group(1)) < 1 or not m2 or int(m2.group(1)) < 100):
        fails.append("zz_usb_out: carplayd sent %s keyframe requests and %s mic packets to the dongle (want >= 1, >= 100)"
                     % (m1.group(1) if m1 else "?", m2.group(1) if m2 else "?"))
    print("car rehearsal: %d plan steps" % len(steps))
    for n in notes:
        print("  expected in QEMU: " + n)
    for f in fails:
        print("FAIL " + f)
    print("rehearsal: %d failure(s)" % len(fails))
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
