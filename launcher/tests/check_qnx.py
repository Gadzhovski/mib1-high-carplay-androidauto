#!/usr/bin/env python3
"""check_qnx.py out.txt - judges tests/qnx_launcher.sh's output from real QNX 6.5 ksh."""
import re
import sys

t = open(sys.argv[1], errors="ignore").read()
t = "\n".join(l for l in t.splitlines() if not l.startswith("Process "))
fails = 0
count = 0


def check(ok, what):
    global fails, count
    count += 1
    print(("PASS " if ok else "FAIL ") + what)
    fails += 0 if ok else 1


def between(a, b):
    i = t.find(a)
    j = t.find(b, i + 1)
    return t[i:j] if i >= 0 and j >= 0 else ""


check("@@ syntax act.sh ok" in t, "QNX ksh: act.sh syntax")
check("@@ syntax starters checked" in t and "@@ syntax FAIL" not in t, "QNX ksh: every starter's syntax")
chk = between("Compatibility check", "@@ check rc")
check(len(re.findall(r"\[  OK  \]", chk)) == 13 and "[ FAIL ]" not in chk and "[ WARN ]" not in chk,
      "QNX ksh: check - all 13 items OK (%d)" % len(re.findall(r"\[  OK  \]", chk)))
check("RESULT: COMPATIBLE - ready for CarPlay / Android Auto" in chk, "QNX ksh: check verdict COMPATIBLE")
check("free space 29296 MB" in chk, "QNX ksh: free space read from df")
st = between("   Status\n", "@@ status done")
check("=== STATUS: ORIGINAL" in st and "phones:                  CarPlay + Android Auto" in st
      and "steering-wheel buttons:  phone" in st and "DONE" in st,
      "QNX ksh: status shows the engine's status and the settings (phones, buttons)")
check("picture delay:           as before (the delay test was not run yet)" in st,
      "QNX ksh: status shows the picture delay setting (auto, no test yet)")
check("date: cannot execute" not in t and "sed: cannot execute" not in t,
      "QNX ksh: no missing-command errors on screen (date, sed)")
lk = between("@@ status done", "@@ lock done")
check('"install" is still running' in lk, "QNX ksh: lock - second entry refused")
check("@@ stale lock cleared" in t, "QNX ksh: stale lock ignored and cleared")
check("@@ value 0" in t, "QNX ksh: value_of reads the new value")
hp = between("@@ hp:", "@@ bak:")
check(hp.split("\n")[1:6] == ["a=1", "keys.takeover=0", "# c", "log.touch=0", "new.key=5"],
      "QNX ksh: set_line replaces/adds only its line, keeps the last line without newline")
bak = between("@@ bak:", "@@ launcher.log:")
check("keys.takeover=1" in bak, "QNX ksh: the old settings kept as .bak")
t2 = between("@@ tile2:", "@@ tile2 end")
check(t2.split("\n")[1:4] == ["tile.text=CarPlay\\nAndroid Auto", "tile.style=twolines", "other=a\\tb"],
      "QNX ksh: the two-line tile name stays one line with a literal \\n; other backslashes kept %r" % t2)
lg = between("@@ launcher.log:", "@@ report")
check(lg.count("] start") == 3 and lg.count("] end") == 3, "QNX ksh: every entry logged (start/end)")
m = re.search(r"@@ report lines (\d+)", t)
check(bool(m) and int(m.group(1)) >= 25, "QNX ksh: check report saved (%s lines)" % (m.group(1) if m else "-"))
pr = between("@@ pretty:", "@@ pretty end")
check("   42%   ########____________   step 18 of 40   01:44 / 25:00" in pr, "QNX ksh: progress bar, percentage, step n of total, time")
check("            Hardware H.264 decoder: video decoder query\n" in pr,
      "QNX ksh: step in plain words from the plan's section titles")
check(pr.count("step 19 of 40") == 1, "QNX ksh: progress repeats left out")
check("Display manager map: display all contexts" in pr, "QNX ksh: plain words for parts")
check("   100%   ####################   all 40 steps done in 11:04" in pr, "QNX ksh: final progress line")
check("Step 1 of 5  -  20%   |   Head unit" in t, "QNX ksh: check steps with percentages")
q = between("@@ q orig", "@@END")
check("@@ q orig original S1054" in q, "QNX: mibpatch recognises the unit's start file (S1054)")
check("@@ q install rc 0" in q and "RIDE MODE INSTALLED" in q, "QNX: Install on the unit's own start file")
check("@@ q after install patched S1054 / patched S1054 / kept original S1054" in q,
      "QNX: start file and bundles made on the unit, exactly ours; the original kept")
check("STATUS: RIDE MODE" in q and "lsd.sh:              patched (S1054)" in q, "QNX: Status names the installed firmware")
check("@@ q remove rc 0" in q and "@@ q after remove original S1054 identical" in q,
      "QNX: Remove gives back the original byte for byte")
check("@@END" in t, "QNX ksh: test ran to the end")
print("launcher QNX tests: %d checks, %d failure(s)" % (count, fails))
sys.exit(1 if fails else 0)
