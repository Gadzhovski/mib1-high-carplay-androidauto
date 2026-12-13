#!/usr/bin/env python3
"""Minimal QNX IFS extractor (read-only recon).
Handles: e.solutions 'ADOD'/'CIFS' zlib wrapper (MIB MMX images), raw IFS,
LZO-compressed IFS (RCC ifs-root). UCL is not supported.
Usage: ifsx.py <image> <outdir>
"""
import os, struct, sys, zlib

STARTUP_SIG = b'\xeb\x7e\xff\x00'


def lzo1x(src):
    out = bytearray(); ip = 0; state = 0
    if src[0] > 17:
        t = src[0] - 17; ip = 1
        out += src[ip:ip + t]; ip += t; state = 4 if t >= 4 else t
    while True:
        t = src[ip]; ip += 1
        if t >= 64:
            dist = 1 + ((t >> 2) & 7) + (src[ip] << 3); ip += 1
            ln = (t >> 5) + 1; nxt = t & 3
        elif t >= 32:
            ln = t & 31
            if ln == 0:
                while src[ip] == 0: ln += 255; ip += 1
                ln += 31 + src[ip]; ip += 1
            ln += 2
            dist = 1 + (src[ip] >> 2) + (src[ip + 1] << 6); nxt = src[ip] & 3; ip += 2
        elif t >= 16:
            ln = t & 7
            if ln == 0:
                while src[ip] == 0: ln += 255; ip += 1
                ln += 7 + src[ip]; ip += 1
            ln += 2
            dist = ((t & 8) << 11) + (src[ip] >> 2) + (src[ip + 1] << 6); nxt = src[ip] & 3; ip += 2
            if dist == 0:
                break
            dist += 0x4000
        else:
            if state == 0:
                ln = t
                if ln == 0:
                    while src[ip] == 0: ln += 255; ip += 1
                    ln += 15 + src[ip]; ip += 1
                ln += 3
                out += src[ip:ip + ln]; ip += ln; state = 4
                continue
            elif state < 4:
                dist = 1 + (t >> 2) + (src[ip] << 2); ip += 1; ln = 2
            else:
                dist = 0x801 + (t >> 2) + (src[ip] << 2); ip += 1; ln = 3
            nxt = t & 3
        s = len(out) - dist
        if dist >= ln:
            out += out[s:s + ln]
        else:
            for i in range(ln):
                out.append(out[s + i])
        if nxt:
            out += src[ip:ip + nxt]; ip += nxt
        state = nxt
    return bytes(out)


def unwrap(d):
    """Strip the e.solutions MMX wrapper (ADOD / CIFS header + zlib streams)."""
    if d[:8] == b'A\xffD\xffO\xffD\xff' or d[:4] == b'CIFS':
        o = 0x800; out = bytearray()
        while o < len(d) and d[o] == 0x78:
            dz = zlib.decompressobj(); out += dz.decompress(d[o:])
            o = len(d) - len(dz.unused_data)
            while o < len(d) and d[o] != 0x78: o += 1
        return bytes(out)
    return d


def decompress_startup(d, so):
    (sig, ver, f1, f2, hsz, mach, svaddr, bias, img_paddr, ram_paddr, ram_size,
     startup_size, stored_size, ifs_paddr, ifs_size) = struct.unpack_from('<4sHBBHHIIIIIIIII', d, so)
    comp = f1 & 0x1c
    print(f'  startup@{so:#x} flags1={f1:#x} machine={mach:#x} comp={comp:#x} '
          f'startup_size={startup_size:#x} imagefs_size={ifs_size:#x}')
    for start in (so - 8, so):
        p = start + startup_size
        if comp == 0:
            if d[p:p + 7] == b'imagefs':
                return d[p:p + ifs_size]
        elif comp == 0x08:
            out = bytearray(); q = p
            try:
                while True:
                    ln = (d[q] << 8) | d[q + 1]; q += 2
                    if ln == 0: break
                    out += lzo1x(d[q:q + ln]); q += ln
            except Exception as e:
                if not out: continue
                print('  lzo stopped:', e)
            if out[:7] == b'imagefs':
                return bytes(out)
        else:
            print('  unsupported compression (UCL) - skip'); return None
    return None


def parse_imagefs(fs, outdir, log):
    flags = fs[7]
    (image_size, hdr_dir_size, dir_offset) = struct.unpack_from('<III', fs, 8)
    mount = fs[0x58:fs.index(b'\0', 0x58)].decode(errors='replace')
    log.write(f'# imagefs size={image_size:#x} mountpoint={mount!r} flags={flags:#x}\n')
    o = dir_offset; n = 0
    while o < len(fs):
        size, ext, ino, mode, gid, uid, mtime = struct.unpack_from('<HHIIIII', fs, o)
        if size == 0: break
        body = fs[o + 24:o + size]
        ftype = mode & 0o170000
        if ftype == 0o040000:
            name = body.split(b'\0')[0].decode(errors='replace')
            os.makedirs(os.path.join(outdir, name), exist_ok=True)
            log.write(f'd {mode:07o} {name}\n')
        elif ftype == 0o100000:
            foff, fsz = struct.unpack_from('<II', body, 0)
            name = body[8:].split(b'\0')[0].decode(errors='replace')
            path = os.path.join(outdir, name)
            os.makedirs(os.path.dirname(path) or outdir, exist_ok=True)
            with open(path, 'wb') as fh: fh.write(fs[foff:foff + fsz])
            log.write(f'f {mode:07o} {fsz:10d} {name}\n')
        elif ftype == 0o120000:
            soff, ssz = struct.unpack_from('<HH', body, 0)
            name = body[4:].split(b'\0')[0].decode(errors='replace')
            tgt = body[4 + soff:4 + soff + ssz].decode(errors='replace')
            log.write(f'l {name} -> {tgt}\n')
        else:
            name = body[8:].split(b'\0')[0].decode(errors='replace')
            log.write(f'c {mode:07o} {name}\n')
        o += size; n += 1
    return n


def main():
    img, outdir = sys.argv[1], sys.argv[2]
    d = unwrap(open(img, 'rb').read())
    os.makedirs(outdir, exist_ok=True)
    log = open(os.path.join(outdir, '_listing.txt'), 'w')
    idx = 0; pos = 0
    while True:
        so = d.find(STARTUP_SIG, pos)
        if so < 0: break
        pos = so + 4
        fs = decompress_startup(d, so)
        if fs:
            sub = os.path.join(outdir, f'ifs{idx}'); os.makedirs(sub, exist_ok=True)
            n = parse_imagefs(fs, sub, log); print(f'  -> {n} dirents into {sub}'); idx += 1
    if idx == 0:
        p = d.find(b'imagefs')
        if p >= 0:
            sub = os.path.join(outdir, 'ifs0'); os.makedirs(sub, exist_ok=True)
            n = parse_imagefs(d[p:], sub, log); print(f'  -> {n} dirents (bare imagefs) into {sub}')
    log.close()


if __name__ == '__main__':
    main()
