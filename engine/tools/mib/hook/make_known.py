#!/usr/bin/env python3
"""
make_known.py - writes known_firmwares.txt: the SHA-1 fingerprints of the
firmware files Install / Remove / Status / the compatibility check recognise
(mibpatch reads them, built in). Only fingerprints - no Volkswagen file is
shipped on the card or published.

    make_known.py OUT NAME:TRAIN:STATE:EXTRACT_DIR [...]

EXTRACT_DIR: a firmware's files as tools/fw/fwcheck.py extracts them
(build/fwcheck/NAME: app/eso/hmi/lsd/lsd.sh, .../bundles.properties,
app/version_info.txt, profile.json for lsd.jxe). STATE: driven (tested in a
car) or checked (fwcheck + emulator only). The earlier patched start files
of ours (tools/mib/hook/known/lsd.sh.patched.prev-*) are added as "older" for
the firmware whose original they were made from.
"""
import hashlib
import json
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import make_hook_files as mh  # noqa: E402

HEAD = """# known_firmwares.txt - made by tools/mib/hook/make_known.py (do not edit)
# Fingerprints (SHA-1) of the firmware files our tool recognises; mibpatch has
# them built in. Install patches only a start file listed here as original and
# checks the result against the patched fingerprint. No Volkswagen file is
# shipped: only these numbers.
#   firmware <name> <train> <HMI version> <driven|checked>
#   <file> <original|patched|older> <name> <sha1>
"""


def sha1b(b):
    return hashlib.sha1(b).hexdigest()


def main():
    out, specs = sys.argv[1], sys.argv[2:]
    lines, older = [], []
    prev = sorted(os.listdir(os.path.join(HERE, "known"))) if os.path.isdir(os.path.join(HERE, "known")) else []
    for spec in specs:
        name, train, state, d = spec.split(":", 3)
        lsd = open(os.path.join(d, "app/eso/hmi/lsd/lsd.sh"), "rb").read()
        bun = open(os.path.join(d, "app/eso/hmi/lsd/config/target/bundles.properties"), "rb").read()
        hmi = "?"
        vi = os.path.join(d, "app/version_info.txt")
        if os.path.isfile(vi):
            for ln in open(vi, errors="replace"):
                if ln.startswith("HMI "):
                    hmi = ln.split("=", 1)[1].strip()
        jxe = json.load(open(os.path.join(d, "profile.json")))["files"].get("lsd.jxe")
        lines.append("firmware %s %s %s %s" % (name, train, hmi, state))
        lsd_p = mh.patch_lsd(lsd.decode("latin-1")).encode("latin-1")
        bun_p = mh.patch_bundles(bun.decode("latin-1")).encode("latin-1")
        lines += ["lsd.sh original %s %s" % (name, sha1b(lsd)), "lsd.sh patched %s %s" % (name, sha1b(lsd_p)),
                  "bundles.properties original %s %s" % (name, sha1b(bun)),
                  "bundles.properties patched %s %s" % (name, sha1b(bun_p))]
        if jxe:
            lines.append("lsd.jxe original %s %s" % (name, jxe))
        for p in prev:  # our earlier versions: made from this original?
            t = open(os.path.join(HERE, "known", p), "rb").read()
            if mh.BCP_PREFIX.encode() in t and _unpatch_matches(t, lsd):
                older.append("lsd.sh older %s %s" % (name, sha1b(t)))
    open(out, "w").write(HEAD + "\n".join(lines + older) + "\n")
    print("%s: %d firmware(s), %d earlier patched version(s)" % (out, len(specs), len(older)))


def _unpatch_matches(patched, orig):
    """an earlier version of ours: everything outside our block is the original"""
    p, o = patched.decode("latin-1"), orig.decode("latin-1")
    a = p.find("## mibcarplay HMI hook")
    b = p.find(mh.BUNDLES_COMMENT)
    if a < 0 or b < a:
        return False
    p = p[:a] + p[b:]
    p = p.replace('VMOPTIONS="$VMOPTIONS -Dbundles.properties=$MIBCP_BUNDLES"\n', mh.BUNDLES_LINE)
    p = p.replace("GEM.jar$MIBCP_BCP", "GEM.jar")
    return p == o


if __name__ == "__main__":
    main()
