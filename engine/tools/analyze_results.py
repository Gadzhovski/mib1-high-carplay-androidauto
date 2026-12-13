#!/usr/bin/env python3
"""Analyze a results_N folder brought back from the car.

usage: python3 -I tools/analyze_results.py <results_dir> [expected_dir]

- prints every step with its status (summary.txt)
- decoder tests: RESULT lines, verdict, latency; FRAME checksums compared with
  the reference framecrc files (from `ffmpeg -f framecrc`)
- converts dumped frames (dump_*.yuv) to PNG via ffmpeg if available
- answers the key questions at the end
"""
import os
import re
import subprocess
import sys

HERE = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

STREAM_OF_STEP = {
    "s41_omx_baseline": ("U01_ref_baseline_L30", 720, 480),
    "s42_omx_main": ("U03_main_L30", 720, 480),
    "s43_omx_high": ("U10_carplaylike_high_L30", 800, 480),
    "s44_omx_high_L31": ("U11_carplaylike_high_L31", 800, 480),
    "s45_omx_4slices": ("V07_cplike_high_L30_4slices", 800, 480),
    "s46_omx_60fps": ("V10_cplike_high_L30_60fps", 800, 480),
    "s47_omx_paced": ("U10_carplaylike_high_L30", 800, 480),
    "s48_omx_ext": ("U10_carplaylike_high_L30", 800, 480),
    "s49a_omx_high_nowp": ("W10_high_noweightp", 800, 480),
    "s49b_omx_high_nowp_ref1": ("W11_high_noweightp_ref1", 800, 480),
    "s49c_omx_main_nowp": ("W12_main_cabac_noweightp", 800, 480),
    "s49d_omx_main_nowp_ref1": ("W13_main_cabac_noweightp_ref1", 800, 480),
    "s49e_omx_high_nowp_fixed": ("W10f_high_noweightp_h264wp", 800, 480),
    "s49f_omx_high_nowp_ref1_fixed": ("W11f_high_noweightp_ref1_h264wp", 800, 480),
    "s50_sw_high_1t": ("U10_carplaylike_high_L30", 800, 480),
    "s51_sw_high_2t": ("U10_carplaylike_high_L30", 800, 480),
}


def read(path):
    try:
        with open(path, errors="replace") as f:
            return f.read()
    except OSError:
        return ""


def expected_crcs(expected_dir, stream):
    crcs = []
    for line in read(os.path.join(expected_dir, stream + ".framecrc")).splitlines():
        if line.startswith("#") or not line.strip():
            continue
        crcs.append(int(line.split(",")[-1].strip(), 16))
    return crcs


def find_ffmpeg():
    py = os.environ.get("FFMPEG_PY") or os.path.join(HERE, ".venv", "bin", "python")
    try:
        out = subprocess.run([py, "-c", "import imageio_ffmpeg;print(imageio_ffmpeg.get_ffmpeg_exe())"],
                             capture_output=True, text=True, check=True)
        return out.stdout.strip()
    except (OSError, subprocess.CalledProcessError):
        return "ffmpeg"


def main():
    if len(sys.argv) < 2:
        print(__doc__)
        return 2
    res = sys.argv[1]
    exp = sys.argv[2] if len(sys.argv) > 2 else os.path.join(HERE, "build", "expected")
    verdicts = {}

    print("=== steps ===")
    print(read(os.path.join(res, "summary.txt")).rstrip())

    print("\n=== decoder results ===")
    for step, (stream, w, h) in STREAM_OF_STEP.items():
        text = read(os.path.join(res, step + ".txt"))
        if not text:
            continue
        print(f"\n[{step}] stream {stream}")
        for line in text.splitlines():
            if line.startswith("RESULT") or "ERROR" in line or "failed" in line:
                print("  " + line)
        m = re.search(r"RESULT verdict: (\w+)", text)
        verdicts[step] = m.group(1) if m else "NO_VERDICT"
        got = [(int(a), int(c, 16)) for a, c in re.findall(r"^FRAME (\d+) .*adler32 (?:0x)?([0-9a-f]+)", text, re.M)]
        want = expected_crcs(exp, stream)
        if got and want:
            match = sum(1 for i, c in got if i < len(want) and want[i] == c)
            print(f"  checksums: {match}/{len(got)} frames bit-exact with FFmpeg reference")
            if match < len(got):
                print("  (mismatch can also mean the decoder outputs a different pixel layout - see PNGs)")
            verdicts[step + ":crc"] = f"{match}/{len(got)}"

    ff = find_ffmpeg()
    for name, (w, h) in (("dump_baseline", (720, 480)), ("dump_main", (720, 480)), ("dump_high", (800, 480))):
        yuv = os.path.join(res, name + ".yuv")
        if os.path.exists(yuv) and os.path.getsize(yuv) > 0:
            size = os.path.getsize(yuv)
            per = w * h * 3 // 2
            print(f"\n{name}.yuv: {size} bytes ({size / per:.2f} x yuv420p {w}x{h} frames)")
            out = os.path.join(res, name + "_%02d.png")
            r = subprocess.run([ff, "-v", "error", "-y", "-f", "rawvideo", "-pix_fmt", "yuv420p",
                                "-s", f"{w}x{h}", "-i", yuv, out], capture_output=True, text=True)
            print("  -> PNGs written" if r.returncode == 0 else "  -> PNG conversion failed: " + r.stderr[-200:])

    print("\n=== key questions ===")
    q = read(os.path.join(res, "s40_omx_query.txt"))
    profiles = re.findall(r"^PROFILE .*", q, re.M)
    print("Decoder-reported profiles:", "; ".join(profiles) if profiles else "(none reported)")
    hw_high = verdicts.get("s43_omx_high", "not run")
    hw_base = verdicts.get("s41_omx_baseline", "not run")
    sw = verdicts.get("s51_sw_high_2t", "not run")
    print(f"HW decode Baseline (control): {hw_base}")
    print(f"HW decode CarPlay-like High/CABAC: {hw_high}  (crc {verdicts.get('s43_omx_high:crc', '-')})")
    for k, label in (("s49a_omx_high_nowp", "High, no weighted pred"), ("s49b_omx_high_nowp_ref1", "High, no wp, 1 ref"),
                     ("s49c_omx_main_nowp", "Main CABAC, no wp"), ("s49d_omx_main_nowp_ref1", "Main CABAC, no wp, 1 ref"),
                     ("s49e_omx_high_nowp_fixed", "High, no wp + h264wp fix"),
                     ("s49f_omx_high_nowp_ref1_fixed", "High, no wp, 1 ref + h264wp fix")):
        print(f"HW decode {label}: {verdicts.get(k, 'not run')}  (crc {verdicts.get(k + ':crc', '-')})")
    print(f"SW decode CarPlay-like, 2 threads: {sw}")
    for step in ("s47_omx_paced", "s52_sw_paced"):
        t = read(os.path.join(res, step + ".txt"))
        for line in t.splitlines():
            if "latency" in line or "late frames" in line:
                print(f"{step}: {line}")
    for step in ("s20_usbprobe", "s60_disptest", "s70_dongle", "s85_rcc_procs"):
        t = read(os.path.join(res, step + ".txt"))
        key = [l for l in t.splitlines() if l.startswith("RESULT") or "Carlinkit" in l]
        if key:
            print(f"{step}: " + " | ".join(key[:4]))
    ev = [l for l in read(os.path.join(res, "s60_disptest.txt")).splitlines() if l.startswith("EVENT")]
    print(f"s60 touch/key events: {len(ev)}" + ("".join("\n  " + l for l in ev[:15])))
    for step in ("s62_dm_restore", "s63_vidplay_u10", "s63r_dm_restore", "s64_vidplay_w10fix",
                 "s64r_dm_restore", "s65_vidplay_60fps", "s66_dm_restore"):
        t = read(os.path.join(res, step + ".txt"))
        key = [l for l in t.splitlines() if l.startswith("RESULT")]
        if key:
            print(f"{step}: " + " | ".join(key))
    # run 4: servicemgrmibhigh crash -> watchdog reset of the HMI (black screen)
    for step in ("s67_slog_display", "s88_rcc_slog"):
        bad = [l for l in read(os.path.join(res, step + ".txt")).splitlines()
               if "run fault" in l or "RESET: reason" in l]
        for l in bad[:5]:
            print(f"{step}: WARNING {l.strip()}")
    for step in ("s92_beep_ann1", "s93_beep_ann2", "s94_beep_mpl1", "s95_beep_mpl2", "s96_mic_wait", "s97_rec_ent"):
        t = read(os.path.join(res, step + ".txt")).strip().splitlines()
        if t:
            print(f"{step}: " + " | ".join(t[-3:]))
    for wav in ("mic_during_beeps.wav", "ent_5s.wav"):
        p = os.path.join(res, wav)
        if os.path.exists(p):
            print(f"{wav}: " + beep_report(p))
    hook_report(res)
    for shot in ("shot_hmi.png", "shot_disptest.png", "shot_restore.png", "shot_vidplay_u10.png", "shot_vidplay_w10fix.png"):
        p = os.path.join(res, shot)
        print(f"{shot}: {'present - open it' if os.path.exists(p) else 'missing'}")
    return 0


def hook_report(res):
    """Results of plan_hook.txt (HMI hook installed): hook alive, MirrorLink flow, touch, audio routing."""
    import collections
    if not os.path.exists(os.path.join(res, "h01_hook_ping.txt")):
        return
    print("\n=== HMI hook (plan_hook.txt) ===")
    print("h01: " + " | ".join(read(os.path.join(res, "h01_hook_ping.txt")).strip().splitlines()[:4]))
    log = read(os.path.join(res, "hook_log_end.txt")) or read(os.path.join(res, "hook_log_start.txt"))
    kinds = collections.Counter()
    for line in log.splitlines():
        w = line.split()
        if len(w) >= 2:
            kinds[w[1] if w[1] not in ("ML_IN", "ML_OUT") else w[1] + " " + (w[2] if len(w) > 2 else "")] += 1
    print("hook log event counts: " + ", ".join("%s=%d" % kv for kv in kinds.most_common(30)))
    for key in ("ATTACHED", "ATTACH done", "ML registered", "ERROR", "VISIBLE", "VIEWPORT", "CONNECT", "LAUNCH", "AUDIBLE"):
        hits = [l for l in log.splitlines() if key in l]
        for l in hits[:4]:
            print("  " + l)
    touches = [l for l in log.splitlines() if " TOUCH " in l or " KP_GESTURE " in l]
    # step outputs (hookctl -w recordings) also hold touches when the log is missing
    for f in sorted(os.listdir(res)):
        if f.endswith(".txt") and f.startswith("h"):
            touches += [l for l in read(os.path.join(res, f)).splitlines() if l.startswith(("EV TOUCH", "EV KP_GESTURE"))]
    print("touch lines: %d (first ones below)" % len(touches))
    for l in touches[:10]:
        print("  " + l)
    osgi = [l for l in log.splitlines() if " OSGI " in l or " ML_IN " in l]
    print("MirrorLink/OSGi lines in the hook log: %d (did the HMI subscribe to our service?)" % len(osgi))
    for l in osgi[:25]:
        print("  " + l)
    for step in ("h15_carplayd_demo", "h16_carplayd_direct", "h60_ml_demo"):
        t = read(os.path.join(res, step + ".txt")).strip().splitlines()
        keep = [l for l in t if l.startswith(("RESULT", "ctl:", "touch", "audio", "demo", "stats"))]
        if keep:
            print("%s:\n  " % step + "\n  ".join(keep[:30]))
    for f in ("h10_screen56.txt", "h51_own_screen.txt"):
        t = read(os.path.join(res, f)).strip().splitlines()
        keep = [l for l in t if l.startswith("RESULT")]
        if keep:
            print("%s:\n  " % f + "\n  ".join(keep[:8]))
    steps = sorted(f[:-4] for f in os.listdir(res) if f.startswith("h") and f.endswith(".txt")
                   and f[:-4] not in ("h00_hook_armed", "h01_hook_ping", "h02_hook_log", "h15_carplayd_demo",
                                      "h16_carplayd_direct", "h60_ml_demo", "h51_own_screen", "h90_hook_log"))
    for step in steps:
        t = read(os.path.join(res, step + ".txt")).strip().splitlines()
        keep = [l for l in t if l.startswith(("EV AM_", "EV AUDIBLE", "RESULT", "==", "ERR", "EV VISIBLE", "EV TOUCH", "EV KP_",
                                               "card", "  dev", "playing", "Device open", "open failed", "nvaudio:"))
                or "context" in l or "/dev/snd" in l]
        if keep:
            print("%s:\n  " % step + "\n  ".join(keep[:14]))
    for f in sorted(os.listdir(res)):
        if f.endswith(".wav") and f.startswith("mic"):
            print("%s: %s" % (f, wav_levels(os.path.join(res, f))))
    # run 9+: crash dumps, MPL1 owner, reopen/music tests
    cores = os.path.join(res, "cores")
    if os.path.isdir(cores) and os.listdir(cores):
        print("crash dumps collected: " + ", ".join(sorted(os.listdir(cores))))
    fd = read(os.path.join(res, "pidin_fd.txt"))
    if fd:
        hits = [l.strip() for l in fd.splitlines() if "nvaudio" in l.lower() or "nvshm" in l.lower()]
        print("pidin fd: %d nvaudio/NVshm lines (who holds MPL1): %s" % (len(hits), " | ".join(hits[:8])))
    for f in ("h22_t2_reopen.txt", "h23_t3_music_sds.txt", "h25_t4_mpl2_20.txt", "h26_t5_mpl2_21.txt",
              "h27_t6_mpl2_16.txt", "h28_resampler.txt"):
        t = read(os.path.join(res, f)).splitlines()
        keep = [l for l in t if l.startswith(("nvplay", "RESULT", "audio nvplay", "nvaudio", "EV AM_"))]
        if keep:
            print("%s:\n  " % f + "\n  ".join(keep[:16]))
    # run 9+: prompted button test: step name -> key codes pressed during it
    kmap = []
    for f in sorted(os.listdir(res)):
        if f.startswith("k") and f[1:2].isdigit() and f.endswith(".txt"):
            ev = [l.split() for l in read(os.path.join(res, f)).splitlines() if l.startswith(("EV KP_KEY", "EV KP_ENCODER"))]
            got = ["%s %s:%s%s" % (e[1][3:].lower(), e[2], e[3], "" if e[1] == "KP_ENCODER" else "") for e in ev
                   if e[1] == "KP_ENCODER" or (len(e) > 4 and e[4] == "1")]
            kmap.append("%s -> %s" % (f[:-4], ", ".join(got) if got else "nothing"))
    if kmap:
        print("button test (source:code):\n  " + "\n  ".join(kmap))
    # touch responsiveness: gesture events in the hook log (ms timestamps)
    hl = read(os.path.join(res, "hook_log_end.txt")) or read(os.path.join(res, "hook_log_live.txt"))
    g = []
    for l in hl.splitlines():
        w = l.split()
        if len(w) >= 4 and w[1] == "KP_GESTURE" and w[0].isdigit():
            g.append((int(w[0]), int(w[3])))
    drags = [g[i][0] - g[i - 1][0] for i in range(1, len(g)) if g[i][1] in (5, 6) and g[i - 1][1] in (4, 5, 6)]
    if drags:
        drags.sort()
        print("touch: %d gesture events; during drags an event every %d ms (median), slowest %d ms, %.0f/s" %
              (len(g), drags[len(drags) // 2], drags[-1], 1000.0 / max(1, drags[len(drags) // 2])))
    # run 8+: CarPlay on our own screen, key test, health monitor
    for f, what in (("h51_carplay_demo.txt", "CarPlay demo (own screen)"), ("h55_keys.txt", "key test")):
        t = read(os.path.join(res, f)).splitlines()
        keep = [l for l in t if l.startswith(("screen:", "ctl: screen", "ctl: car key", "ctl: key", "RESULT carplayd",
                                              "audio nav", "demo:"))]
        if keep:
            print("%s:\n  " % what + "\n  ".join(keep[:30]))
    keys = [l.split()[2:5] for l in read(os.path.join(res, "h55_keys.txt")).splitlines() if l.startswith("EV KP_KEY")]
    if keys:
        print("key test, presses in order (source code): " + " ".join("%s:%s" % (k[0], k[1]) for k in keys if k[2] == "1"))
    mon = [l.split() for l in read(os.path.join(res, "monitor.txt")).splitlines() if l and not l.startswith("#")]
    if mon:
        bad = [m for m in mon if len(m) >= 4 and ("0" in (m[1], m[2]))]
        print("monitor: %d samples over %s s, last: %s" % (len(mon), mon[-1][0], " ".join(mon[-1])))
        print("monitor: %s" % ("servicemgr and HMI alive in every sample" if not bad else
                               "WARNING servicemgr/HMI missing at t=%s" % ",".join(m[0] for m in bad[:10])))
        shots = [m for m in mon if len(m) >= 6 and m[5] not in ("-", "")]
        black = [m for m in shots if m[5].isdigit() and int(m[5]) < 10000]
        if black:
            print("monitor: WARNING screenshot < 10 KB (black screen?) at t=%s" % ",".join(m[0] for m in black[:10]))


def wav_levels(path):
    """RMS level per second of a 16-bit WAV: all zeros = no signal reached the device."""
    import math
    import struct
    import wave
    try:
        w = wave.open(path, "rb")
    except Exception as e:  # noqa: BLE001 - report whatever the recorder produced
        return f"unreadable ({e})"
    rate, ch, sw, n = w.getframerate(), w.getnchannels(), w.getsampwidth(), w.getnframes()
    if sw != 2 or not n:
        return f"{rate} Hz, {ch} ch, {8 * sw} bit, {n} frames (empty)"
    vals = struct.unpack("<%dh" % (n * ch), w.readframes(n))[::ch]
    lv = [int(math.sqrt(sum(x * x for x in vals[i:i + rate]) / max(1, len(vals[i:i + rate])))) for i in range(0, len(vals), rate)]
    peak = max(abs(x) for x in vals)
    verdict = "SILENT (all zeros)" if peak == 0 else ("signal" if max(lv) > 300 else "very quiet")
    return f"{verdict}; peak {peak}; level per second {lv}"


def beep_report(path):
    """Find 1 kHz beep bursts in a WAV (Goertzel per 20 ms block): when, and how loud."""
    import math
    import wave
    try:
        w = wave.open(path, "rb")
    except Exception as e:  # noqa: BLE001 - report whatever the recorder produced
        return f"unreadable ({e})"
    rate, ch, sw, n = w.getframerate(), w.getnchannels(), w.getsampwidth(), w.getnframes()
    raw = w.readframes(n)
    if sw != 2 or not n:
        return f"{rate} Hz, {ch} ch, {8 * sw} bit, {n} frames (not analysed)"
    import struct
    vals = struct.unpack("<%dh" % (len(raw) // 2), raw)[::ch]
    blk = max(1, rate // 50)
    k = 2 * math.cos(2 * math.pi * 1000 / rate)
    level, bursts, on = [], [], False
    for i in range(0, len(vals) - blk, blk):
        s1 = s2 = 0.0
        for x in vals[i:i + blk]:
            s1, s2 = x + k * s1 - s2, s1
        p = (s1 * s1 + s2 * s2 - k * s1 * s2) / (blk * blk)
        level.append(p)
    if not level:
        return "too short"
    floor = sorted(level)[len(level) // 2] + 1e-9
    for i, p in enumerate(level):
        if p > 30 * floor and not on:
            bursts.append(i * blk / rate)
            on = True
        elif p < 5 * floor:
            on = False
    peak = max(abs(v) for v in vals)
    return (f"{rate} Hz, {ch} ch, {len(vals) / rate:.1f} s, peak {20 * math.log10(peak / 32768 + 1e-9):.0f} dBFS, "
            f"{len(bursts)} 1 kHz bursts at " + ", ".join(f"{t:.1f}s" for t in bursts[:12]))


if __name__ == "__main__":
    sys.exit(main())
