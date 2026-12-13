#!/usr/bin/env python3
"""
j14check.py - make javac output loadable by the unit's J9 (CDC Foundation 1.1,
Java 1.4 class library, HMI runs with -noverify) and check it.

    j14check.py classes_dir

For every .class: rejects references the unit's class library does not have
(StringBuilder, autoboxing valueOf, enums, invokedynamic, java.util.concurrent,
...), then rewrites the class file version to 46.0 (Java 1.2, like the unit's GEM.jar). Exit 1 on any
finding. The unit's own jars (GEM.jar, DSITracer.jar) are version 45/46.
"""
import os
import struct
import sys

FORBIDDEN = [
    "java/lang/StringBuilder", "java/lang/Enum", "java/lang/Iterable", "java/lang/AutoCloseable",
    "java/lang/invoke/", "java/util/concurrent/", "java/lang/annotation/", "java/util/Objects",
    "java/lang/Boolean.valueOf:(Z)", "java/lang/Integer.valueOf:(I)", "java/lang/Long.valueOf:(J)",
    "java/lang/Character.valueOf", "java/lang/Short.valueOf:(S)", "java/lang/Byte.valueOf:(B)",
    "java/lang/String.format", "java/lang/String.isEmpty", "java/lang/String.contains",
    "java/lang/String.join", "java/lang/Math.max:(JJ)", "java/util/Scanner", "java/nio/file/",
    "java/lang/Throwable.addSuppressed",
]


def parse_cp(d):
    n = struct.unpack(">H", d[8:10])[0]
    p = 10
    cp = [None] * n
    i = 1
    tags = {}
    while i < n:
        t = d[p]
        tags[i] = t
        if t == 1:
            ln = struct.unpack(">H", d[p + 1:p + 3])[0]
            cp[i] = d[p + 3:p + 3 + ln].decode("utf-8", "replace")
            p += 3 + ln
        elif t in (3, 4):
            p += 5
        elif t in (5, 6):
            p += 9
            i += 1
        elif t in (7, 8, 16, 19, 20):
            cp[i] = ("ref1", struct.unpack(">H", d[p + 1:p + 3])[0])
            p += 3
        elif t in (9, 10, 11, 12, 18):
            cp[i] = ("ref2", struct.unpack(">HH", d[p + 1:p + 5]))
            p += 5
        elif t == 15:
            p += 4
        else:
            raise ValueError("bad cp tag %d" % t)
        i += 1
    return cp, tags


def names(cp, tags):
    """Readable 'Class.name:desc' strings for all member refs, plus class names."""
    def s(i):
        v = cp[i]
        if isinstance(v, str):
            return v
        if v and v[0] == "ref1":
            return s(v[1])
        if v and v[0] == "ref2":
            a, b = v[1]
            return "%s.%s" % (s(a), s(b)) if tags.get(i) != 12 else "%s:%s" % (s(a), s(b))
        return ""
    out = []
    for i, t in tags.items():
        if t in (7, 9, 10, 11):
            out.append(s(i))
        if t in (15, 16, 17, 18):
            out.append("java/lang/invoke/ (constant tag %d)" % t)
    return out


def main():
    root = sys.argv[1]
    bad = 0
    count = 0
    for dp, _, fs in os.walk(root):
        for f in fs:
            if not f.endswith(".class"):
                continue
            path = os.path.join(dp, f)
            d = bytearray(open(path, "rb").read())
            cp, tags = parse_cp(d)
            for n in names(cp, tags):
                for bad_ref in FORBIDDEN:
                    if bad_ref in n:
                        print("%s: uses %s" % (path, n))
                        bad += 1
            d[4:8] = struct.pack(">HH", 0, 46)
            open(path, "wb").write(d)
            count += 1
    print("%d classes, %d problems, version set to 46.0" % (count, bad))
    sys.exit(1 if bad else 0)


if __name__ == "__main__":
    main()
