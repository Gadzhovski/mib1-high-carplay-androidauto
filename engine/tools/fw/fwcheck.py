#!/usr/bin/env python3
"""
fwcheck.py - does our CarPlay / Android Auto tool fit this MIB1 High firmware?

    fwcheck.py profile NAME SOURCE        -> build/fwcheck/NAME/ (profile.json + class shapes)
    fwcheck.py compare REF NAME           -> the report (build/fwcheck/NAME/report.txt)
    fwcheck.py check NAME SOURCE [REF]    -> both (REF default: S1054)

SOURCE is either
  - an update package folder (metainfo2.txt, MMX1/app/40/default/app.img,
    MMX1/mifs-stage2/40/default/mifs-stage2.img), or
  - a unit backup folder (*-lsd.jxe, *-GEM.jar) plus the unit's app.img given as
    SOURCE:APPIMG (the unit's backup has no usable MMX boot image).

What our tool depends on in the firmware, and how each is checked (every item
is read from the files only; nothing is run):
  start file      lsd.sh / bundles.properties: fingerprint; our patch applies
                  (make_hook_files.py, the same code Install uses)
  Java API        every java/org.osgi/org.dsi member the hook calls exists
                  (j9api.py check of java/build/classes against this lsd.jxe)
  HMI internals   the classes the hook reaches by name (key dispatcher, tile
                  picture/text, cluster BAP, datapool): fields, methods,
                  super class identical to the reference (a difference is
                  listed: it needs a look, it is not automatically broken)
  tile switch     ModelDataPoolIds.TESTMODE_MIRRORLINK (Tile.java uses 23875)
  tile picture    skinN/mapping.txt has the MirrorLink tile; images.mif 196x200x4
  native          the libraries carplayd loads and every symbol it takes from
                  them; DMRCClient; io-media and nvaudio channel names
  green menu      GEM.jar fingerprint (the launcher's menu format)
Firmware stays local (build/fwcheck is ignored by git): never publish it.
"""
import hashlib
import json
import os
import re
import subprocess
import sys
import zipfile

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, "..", ".."))
OUT = os.path.join(ROOT, "build", "fwcheck")
sys.path.insert(0, HERE)
sys.path.insert(0, os.path.join(ROOT, "tools", "mib", "hook"))
import j9rom  # noqa: E402

# app.img paths (the app partition, /mnt/app on the unit)
APP_FILES = [
    "/eso/hmi/lsd/lsd.sh", "/eso/hmi/lsd/config/target/bundles.properties", "/eso/hmi/lsd/jars/GEM.jar",
    "/eso/bin/apps/DMRCClient", "/root/lib-target/libnvomx.so", "/root/lib-target/libcgdrv.so",
    "/root/lib-target/libnvaudio.so", "/root/lib-target/libusbdi.so.2", "/armle/usr/sbin/io-media-nvidia",
    "/armle/usr/lib/libEGL.so.1", "/armle/usr/lib/libGLESv2.so.1", "/armle/usr/lib/libKD.so.1",
] + ["/eso/hmi/lsd/Resources/skin%d/%s" % (k, f) for k in (1, 2, 3, 4) for f in ("mapping.txt", "images.mif")]

TILE_NAME = "/Main_Menu/Mirror_Link_NC/"  # Hook DEFAULTS tile.name
# generated numbers the hook uses (Tile.java reads them by name; these are the S1054 fallbacks)
CONSTS = [("generated/de/vw/mib/datapool/nontarget/ModelDataPoolIds", "TESTMODE_MIRRORLINK", 23875),
          ("generated/de/vw/mib/event/nontarget/EventMap", "EID_MENU_DESKTOP_FLOWLIST_LIST_ITEM_MIRROR_LINK_BUTTON_RELEASED", 3435)]

# the HMI classes the hook reaches by name (Keys, Again, Tile, TileLook, Cluster, Dsi)
WATCH = [
    "de/esolutions/fw/dsi/base/ListenerMap", "de/esolutions/fw/dsi/base/AbstractDispatcher",
    "de/esolutions/fw/dsi/base/AbstractProvider", "de/esolutions/fw/dsi/keypanel/",
    "de/vw/mib/asl/internal/bap/ServiceManager", "de/vw/mib/bap/internal/dispatcher/BAPDispatcherTarget",
    "de/vw/mib/bap/internal/datapool/", "de/vw/mib/bap/internal/lcu/",
    "de/vw/mib/bap/mqbab/audiosd/", "de/vw/mib/bap/mqbab/telephone/", "de/vw/mib/bap/mqbab/navsd/",
    "de/vw/mib/bap/mqbab/generated/audiosd/serializer/", "de/vw/mib/bap/mqbab/generated/telephone/serializer/",
    "de/vw/mib/graphics/image/internal/CachingImageManager", "de/vw/mib/graphics/image/internal/ServiceManager",
    "de/vw/mib/graphics/image/BufferImage", "de/vw/mib/collections/HashCodeBuilder",
    "de/vw/mib/lsctng/internal/", "de/vw/mib/skin/internal/ServiceManager",
    "de/vw/mib/datapool/I18nListener", "de/vw/mib/datapool/internal/ServiceManager",
    "de/vw/mib/view/internal/ServiceManager", "de/vw/mib/widgets/internal/ServiceManager",
    "de/vw/mib/cache/Cacheable",
]

# what carplayd takes from the car's libraries (target/*.c), by library
DLSYM_LIBS = {"libnvomx.so": "OMX_", "libnvaudio.so": "nvaudio_", "libKD.so": "kd", "libEGL.so": "egl",
              "libGLESv2.so": "gl"}
# found by the search path (supervisor LD_LIBRARY_PATH): the graphics ones come from
# the MMX boot image's /lib (the app image's armle/usr/lib copies are other builds)
BOOT_ONLY = ("libKD.so", "libEGL.so", "libGLESv2.so")
NAMES = {"io-media-nvidia": ["MIX_MP1_O"], "libnvaudio.so": ["ANN1", "ANN2", "SSE_REC"]}


def sha1(p):
    h = hashlib.sha1()
    with open(p, "rb") as f:
        for b in iter(lambda: f.read(1 << 20), b""):
            h.update(b)
    return h.hexdigest()


def run(*a):
    return subprocess.run(list(a), capture_output=True, text=True)


def carplayd_symbols():
    """every symbol carplayd dlsym()s, from the sources"""
    syms = set()
    for f in os.listdir(os.path.join(ROOT, "target")):
        if f.endswith(".c"):
            t = open(os.path.join(ROOT, "target", f), errors="replace").read()
            syms.update(re.findall(r'dlsym\([^,]+,\s*"(\w+)"', t))
            syms.update(re.findall(r'SYM\(\w+,\s*(\w+)\)', t))
    out = {}
    for lib, pre in DLSYM_LIBS.items():
        out[lib] = sorted(s for s in syms if s.startswith(pre))
    return out


def elf_dynsyms(path, defined=True):
    """the dynamic symbols of a 32-bit little-endian ELF, read through its
    program headers (boot-image files are pre-linked and have no section
    headers, so readelf cannot list them): defined ones, or the undefined"""
    import struct
    d = open(path, "rb").read()
    if d[:4] != b"\x7fELF" or d[4] != 1:
        return set()
    phoff, = struct.unpack_from("<I", d, 28)
    phentsize, phnum = struct.unpack_from("<HH", d, 42)
    loads, dyn = [], None
    for i in range(phnum):
        t, off, va, pa, fsz, msz, fl, al = struct.unpack_from("<8I", d, phoff + i * phentsize)
        if t == 1:
            loads.append((va, off, fsz))
        elif t == 2:
            dyn = (off, fsz)
    if not dyn:
        return set()

    def at(va):
        for v, o, n in loads:
            if v <= va < v + n:
                return o + va - v
        return None
    tags = {}
    for i in range(dyn[1] // 8):
        tag, val = struct.unpack_from("<iI", d, dyn[0] + 8 * i)
        if tag == 0:
            break
        tags.setdefault(tag, val)
    symtab, strtab, hsh = at(tags.get(6, -1)), at(tags.get(5, -1)), at(tags.get(4, -1))
    if symtab is None or strtab is None or hsh is None:
        return set()
    nsym = struct.unpack_from("<I", d, hsh + 4)[0]
    out = set()
    for i in range(1, nsym):
        name, value, size, info, other, shndx = struct.unpack_from("<IIIBBH", d, symtab + 16 * i)
        if not defined and shndx == 0 and info >> 4 == 2:
            continue  # weak and undefined: optional
        if (shndx != 0) == defined:
            e = d.index(b"\0", strtab + name)
            out.add(d[strtab + name:e].decode("latin-1"))
    return out


def exported(lib):
    return elf_dynsyms(lib, True)


def shape(r, name, cp):
    c = j9rom.read_class(r, name, cp)
    lines = ["super %s" % c["super"], "implements %s" % " ".join(sorted(x for x in c["interfaces"] if x))]
    lines += sorted("field %s %s" % (f[0], f[1]) for f in c["fields"])
    lines += sorted("method %s%s" % (m.name, m.sig) for m in c["methods"])
    return lines, c


def java_profile(jxe, d):
    data = zipfile.ZipFile(jxe).read("rom.classes")
    r = j9rom.Rom(data)
    n, toc = r.u32(12), r.srp(20)
    shapes, const = {}, {}
    cnames = {c[0]: c for c in CONSTS}
    for i in range(n):
        e = toc + 8 * i
        name = r.str_ref(e)
        if not name:
            continue
        watched = any(name == w or (w.endswith("/") and name.startswith(w)) for w in WATCH)
        if not watched and name not in cnames:
            continue
        lines, c = shape(r, name, r.srp(e + 4))
        if watched:
            shapes[name] = lines
        if name in cnames:
            for f in c["fields"]:
                if f[0] == cnames[name][1]:
                    const[f[0]] = f[3]
                    if not any(m.name == "<clinit>" for m in c["methods"]):
                        const[f[0] + ".safe"] = True
    api = os.path.join(d, "api.txt")
    sys.path.insert(0, os.path.join(ROOT, "java"))
    import j9api
    j9api.dump(jxe, api)
    chk = run(sys.executable, os.path.join(ROOT, "java", "j9api.py"), "check", api, os.path.join(ROOT, "java", "build", "classes"))
    return {"classes": len(shapes), "consts": const, "api_ok": chk.returncode == 0,
            "api_out": (chk.stdout + chk.stderr).strip().splitlines()[-12:]}, shapes


def skins(app):
    res = []
    for k in (1, 2, 3, 4):
        d = os.path.join(app, "eso/hmi/lsd/Resources/skin%d" % k)
        m = os.path.join(d, "mapping.txt")
        if not os.path.isfile(m):
            continue
        idx = None
        for line in open(m, errors="replace"):
            if TILE_NAME in line:
                p = [x.strip() for x in line.split("=")]
                try:
                    idx = int(p[1])
                except (IndexError, ValueError):
                    pass
        size = None
        mif = os.path.join(d, "images.mif")
        if idx is not None and os.path.isfile(mif):
            with open(mif, "rb") as f:
                pos = 10
                for i in range(idx + 1):
                    f.seek(pos)
                    h = f.read(16)
                    if len(h) < 16:
                        break
                    w, hh, bpp, ln = (int.from_bytes(h[j:j + 4], "little") for j in (0, 4, 8, 12))
                    if i == idx:
                        size = [w, hh, bpp]
                    pos += 16 + ln
        res.append({"skin": k, "mif": idx, "size": size})
    return res


def find_lib(name, dirs):
    for d in dirs:
        for root, _, files in os.walk(d):
            if name in files:
                return os.path.join(root, name)
    return None


def profile(name, source):
    d = os.path.join(OUT, name)
    os.makedirs(d, exist_ok=True)
    app_img, jxe, stage2, gem, stage1 = None, None, None, None, []
    if ":" in source:
        source, app_img = source.split(":", 1)
    if os.path.isfile(os.path.join(source, "metainfo2.txt")):
        app_img = app_img or os.path.join(source, "MMX1/app/40/default/app.img")
        stage2 = os.path.join(source, "MMX1/mifs-stage2/40/default/mifs-stage2.img")
        st1 = os.path.join(source, "MMX1/mifs-stage1/40/default")
        stage1 = [os.path.join(st1, f) for f in sorted(os.listdir(st1))] if os.path.isdir(st1) else []
    else:
        for f in os.listdir(source):
            if f.endswith("-lsd.jxe"):
                jxe = os.path.join(source, f)
            if f.endswith("-GEM.jar"):
                gem = os.path.join(source, f)
    app = os.path.join(d, "app")
    if not os.path.isdir(app):
        run(sys.executable, "-I", os.path.join(HERE, "qnx6x.py"), app_img, "extract", app, *APP_FILES)
    ifs = os.path.join(d, "stage2")
    if stage2 and not os.path.isdir(ifs):
        run(sys.executable, "-I", os.path.join(HERE, "ifsx.py"), stage2, ifs)
    ifs1 = os.path.join(d, "stage1")
    if stage1 and not os.path.isdir(ifs1):
        for k, img in enumerate(stage1):
            run(sys.executable, "-I", os.path.join(HERE, "ifsx.py"), img, os.path.join(ifs1, str(k)))
    if stage2:
        jxe = find_lib("lsd.jxe", [ifs])
    p = {"name": name, "source": os.path.abspath(source), "stage2": bool(stage2)}
    files = {}
    for f in APP_FILES:
        q = os.path.join(app, f.lstrip("/"))
        if os.path.isfile(q):
            files[f] = sha1(q)
    files["lsd.jxe"] = sha1(jxe) if jxe else None
    if gem:
        files["/eso/hmi/lsd/jars/GEM.jar"] = sha1(gem)
    p["files"] = files
    # the start file: our patch, exactly as Install builds it
    import make_hook_files as mh
    for key, fn, f in (("lsd_patch", mh.patch_lsd, "eso/hmi/lsd/lsd.sh"),
                       ("bundles_patch", mh.patch_bundles, "eso/hmi/lsd/config/target/bundles.properties")):
        q = os.path.join(app, f)
        try:
            fn(open(q, newline="").read())
            p[key] = "applies"
        except SystemExit as e:
            p[key] = "FAILS: %s" % e
        except FileNotFoundError:
            p[key] = "FAILS: file missing"
    bp = os.path.join(app, "eso/hmi/lsd/config/target/bundles.properties")
    p["lsctng"] = bool(os.path.isfile(bp) and "de.vw.mib.lsctng.internal.Activator" in open(bp, errors="replace").read())
    j, shapes = java_profile(jxe, d)
    p["java"] = j
    with open(os.path.join(d, "shapes.json"), "w") as f:
        json.dump(shapes, f, indent=0, sort_keys=True)
    p["skins"] = skins(app)
    # native: the libraries (app.img, and the boot image when the source has one)
    dirs = [app] + ([ifs, ifs1] if stage2 else [])
    nat = {}
    for lib, syms in carplayd_symbols().items():
        if lib in BOOT_ONLY and not stage2:
            nat[lib] = {"found": True, "unchecked": True}
            continue
        q = find_lib(lib, [ifs] if lib in BOOT_ONLY else dirs)
        if not q:
            nat[lib] = {"found": False}
            continue
        ex = exported(q)
        nat[lib] = {"found": True, "missing": [s for s in syms if s not in ex], "needed": len(syms)}
    for lib, words in NAMES.items():
        q = find_lib(lib, dirs)
        txt = open(q, "rb").read() if q else b""
        nat.setdefault(lib, {"found": bool(q)})["names_missing"] = [w for w in words if w.encode() not in txt]
    if stage2:  # carplayd's NEEDED libraries and their symbols (only the boot image has them)
        need = elf_dynsyms(os.path.join(ROOT, "build", "qnx", "carplayd"), False)
        have = set()
        for lib in ("libc.so.3", "libm.so.2", "libsocket.so.3", "libasound.so.2", "libusbdi.so.2"):
            q = find_lib(lib, dirs)
            if q:
                have |= exported(q)
        nat["carplayd NEEDED"] = {"found": True, "missing": sorted(s for s in need if s and s not in have)}
    nat["DMRCClient"] = {"found": "/eso/bin/apps/DMRCClient" in files}
    # green menu: the launcher's menu through this firmware's own GEM parser, with
    # its own menu files (test-gem of the repository's Makefile)
    lp = os.path.abspath(os.path.join(ROOT, ".."))   # the repository root (its Makefile has test-gem)
    gj = gem or os.path.join(app, "eso/hmi/lsd/jars/GEM.jar")
    eng = os.path.join(d, "gemcar")
    if not os.path.isdir(eng):
        run(sys.executable, "-I", os.path.join(HERE, "qnx6x.py"), app_img, "extract", eng, "/eso/hmi/engdefs")
    g = run("make", "-s", "-C", lp, "test-gem", "GEMJAR=" + os.path.abspath(gj),
            "CAR_ENGDEFS=" + os.path.join(eng, "eso/hmi/engdefs")) if os.path.isdir(lp) and os.path.isfile(gj) else None
    p["gem"] = {"ok": bool(g and "PASS the unit's GEM parser" in g.stdout),
                "out": ((g.stdout + g.stderr).strip().splitlines()[-3:]) if g else ["repository Makefile not found"]}
    p["native"] = nat
    with open(os.path.join(d, "profile.json"), "w") as f:
        json.dump(p, f, indent=1, sort_keys=True)
    return p


def load(name):
    d = os.path.join(OUT, name)
    return json.load(open(os.path.join(d, "profile.json"))), json.load(open(os.path.join(d, "shapes.json")))


def compare(ref, name):
    R, RS = load(ref)
    T, TS = load(name)
    out, verdicts = [], []

    def item(state, area, text):
        verdicts.append(state)
        out.append("%-6s %-14s %s" % (state, area, text))

    rf, tf = R["files"], T["files"]
    same = lambda k: rf.get(k) and rf.get(k) == tf.get(k)  # noqa: E731
    # start file
    if same("/eso/hmi/lsd/lsd.sh"):
        item("OK", "start file", "lsd.sh identical to %s" % ref)
    elif T["lsd_patch"] == "applies":
        item("ADAPT", "start file", "lsd.sh differs from %s but our patch applies: add its fingerprint to Install" % ref)
    else:
        item("NO", "start file", "lsd.sh: our patch does not apply (%s)" % T["lsd_patch"])
    if T["bundles_patch"] != "applies":
        item("NO", "start file", "bundles.properties: %s" % T["bundles_patch"])
    elif same("/eso/hmi/lsd/config/target/bundles.properties"):
        item("OK", "start file", "bundles.properties identical")
    else:
        item("ADAPT", "start file", "bundles.properties differs, our patch applies: add its fingerprint")
    item("OK" if T["lsctng"] else "CHECK", "tile text", "LscTNG text updater %s" % ("started" if T["lsctng"] else "NOT in bundles.properties"))
    # Java
    j = T["java"]
    if same("lsd.jxe"):
        item("OK", "HMI software", "lsd.jxe identical to %s" % ref)
    else:
        item("OK" if j["api_ok"] else "NO", "Java API", "every Java/OSGi/DSI call of the hook %s" %
             ("exists" if j["api_ok"] else "does NOT exist: " + " | ".join(j["api_out"])))
        diff = []
        for c in sorted(set(RS) | set(TS)):
            if c not in TS:
                diff.append("%s: missing" % c)
            elif c not in RS:
                diff.append("%s: new" % c)
            elif RS[c] != TS[c]:
                gone = [x for x in RS[c] if x not in TS[c]]
                new = [x for x in TS[c] if x not in RS[c]]
                diff.append("%s: %s" % (c, "; ".join(["-" + x for x in gone] + ["+" + x for x in new])[:400]))
        if diff:
            item("CHECK", "HMI internals", "%d of %d watched classes differ:" % (len(diff), len(set(RS) | set(TS))))
            out.extend("        " + x for x in diff[:60])
        else:
            item("OK", "HMI internals", "all %d watched classes identical in shape" % len(RS))
    for cls, fld, dflt in CONSTS:
        v = j["consts"].get(fld)
        safe = j["consts"].get(fld + ".safe")
        if v is None:
            item("NO", "tile numbers", "%s not in %s: the hook falls back to %d (wrong here)" % (fld, cls.split("/")[-1], dflt))
        elif not safe:
            item("CHECK", "tile numbers", "%s = %d, but its class has start-up code: the hook reads it" % (fld, v))
        else:
            item("OK", "tile numbers", "%s = %d (read by name by the hook%s)" % (fld[:40], v, "" if v == dflt else "; S1054 had %d" % dflt))
    # tile picture
    sk = T["skins"]
    bad = [s for s in sk if s["mif"] is None or s["size"] != [196, 200, 4]]
    item("OK" if sk and not bad else ("NO" if not sk else "CHECK"), "tile picture",
         "; ".join("skin%d mif %s %s" % (s["skin"], s["mif"], "x".join(map(str, s["size"])) if s["size"] else "-") for s in sk) or "no skins")
    # native
    for lib, v in sorted(T["native"].items()):
        if not v.get("found"):
            item("NO", "native", "%s not found" % lib)
            continue
        miss = v.get("missing", []) + v.get("names_missing", [])
        if v.get("unchecked"):
            item("CHECK", "native", "%s: in the MMX boot image, not in this source - not checked" % lib)
        elif miss:
            item("NO", "native", "%s: missing %s" % (lib, " ".join(miss)))
        else:
            item("OK", "native", "%s%s" % (lib, " (%d symbols)" % v["needed"] if "needed" in v else ""))
    if not T["stage2"]:
        item("CHECK", "native", "no MMX boot image in this source: libc/libm/libsocket/libasound not checked")
    # green menu
    gm = T.get("gem", {})
    item("OK" if gm.get("ok") else "NO", "green menu", "the launcher's menu through this firmware's GEM parser: %s" %
         ("0 errors, all screens" if gm.get("ok") else " | ".join(gm.get("out", []))))
    worst = "NO" if "NO" in verdicts else "ADAPT" if "ADAPT" in verdicts else "CHECK" if "CHECK" in verdicts else "OK"
    words = {"OK": "WORKS as tested on %s" % ref, "CHECK": "PROBABLY WORKS - the CHECK items need a look",
             "ADAPT": "WORKS AFTER SMALL CHANGES (the ADAPT items)", "NO": "DOES NOT WORK as is (the NO items)"}
    head = ["%s vs %s: %s" % (name, ref, words[worst]), ""]
    txt = "\n".join(head + out) + "\n"
    open(os.path.join(OUT, name, "report.txt"), "w").write(txt)
    return txt


def main():
    a = sys.argv[1:]
    if len(a) >= 3 and a[0] == "profile":
        profile(a[1], a[2])
    elif len(a) == 3 and a[0] == "compare":
        print(compare(a[1], a[2]), end="")
    elif len(a) >= 3 and a[0] == "check":
        profile(a[1], a[2])
        print(compare(a[3] if len(a) > 3 else "S1054", a[1]), end="")
    else:
        print(__doc__)
        sys.exit(2)


if __name__ == "__main__":
    main()
