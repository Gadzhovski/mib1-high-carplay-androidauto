#!/usr/bin/env python3
"""
publish_check.py - before anything goes public (GitHub): every file that would
be published, checked for private data and for Volkswagen's files.

    publish_check.py [FOLDER ...]     (default: the whole repository)

Published files: git's list (tracked + untracked, minus .gitignore) where the
folder is a git repository, else every file outside build/, .venv/,
__pycache__/. Checked:
  private data   phone numbers, MAC addresses (Bluetooth / Wi-Fi), e-mail
                 addresses (also git's user.email, read here, never stored),
                 GPS positions, the dongle's id, and every word of a private
                 list kept OUTSIDE the repository (../private/publish_private.txt:
                 names of people and phones, one per line)
  Volkswagen     a file whose SHA-1 is a known firmware file
                 (tools/mib/hook/known_firmwares.txt), the HMI start file or
                 bundles.properties by their contents, firmware images
Allowed on purpose: the invented test values (+1555..., 00:11:22:33:44:55,
example.com/.org addresses). Exit 1 if anything is found.
"""
import hashlib
import os
import re
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ENGINE = os.path.abspath(os.path.join(HERE, ".."))
TOP = os.path.abspath(os.path.join(ENGINE, ".."))          # the repository
SKIP_DIRS = {"build", ".venv", "__pycache__", ".git"}

PHONE = re.compile(rb"\+\d[\d \-]{8,}\d")
MAC = re.compile(rb"\b(?!00:11:22:33:44:55)(?:[0-9A-Fa-f]{2}:){5}[0-9A-Fa-f]{2}\b")
EMAIL = re.compile(rb"[A-Za-z0-9._%+-]+@[A-Za-z0-9.-]+\.[A-Za-z]{2,}")
EMAIL_OK = (b"@example.com", b"@example.org", b"noreply@anthropic.com")
GPS = re.compile(rb"LAT_\d+\.\d+|LONG_\d+\.\d+|\b\d{2}\.\d{4,},\s*\d{2}\.\d{4,}\b")
UUID = re.compile(rb'"uuid"\s*:\s*"[0-9a-f]{32}"')
VW_LSD = (b"BOOTCLASSPATH=-Xbootclasspath/a:/ifs/lsd.jxe", b"# HMI: Tell the HMI where the bundles.properties",
          b"# Script Version")  # all three: the whole file (our patch code names two lines as anchors)
VW_BUNDLES = re.compile(rb"^Bundle\.Activator\.\d+ = de\.vw\.", re.M)
IMAGES = (".img", ".ifs", ".jxe", ".mif", ".efs", ".bin")


def published(project):
    if os.path.isdir(os.path.join(project, ".git")):
        out = subprocess.run(["git", "-C", project, "ls-files", "-co", "--exclude-standard", "-z"],
                             capture_output=True).stdout
        return [os.path.join(project, f.decode()) for f in out.split(b"\0") if f]
    # No git here (e.g. before the first commit): walk the files, but leave out
    # the same non-published places .gitignore does, so the scan still means
    # something. (With git, git's own ignore handling already does this.)
    IGNORE_TAILS = (os.path.join("third_party", "ffmpeg"),
                    os.path.join("tools", "mib", "hook", "known"))
    files = []
    for root, dirs, names in os.walk(project):
        dirs[:] = [d for d in dirs if d not in SKIP_DIRS
                   and not any(os.path.join(root, d).endswith(t) for t in IGNORE_TAILS)]
        files += [os.path.join(root, n) for n in names if not n.endswith(".pyc")]
    return files


def main():
    projects = [os.path.abspath(p) for p in sys.argv[1:]] or [TOP]
    known = set()
    kf = os.path.join(ENGINE, "tools/mib/hook/known_firmwares.txt")
    for ln in open(kf):
        p = ln.split()
        if len(p) == 4 and re.fullmatch(r"[0-9a-f]{40}", p[3]):
            known.add(p[3])
    words = []
    priv = os.path.join(TOP, "..", "private", "publish_private.txt")
    if os.path.isfile(priv):
        words = [w.strip().encode() for w in open(priv, encoding="utf-8") if w.strip() and not w.startswith("#")]
    mail = subprocess.run(["git", "-C", ENGINE, "config", "user.email"], capture_output=True).stdout.strip()
    if mail:
        words.append(mail)
    hits, n = [], 0
    for project in projects:
        for f in published(project):
            if not os.path.isfile(f):
                continue
            n += 1
            rel = os.path.relpath(f, TOP)
            if f == priv or os.path.abspath(f) == os.path.abspath(__file__):
                continue  # (this file names the markers it looks for)
            d = open(f, "rb").read()
            h = hashlib.sha1(d).hexdigest()

            def hit(what):
                hits.append("%s: %s" % (rel, what))
            if h in known:
                hit("a Volkswagen firmware file (its fingerprint is in known_firmwares.txt)")
            if f.endswith(IMAGES) and len(d) > 1 << 20:
                hit("a firmware image?")
            if all(m in d for m in VW_LSD):
                hit("the HMI start file lsd.sh (Volkswagen's, or ours made from it)")
            if len(VW_BUNDLES.findall(d)) > 20:
                hit("bundles.properties (Volkswagen's)")
            for m in set(PHONE.findall(d)):
                if not re.sub(rb"\D", b"", m).startswith(b"1555"):  # invented test numbers
                    hit("phone number %r" % m.decode("latin-1"))
            for rx, what in ((MAC, "MAC address"), (GPS, "GPS position"), (UUID, "dongle id")):
                for m in set(rx.findall(d)):
                    hit("%s %r" % (what, m.decode("latin-1")))
            third = "/third_party/" in f  # their authors' addresses in licence headers
            for m in set(EMAIL.findall(d)):
                dom = m.split(b"@")[1].rsplit(b".", 1)[0]
                if not m.endswith(EMAIL_OK) and re.search(rb"[A-Za-z]", dom) and (not third or m == mail):
                    hit("e-mail address %r" % (m.decode("latin-1") if m != mail else "<git user.email>"))
            for w in words:
                if w and re.search(rb"(?i)(?<![A-Za-z])" + re.escape(w) + rb"(?![A-Za-z])", d):
                    hit("private word %r" % (w.decode("utf-8", "replace") if w != mail else "<git user.email>"))
    for h in hits:
        print("FOUND " + h)
    print("publish check: %d files, %d finding(s)%s" % (n, len(hits), "" if words else " (no ../private/publish_private.txt: names not checked)"))
    sys.exit(1 if hits else 0)


if __name__ == "__main__":
    main()
