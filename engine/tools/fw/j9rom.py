#!/usr/bin/env python3
"""
j9rom.py - dump the classes of an IBM J9 .jxe image (the MIB HMI, /ifs/lsd.jxe)
as text: class, superclass, interfaces, fields, methods and, per method, the
string constants it loads and the methods/fields it references. Enough to read
how the HMI drives a DSI interface; not a decompiler.

    j9rom.py [-d] lsd.jxe outdir [package-prefix ...]

-d writes a full disassembly of every method instead of the reference list.

Writes one outdir/<class>.txt per class (classes filtered by the prefixes,
e.g. de/vw/mib/asl/internal/mirrorlink) and outdir/_classes.txt (all names).

J9 ROM layout (J9 2.3, little endian): SRP = self-relative int32 pointer,
J9UTF8 = u16 length + modified UTF-8. Header: signature, flags, romSize,
classCount, SRP jxe, SRP toc, SRP firstClass, SRP aot, 16-byte id.
TOC: classCount x (SRP name, SRP class).
"""
import os
import struct
import sys
import zipfile

# J9 bytecodes that take a u16 constant-pool index (standard JVM numbering,
# but J9 stores the operand little endian)
CP_U16 = {0x13: "ldc_w", 0x14: "ldc2_w", 0xb2: "getstatic", 0xb3: "putstatic",
          0xb4: "getfield", 0xb5: "putfield", 0xb6: "invokevirtual",
          0xb7: "invokespecial", 0xb8: "invokestatic", 0xb9: "invokeinterface",
          0xbb: "new", 0xbd: "anewarray", 0xc0: "checkcast", 0xc1: "instanceof"}
CP_U8 = {0x12: "ldc"}

# mnemonics for the disassembly (-d); J9 specials: 0xe7 invokeinterface2
# (op, 2 pad bytes, u16 cp index), 0xcb-0xd4 wide loads/stores, 0xd5 wide iinc
NAMES = dict(enumerate(
    "nop aconst_null iconst_m1 iconst_0 iconst_1 iconst_2 iconst_3 iconst_4 iconst_5 "
    "lconst_0 lconst_1 fconst_0 fconst_1 fconst_2 dconst_0 dconst_1 bipush sipush ldc "
    "ldc_w ldc2_w iload lload fload dload aload iload_0 iload_1 iload_2 iload_3 lload_0 "
    "lload_1 lload_2 lload_3 fload_0 fload_1 fload_2 fload_3 dload_0 dload_1 dload_2 "
    "dload_3 aload_0 aload_1 aload_2 aload_3 iaload laload faload daload aaload baload "
    "caload saload istore lstore fstore dstore astore istore_0 istore_1 istore_2 istore_3 "
    "lstore_0 lstore_1 lstore_2 lstore_3 fstore_0 fstore_1 fstore_2 fstore_3 dstore_0 "
    "dstore_1 dstore_2 dstore_3 astore_0 astore_1 astore_2 astore_3 iastore lastore "
    "fastore dastore aastore bastore castore sastore pop pop2 dup dup_x1 dup_x2 dup2 "
    "dup2_x1 dup2_x2 swap iadd ladd fadd dadd isub lsub fsub dsub imul lmul fmul dmul "
    "idiv ldiv fdiv ddiv irem lrem frem drem ineg lneg fneg dneg ishl lshl ishr lshr "
    "iushr lushr iand land ior lor ixor lxor iinc i2l i2f i2d l2i l2f l2d f2i f2l f2d d2i "
    "d2l d2f i2b i2c i2s lcmp fcmpl fcmpg dcmpl dcmpg ifeq ifne iflt ifge ifgt ifle "
    "if_icmpeq if_icmpne if_icmplt if_icmpge if_icmpgt if_icmple if_acmpeq if_acmpne goto "
    "jsr ret tableswitch lookupswitch ireturn lreturn freturn dreturn areturn return "
    "getstatic putstatic getfield putfield invokevirtual invokespecial invokestatic "
    "invokeinterface xxx new newarray anewarray arraylength athrow checkcast instanceof "
    "monitorenter monitorexit wide multianewarray ifnull ifnonnull goto_w jsr_w".split()))
NAMES.update({0xe7: "invokeinterface2"})
BRANCH = set(range(0x99, 0xa9)) | {0xc6, 0xc7}


def insn_size(code, i):
    op = code[i]
    if op in (0x10, 0x12, 0x15, 0x16, 0x17, 0x18, 0x19, 0x36, 0x37, 0x38, 0x39, 0x3a,
              0xa9, 0xbc):
        return 2
    if op in (0x11, 0x13, 0x14, 0x84, 0xb2, 0xb3, 0xb4, 0xb5, 0xb6, 0xb7, 0xb8, 0xb9,
              0xbb, 0xbd, 0xc0, 0xc1, 0xa7, 0xa8, 0xc6, 0xc7, 0xf9) or 0x99 <= op <= 0xa6 \
            or 0xcb <= op <= 0xd4:
        return 3
    if op == 0xc5:
        return 4
    if op in (0xc8, 0xd5, 0xe7):
        return 5
    if op in (0xaa, 0xab):
        pad = (4 - (i + 1) % 4) % 4
        b = i + 1 + pad
        if b + 12 > len(code):
            return len(code) - i
        if op == 0xaa:
            lo, hi = struct.unpack_from("<ii", code, b + 4)
            return 1 + pad + 12 + (hi - lo + 1) * 4
        n = struct.unpack_from("<i", code, b + 4)[0]
        return 1 + pad + 8 + n * 8
    return 1


class Rom:
    def __init__(self, data):
        self.d = data

    def u32(self, p):
        return struct.unpack_from("<I", self.d, p)[0]

    def i32(self, p):
        return struct.unpack_from("<i", self.d, p)[0]

    def u16(self, p):
        return struct.unpack_from("<H", self.d, p)[0]

    def srp(self, p):
        v = self.i32(p)
        return p + v if v else None

    def utf8_at(self, p):
        if p is None or p < 0 or p + 2 > len(self.d):
            return None
        n = self.u16(p)
        if n > 10000 or p + 2 + n > len(self.d):
            return None
        return self.d[p + 2:p + 2 + n].decode("utf-8", "replace")

    def str_ref(self, p):
        return self.utf8_at(self.srp(p))


class Method:
    pass


def read_method(r, p):
    m = Method()
    m.name = r.str_ref(p)
    m.sig = r.str_ref(p + 4)
    mod = r.u32(p + 8)
    m.mod = mod
    q = p + 12 + 2  # max_stack
    m.code = b""
    if mod & 0x100:
        # native: 8 bytes of arg/temp counts (arg count at +6), one byte per
        # argument type, padded to 4; then the optional parts as below
        argc = r.d[q + 6]
        q = (q + 8 + argc + 3) & ~3
        if mod & 0x02000000:
            q += 4
        if mod & 0x20000:
            caught = r.u16(q)
            thrown = r.u16(q + 2)
            q += 4 + caught * 16 + thrown * 4
        return m, q
    lo = r.u16(q)
    hi = r.d[q + 2]
    q += 4 + 2      # size lo/hi, argCount, tempCount
    size = lo + ((hi << 16) if mod & 0x8000 else 0)
    size *= 4
    m.code = r.d[q:q + size]
    q += size
    if mod & 0x02000000:
        q += 4
    q = (q + 3) & ~3
    if mod & 0x20000:
        caught = r.u16(q)
        thrown = r.u16(q + 2)
        q += 4 + caught * 16 + thrown * 4
    return m, q


def read_class(r, name, cp):
    c = {"name": name}
    c["super"] = r.str_ref(cp + 12)
    c["access"] = r.u32(cp + 16)
    icount = r.u32(cp + 20)
    ip = r.srp(cp + 24)
    c["interfaces"] = [r.str_ref(ip + 4 * i) for i in range(icount)] if ip else []
    mcount = r.u32(cp + 28)
    mp = r.srp(cp + 32)
    methods = []
    p = mp
    for _ in range(mcount):
        if p is None:
            break
        m, p = read_method(r, p)
        methods.append(m)
    c["methods"] = methods
    fcount = r.u32(cp + 36)
    fp = r.srp(cp + 40)
    fields = []
    p = fp
    for _ in range(fcount):
        if p is None:
            break
        fname, fsig, acc = r.str_ref(p), r.str_ref(p + 4), r.u32(p + 8)
        p += 12
        val = None
        if acc & 0x400000:
            val = r.u32(p)
            p += 4
            if acc & 0x40000:
                p += 4
        if acc & 0x40000000:
            p += 4
        fields.append((fname, fsig, acc, val))
    c["fields"] = fields
    rom_cp_count = r.u32(cp + 56)
    # constant pool follows the 15 header words after cpShapeDescription
    base = cp + 76 + 7 * 4
    pool = []
    for i in range(rom_cp_count):
        pos = base + 8 * i
        if pos + 8 > len(r.d):
            break
        val, typ = r.u32(pos), r.u32(pos + 4)
        if typ in (1, 2):  # string / class: SRP to UTF8
            s = r.utf8_at(pos + struct.unpack("<i", struct.pack("<I", val))[0])
            pool.append(("str" if typ == 1 else "class", s))
        elif typ == 0:
            pool.append(("int", val))
        elif typ <= 3 and val == 0:
            pool.append(("long", (val, typ)))
        else:
            # field/method ref: val = class cp index, typ = SRP to name&sig
            try:
                cls = r.str_ref(base + 8 * val) if val < rom_cp_count else None
                nas = pos + 4 + struct.unpack("<i", struct.pack("<I", typ))[0]
                n, s = r.str_ref(nas), r.str_ref(nas + 4)
                if n and s:
                    pool.append(("ref", (cls or name, n, s)))
                else:
                    pool.append(("raw", (val, typ)))
            except struct.error:
                pool.append(("raw", (val, typ)))
    c["pool"] = pool
    return c


def method_refs(m, pool):
    """Constants referenced by the method's bytecode."""
    out = []
    code = m.code
    i = 0
    while i < len(code):
        op = code[i]
        if op in CP_U16 or op == 0xe7:
            at = i + 3 if op == 0xe7 else i + 1
            idx = code[at] | (code[at + 1] << 8) if at + 1 < len(code) else 1 << 30
            if idx < len(pool):
                out.append((NAMES.get(op, hex(op)), pool[idx]))
        elif op in CP_U8 and i + 1 < len(code) and code[i + 1] < len(pool):
            out.append((CP_U8[op], pool[code[i + 1]]))
        i += insn_size(code, i)
    return out


def disasm(m, pool):
    """Full listing of one method."""
    lines = []
    code = m.code
    i = 0
    while i < len(code):
        op = code[i]
        n = insn_size(code, i)
        name = NAMES.get(op, "op_%02x" % op)
        arg = ""
        if op == 0x10:
            arg = str(struct.unpack_from("<b", code, i + 1)[0])
        elif op == 0x11:
            arg = str(struct.unpack_from("<h", code, i + 1)[0])
        elif op in BRANCH or op == 0xa7:
            arg = "-> %d" % (i + struct.unpack_from("<h", code, i + 1)[0])
        elif op in CP_U16 or op == 0xe7 or op in CP_U8:
            at = i + 3 if op == 0xe7 else i + 1
            idx = code[at] if op in CP_U8 else code[at] | (code[at + 1] << 8)
            arg = fmt_const(pool[idx]) if idx < len(pool) else "#%d" % idx
        elif op in (0x15, 0x16, 0x17, 0x18, 0x19, 0x36, 0x37, 0x38, 0x39, 0x3a):
            arg = str(code[i + 1])
        elif op == 0x84:
            arg = "%d %d" % (code[i + 1], struct.unpack_from("<b", code, i + 2)[0])
        elif op in (0xaa, 0xab):
            pad = (4 - (i + 1) % 4) % 4
            b = i + 1 + pad
            if op == 0xaa:
                d, lo, hi = struct.unpack_from("<iii", code, b)
                cases = ["%d->%d" % (lo + k, i + struct.unpack_from("<i", code, b + 12 + 4 * k)[0])
                         for k in range(hi - lo + 1)]
            else:
                d, cnt = struct.unpack_from("<ii", code, b)
                cases = ["%d->%d" % (struct.unpack_from("<i", code, b + 8 + 8 * k)[0],
                                     i + struct.unpack_from("<i", code, b + 12 + 8 * k)[0])
                         for k in range(cnt)]
            arg = "default->%d %s" % (i + d, " ".join(cases))
        lines.append("      %4d %-16s %s" % (i, name, arg))
        i += n
    return lines


def fmt_const(c):
    k, v = c
    if k == "ref":
        return "%s.%s%s" % v
    if k in ("str", "class"):
        return ('"%s"' % v) if k == "str" else "class " + str(v)
    return "%s %s" % (k, v)


def main():
    if len(sys.argv) < 3:
        print(__doc__)
        sys.exit(2)
    args = sys.argv[1:]
    full = "-d" in args
    if full:
        args.remove("-d")
    jxe, outdir, prefixes = args[0], args[1], args[2:]
    with zipfile.ZipFile(jxe) as z:
        data = z.read("rom.classes")
    r = Rom(data)
    count = r.u32(12)
    toc = r.srp(20)
    os.makedirs(outdir, exist_ok=True)
    names = []
    done = errors = 0
    for i in range(count):
        e = toc + 8 * i
        name, cp = r.str_ref(e), r.srp(e + 4)
        names.append(name or "?")
        if not name or (prefixes and not any(name.startswith(p) for p in prefixes)):
            continue
        try:
            c = read_class(r, name, cp)
        except (struct.error, IndexError, TypeError) as ex:
            errors += 1
            print("error in %s: %s" % (name, ex), file=sys.stderr)
            continue
        lines = ["class %s extends %s" % (name, c["super"])]
        if c["interfaces"]:
            lines.append("  implements " + ", ".join(map(str, c["interfaces"])))
        for fname, fsig, acc, val in c["fields"]:
            lines.append("  field %s %s%s" % (fname, fsig, "" if val is None else " = %d" % val))
        for m in c["methods"]:
            lines.append("  method %s%s  (%d bytes)" % (m.name, m.sig, len(m.code)))
            seen = []
            for op, const in method_refs(m, c["pool"]):
                t = "    %-16s %s" % (op, fmt_const(const))
                if t not in seen:
                    seen.append(t)
            lines.extend(disasm(m, c["pool"]) if full else seen)
        with open(os.path.join(outdir, name.replace("/", ".") + ".txt"), "w") as f:
            f.write("\n".join(lines) + "\n")
        done += 1
    with open(os.path.join(outdir, "_classes.txt"), "w") as f:
        f.write("\n".join(names) + "\n")
    print("%d classes in image, %d dumped, %d errors" % (count, done, errors))


if __name__ == "__main__":
    main()
