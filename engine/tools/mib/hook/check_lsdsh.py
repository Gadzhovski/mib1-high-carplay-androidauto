#!/usr/bin/env python3
"""check_lsdsh.py qemu_output - checks lsdsh_qnx_test.sh results: the patched
lsd.sh starts the HMI with exactly the original command line in every case
except one armed normal start, which only swaps bundles.properties and appends
mibcp.jar to the boot class path, and deletes the armed flag first."""
import sys

txt = open(sys.argv[1]).read()
cases, cur = {}, None
for l in txt.splitlines():
    l = l.strip()
    if l.startswith("@@CASE ") or l.startswith("@@OK "):
        cur = {}
        cases[l.split(" ", 1)[1].strip()] = cur
    elif l == "@@END":
        cur = None
    elif cur is not None and " " in l + " ":
        k, _, v = l.partition(" ")
        if k in ("CMD", "ARMED", "MOUNTS", "BOOT", "SECS", "FAILS", "RIDE", "OKRAN", "OKARG", "SUP", "LOG"):
            cur[k] = v.strip()
fails = 0


def check(ok, what):
    global fails
    print(("PASS " if ok else "FAIL ") + what)
    fails += 0 if ok else 1


check("@@SYNTAX patched ok" in txt and "@@SYNTAX orig ok" in txt, "both lsd.sh pass the QNX ksh syntax check")
check("@@ALLDONE" in txt and "@@OKDONE" in txt, "all cases ran (lsd.sh and ride_ok.sh)")
ref = cases.get("orig_normal", {}).get("CMD", "")
check("-jxe" in ref and "-Dbundles.properties=/eso/hmi/lsd/config/target/bundles.properties" in ref,
      "original lsd.sh starts j9 (reference command line)")
hook = ref.replace("-Dbundles.properties=/eso/hmi/lsd/config/target/bundles.properties",
                   "-Dbundles.properties=/eso/hmi/lsd/mibcp/bundles.properties") \
          .replace("/eso/hmi/lsd/jars/GEM.jar", "/eso/hmi/lsd/jars/GEM.jar:/eso/hmi/lsd/mibcp/mibcp.jar")


def stock(name, mode="normal", armed="yes"):
    c = cases.get(name, {})
    want = cases.get("orig_" + mode, {}).get("CMD")
    check(bool(want) and c.get("CMD") == want, "%s: HMI command line identical to the original" % name)
    check(c.get("ARMED") == armed and c.get("MOUNTS") == "" and c.get("BOOT") == "",
          "%s: nothing touched (armed=%s, no mount)" % (name, armed))


stock("none", armed="no")
stock("unarmed", armed="no")
a = cases.get("armed", {})
check(a.get("CMD") == hook and hook != ref, "armed: only bundles.properties and mibcp.jar differ")
check(a.get("ARMED") == "no", "armed: flag deleted before the HMI starts")
check(a.get("MOUNTS", "").startswith("-uw /mnt/app;") and a.get("MOUNTS", "").count("-uw") == 1, "armed: /mnt/app made writable once, for the delete only")
check(a.get("BOOT") == "mibcp: hook used for this start", "armed: start marker written")
check(int(a.get("SECS", "99")) <= 2, "armed: start delayed at most ~2 s (%s s)" % a.get("SECS"))
stock("next_start", armed="no")
stock("disabled")
m = cases.get("mount_fails", {})
check(m.get("CMD") == ref and m.get("ARMED") == "yes" and m.get("BOOT") == "mibcp: hook not used (delete: fail)",
      "mount_fails: stock start, flag kept, hook not used")
check(int(m.get("SECS", "99")) <= 2, "mount_fails: no waiting (%s s)" % m.get("SECS"))
h = cases.get("mount_hangs", {})
check(h.get("CMD") == ref, "mount_hangs: HMI still starts, command line identical to the original")
check(h.get("ARMED") == "yes" and h.get("BOOT") == "mibcp: hook not used (delete: timeout)",
      "mount_hangs: hook not used, flag kept")
check(5 <= int(h.get("SECS", "99")) <= 8, "mount_hangs: HMI start delayed only by the 6 s limit (%s s)" % h.get("SECS"))
for mode in ("swdl", "eso_screening", "hb_production", ""):
    stock("mode_" + mode, mode)
stock("no_jar")
stock("no_bundles")

# ride mode
for name, before, after in (("ride_first", "0", "1"), ("ride_second", "1", "2")):
    r = cases.get(name, {})
    check(r.get("CMD") == hook, "%s: the hook's command line (as an armed start)" % name)
    check(r.get("FAILS") == after and r.get("RIDE") == "yes" and r.get("OKRAN") == "yes" and r.get("OKARG") == "ran",
          "%s: count %s -> %s, ride marker for the hook, ride_ok.sh started" % (name, before, after))
    check(r.get("BOOT") == "mibcp: ride mode, unconfirmed starts before this one: %s" % before, "%s: start marker" % name)
    # the same write + 1 s polling as the armed start; QEMU is slower than the car (once 3 s)
    check(int(r.get("SECS", "99")) <= 3, "%s: start delayed at most ~2-3 s (%s s)" % (name, r.get("SECS")))
for name, count in (("ride_paused", "2"), ("ride_bad_count", "x")):
    r = cases.get(name, {})
    check(r.get("CMD") == ref and r.get("MOUNTS") == "" and r.get("FAILS") == count and r.get("RIDE") == "no"
          and "ride mode paused" in r.get("BOOT", ""),
          "%s: stock start, nothing written, paused" % name)
    check(r.get("OKRAN") == "yes" and r.get("OKARG") == "ran hold",
          "%s: ride_ok.sh hold started (only the dongle kept quiet: no USB errors)" % name)
r = cases.get("ride_no_count", {})
check(r.get("CMD") == hook and r.get("FAILS") == "1", "ride_no_count: a missing count is 0 -> hook, count 1")
r = cases.get("ride_mount_fails", {})
check(r.get("CMD") == ref and r.get("FAILS") == "0" and r.get("RIDE") == "no" and r.get("OKRAN") == "no"
      and r.get("BOOT") == "mibcp: ride mode not used (count: fail)", "ride_mount_fails: count not written -> stock start")
r = cases.get("ride_mount_hangs", {})
check(r.get("CMD") == ref and r.get("RIDE") == "no" and r.get("BOOT") == "mibcp: ride mode not used (count: timeout)"
      and 5 <= int(r.get("SECS", "99")) <= 8, "ride_mount_hangs: stock start after the 6 s limit (%s s)" % r.get("SECS"))
r = cases.get("ride_and_armed", {})
check(r.get("CMD") == hook and r.get("ARMED") == "no" and r.get("FAILS") == "0" and r.get("OKRAN") == "no"
      and r.get("BOOT") == "mibcp: hook used for this start", "ride_and_armed: the one-shot test start wins, ride count untouched")
for name in ("ride_disabled", "ride_no_okscript"):
    r = cases.get(name, {})
    check(r.get("CMD") == ref and r.get("MOUNTS") == "" and r.get("FAILS") == "0" and r.get("RIDE") == "no",
          "%s: stock start, nothing touched" % name)
r = cases.get("ride_swdl", {})
check(r.get("CMD") == cases.get("orig_swdl", {}).get("CMD") and r.get("MOUNTS") == "" and r.get("FAILS") == "0",
      "ride_swdl: never in SWDL - stock, nothing touched")

# ride_ok.sh
o = cases.get("ok_hmi_not_up", {})
check(o.get("FAILS") == "1" and o.get("SUP") == "no" and "not confirmed" in o.get("LOG", ""),
      "ride_ok: HMI not up -> count stays, no CarPlay")
o = cases.get("ok_fast_start", {})
check(o.get("FAILS") == "1" and o.get("SUP") == "yes" and "not confirmed" in o.get("LOG", ""),
      "ride_ok: CarPlay starts at once (card switch), the start is still counted until the HMI is confirmed up")
o = cases.get("ok_no_card", {})
check(o.get("FAILS") == "0" and o.get("SUP") == "no" and "no SD card" in o.get("LOG", ""),
      "ride_ok: HMI up -> count reset; no card -> no CarPlay")
o = cases.get("ok_card_no_switch", {})
check(o.get("FAILS") == "0" and o.get("SUP") == "no", "ride_ok: card without the ride switch -> no CarPlay")
o = cases.get("ok_card_switch", {})
check(o.get("FAILS") == "0" and o.get("SUP") == "yes" and "starting the supervisor" in o.get("LOG", ""),
      "ride_ok: card with the switch -> the supervisor runs")
o = cases.get("ok_switch_off", {})
check(o.get("FAILS") == "0" and "start confirmed (switch-off)" in o.get("LOG", ""),
      "ride_ok: the car switched the unit off early (short power-on) -> the start counts as good")
o = cases.get("ok_no_card", {})
check("start confirmed (up)" in o.get("LOG", ""), "ride_ok: the log says why a start was confirmed")
o = cases.get("ok_hold", {})
check(o.get("FAILS") == "2" and o.get("SUP") == "yes" and "paused" in o.get("LOG", "") and "confirmed" not in o.get("LOG", ""),
      "ride_ok hold (paused): the supervisor runs (dongle kept quiet), the count is not touched")
o = cases.get("ok_standby", {})
check(o.get("FAILS") == "0" and "start confirmed (standby start)" in o.get("LOG", ""),
      "ride_ok: a start woken in standby (unlocking) counts as good")
print("lsd.sh QNX tests: %d failure(s)" % fails)
sys.exit(1 if fails else 0)
