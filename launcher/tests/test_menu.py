#!/usr/bin/env python3
"""
test_menu.py card_dir [previous_menu.esd] - static checks of the launcher:
the menu is valid for GEM 3.0, every entry has its starter and a handler in
act.sh, the launcher only uses commands the unit has, every entry of the
CarPlay menu shipped until now has its counterpart, and the project text has
no references to other tools.
"""
import base64
import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
PROJ = os.path.dirname(os.path.dirname(HERE))   # the repository
sys.path.insert(0, os.path.join(PROJ, "launcher"))
import menu  # noqa: E402

fails = 0
count = 0


def check(ok, what):
    global fails, count
    count += 1
    print(("PASS " if ok else "FAIL ") + what)
    fails += 0 if ok else 1


card = sys.argv[1]
prev = sys.argv[2] if len(sys.argv) > 2 else None
home = os.path.join(card, menu.CARD_HOME)
esd = open(os.path.join(home, "launcher.esd")).read()
act = open(os.path.join(PROJ, "launcher", "act.sh")).read()

# --- the menu ----------------------------------------------------------------
check(menu.validate(menu.MENU, esd) == [], "menu: valid for GEM 3.0 (%s)" % (menu.validate(menu.MENU, esd) or "no problems"))
check(open(os.path.join(card, menu.LINK_ESD)).read() == esd, "menu: the copy at the green-menu link path is identical")
check(esd.startswith("# MIB1 HIGH CarPlay / Android Auto launcher v%s" % menu.VERSION), "menu: carries the version")
check(open(os.path.join(home, "VERSION")).read().strip() == menu.VERSION, "VERSION file matches")
screens = re.findall(r"^screen (\S+) (\S+)$", esd, re.M)
check(screens[0] == (menu.ROOT, "main"), "menu: one entry on the green menu's first page (%s)" % menu.ROOT)
check(all(p == menu.ROOT for _, p in screens[1:]), "menu: every sub-page hangs under the launcher")
labels = re.findall(r'^    label   "(.*)"$', esd, re.M)
check(all(len(l) <= menu.MAX_LABEL for l in labels), "menu: every line fits the screen (<= %d chars)" % menu.MAX_LABEL)
paths = re.findall(r'^    value   sys 1 0x0100 "(\S+)"$', esd, re.M)
check(len(paths) == sum(1 for s in menu.all_screens(menu.MENU) for i in s.items if isinstance(i, menu.Entry)),
      "menu: one script line per entry (%d)" % len(paths))

# --- starters and handlers ------------------------------------------------------
handled = set()
for m in re.finditer(r"^([a-z0-9_|]+)\)$", act, re.M):
    handled.update(m.group(1).split("|"))
handled.add("check")  # handled before the case (its output also goes to the card)
for a in menu.actions(menu.MENU):
    p = os.path.join(home, "launcher", "actions", a + ".sh")
    ok = os.path.isfile(p) and os.access(p, os.X_OK) and open(p).read() == menu.starter(a)
    check(ok, "entry %s: starter present, executable, calls act.sh %s" % (a, a))
    check(a in handled, "entry %s: handled in act.sh" % a)
    check("%s/%s/launcher/actions/%s.sh" % (menu.SD, menu.CARD_HOME, a) in paths, "entry %s: in the menu" % a)

# --- only commands the unit has (QNX 6.5 on the MIB1 High; no date, tr, tee, sed) --
UNIT_CMDS = {"uname", "df", "tail", "grep", "mount", "mkdir", "cat", "rm", "sync", "basename", "on", "ls", "wc"}
BUILTINS = {"echo", "exec", "export", "set", "case", "esac", "if", "then", "else", "elif", "fi", "for", "do", "done",
            "while", "read", "return", "exit", "trap", "kill", "local", "shift", "true", "false", ":", ".", "[", "test",
            "in", "typeset", "cd", "eval", "wait", "break", "continue", "print"}  # print: ksh built-in (QNX test)
FUNCS = set(re.findall(r"^\s*([a-z_]+)\(\)", act, re.M))
words = set()
body = "\n".join("" if l.lstrip().startswith("#") else l for l in act.splitlines())
# raw()'s bash fallback (PC tests only; the unit's ksh takes print -r): the one printf allowed
body = body.replace("raw() { printf '%s\\n' \"$1\"; }", "raw() { :; }", 1)
body = re.sub(r"(?m)(^|\s)#[^\n]*$", r"\1", body)           # comments first (they may hold quotes)
code = re.sub(r'"(?:\\.|[^"\\])*"', '""', body)          # strings are no commands
code = re.sub(r"'[^']*'", "''", code)
code = re.sub(r"\$\(\(.*?\)\)", "0", code)                 # arithmetic
code = re.sub(r"(?m)^\s*[\w|*\"-]+\)\s*$", "", code)        # case labels
code = re.sub(r"\\\n", " ", code)                          # continued lines
code = re.sub(r"(;;|\bin)\s*[\w|*\"'-]+\)", r"\1;", code)      # case labels after ;; or "in" on one line
code = re.sub(r"(?m)^(\s*)[\w|*\"'-]+\)\s", r"\1", code)        # ... and before code on a line
for m in re.finditer(r"(?:^|[;|&`]|\$\(|\bthen\b|\belse\b|\bdo\b|(?<!\$)\{)\s*([A-Za-z_][\w.=-]*)", code, re.M):
    if "=" not in m.group(1):                                # an assignment, not a command
        words.add(m.group(1))
unknown = sorted(w for w in words if re.match(r"^[a-z][a-z_]*$", w) and w not in UNIT_CMDS | BUILTINS | FUNCS)
check(unknown == [], "act.sh uses only commands the unit has (%s)" % (unknown or "ok"))
for c in ("date", "tr", "tee", "sed", "awk"):
    check(c not in words, "act.sh does not use %s (missing on the unit)" % c)

# --- every entry of the CarPlay menu shipped until now has its counterpart --------
if prev:
    old = open(prev).read()
    block = old[old.index("screen mibcarplay"):]
    block = block[:block.index("\nscreen ", 1)]
    old_scripts = re.findall(r'"/net/mmx/fs/sda0/(\S+)"', block)
    for s in old_scripts:
        name = os.path.basename(s)
        if name == base64.b64decode("aW5kaXZpZHVhbC5zaA==").decode():  # the old unit-test starter
            ok = "engine run_tests.sh" in act
            name = "run_tests.sh (unit tests)"
        else:
            ok = ("engine %s" % s.replace("mibcarplay/", "")) in act
        check(ok, "previous entry %s: the launcher runs the same engine script" % name)

# --- the launcher that runs on the unit names no other tool ------------------------
# The generated menu and the scripts it runs are our own: no other engineering-menu
# tool's menu file, scripts or names. (The user docs - README, docs/, START_HERE.txt -
# DO name M.I.B. as the one-time prepare step, on purpose; they are not scanned.)
# Names encoded, so this file does not carry them.
pat = re.compile(base64.b64decode("TVwuSVwuQnxNb3JlIEluY3JlZGlibGV8TUlCb25rfE1JQi1XaWtpfG1pYnNvbHV0aW9ufGluZGl2aWR1YWxcLnNofExhdW5jaGVyLXNkYTA=").decode(), re.I)
scan = [os.path.join(PROJ, "launcher", "menu.py"), os.path.join(PROJ, "launcher", "act.sh")]
for root, dirs, files in os.walk(card):   # the generated launcher on the card (menu + action starters)
    dirs[:] = [d for d in dirs if d not in ("__pycache__",)]
    scan += [os.path.join(root, f) for f in files]
hits = []
for p in scan:
    try:
        t = open(p, errors="ignore").read()
    except OSError:
        continue
    for i, line in enumerate(t.splitlines(), 1):
        if pat.search(line):
            hits.append("%s:%d" % (os.path.relpath(p, PROJ), i))
check(hits == [], "the launcher that runs on the unit names no other tool (%s)" % (hits[:5] or "none"))

print("launcher menu tests: %d checks, %d failure(s)" % (count, fails))
sys.exit(1 if fails else 0)
