#!/usr/bin/env python3
"""
j9api.py - exact API check against the unit's own Java class library.

    j9api.py dump lsd.jxe api.txt        # java/, org/osgi/, org/dsi/ classes
    j9api.py check api.txt classes_dir   # every such ref used must exist

The unit's J9 has no separate rt.jar: java.* (CDC Foundation 1.1) is in the
HMI image /ifs/lsd.jxe, read with tools/fw/j9rom.py.
"""
import os
import sys

# the unit's Java library plus the HMI interfaces we compile against stubs of
PREFIXES = ("java/", "org/osgi/", "org/dsi/", "de/vw/mib/event/HMIEvent", "de/vw/mib/event/Event",
            "de/vw/mib/event/dispatcher/", "de/vw/mib/timer/Invoker", "de/vw/mib/view/internal/ServiceManager",
            "de/vw/mib/datapool/internal/ServiceManager")

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "tools", "fw"))


def dump(jxe, out):
    import zipfile
    import j9rom
    d = zipfile.ZipFile(jxe).read("rom.classes")
    r = j9rom.Rom(d)
    n, toc = r.u32(12), r.srp(20)
    with open(out, "w") as f:
        for i in range(n):
            e = toc + 8 * i
            name = r.str_ref(e)
            if not name or not name.startswith(PREFIXES):
                continue
            c = j9rom.read_class(r, name, r.srp(e + 4))
            f.write("C %s %s %s\n" % (name, c["super"] or "-", " ".join(x for x in c["interfaces"] if x)))
            for m in c["methods"]:
                f.write("M %s %s%s\n" % (name, m.name, m.sig))
            for fl in c["fields"]:
                f.write("F %s %s\n" % (name, fl[0]))


def check(api, root):
    sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
    import j14check
    supers, members = {}, set()
    for line in open(api):
        p = line.split()
        if p[0] == "C":
            supers[p[1]] = [p[2]] + p[3:]
        elif p[0] == "M":
            members.add((p[1], p[2]))
        else:
            members.add((p[1], p[2]))

    def has(cls, mem, seen=None):
        seen = seen or set()
        if cls in seen or cls not in supers:
            return False
        seen.add(cls)
        if (cls, mem) in members:
            return True
        return any(has(s, mem, seen) for s in supers[cls] if s != "-")

    bad = 0
    for dp, _, fs in os.walk(root):
        for fn in fs:
            if not fn.endswith(".class"):
                continue
            d = open(os.path.join(dp, fn), "rb").read()
            cp, tags = j14check.parse_cp(d)
            for ref in j14check.names(cp, tags):
                if not ref.startswith(PREFIXES):
                    continue
                if "." not in ref:
                    ok = ref.lstrip("[") in supers or ref.startswith("[")
                else:
                    cls, rest = ref.split(".", 1)
                    mem = rest.replace(":", "")
                    # fields: name only; methods: name+descriptor
                    ok = has(cls, mem) or has(cls, rest.split(":")[0])
                if not ok:
                    print("%s: not in unit's class library: %s" % (fn, ref))
                    bad += 1
    print("API check: %d problem(s)" % bad)
    return bad


if __name__ == "__main__":
    if sys.argv[1] == "dump":
        dump(sys.argv[2], sys.argv[3])
    else:
        sys.exit(1 if check(sys.argv[2], sys.argv[3]) else 0)
