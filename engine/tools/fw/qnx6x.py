#!/usr/bin/env python3
"""Minimal read-only QNX6 (power-safe) filesystem lister/extractor (MIB app.img).
Usage: qnx6x.py <image> list            -> prints tree with sizes
       qnx6x.py <image> extract <outdir> [path-prefix ...]
"""
import os, struct, sys

SB_OFF = 0x2000
MAGIC = 0x68191122


class Q6:
    def __init__(self, path):
        self.f = open(path, 'rb')
        self.f.seek(SB_OFF); sb = self.f.read(512)
        assert struct.unpack_from('<I', sb, 0)[0] == MAGIC, 'not qnx6'
        self.bs = struct.unpack_from('<I', sb, 48)[0]
        self.nblocks = struct.unpack_from('<I', sb, 60)[0]
        self.data0 = SB_OFF + 0x1000
        self.f.seek(self.data0 + self.nblocks * self.bs); sb2 = self.f.read(512)
        if len(sb2) == 512 and struct.unpack_from('<I', sb2, 0)[0] == MAGIC and \
                struct.unpack_from('<Q', sb2, 8)[0] > struct.unpack_from('<Q', sb, 8)[0]:
            sb = sb2
        self.inode_root = self._root(sb, 72)
        self.long_root = self._root(sb, 232)
        self.ppb = self.bs // 4

    def _root(self, sb, off):
        return struct.unpack_from('<Q', sb, off)[0], struct.unpack_from('<16I', sb, off + 8), sb[off + 72]

    def blk(self, n):
        self.f.seek(self.data0 + n * self.bs); return self.f.read(self.bs)

    def bmap(self, ptrs, levels, idx):
        bits = self.ppb.bit_length() - 1
        p = ptrs[idx >> (bits * levels)]
        for lvl in range(levels - 1, -1, -1):
            if p == 0xffffffff: return None
            p = struct.unpack_from('<I', self.blk(p), ((idx >> (bits * lvl)) & (self.ppb - 1)) * 4)[0]
        return None if p == 0xffffffff else p

    def read(self, ptrs, levels, size):
        out = bytearray()
        for i in range((size + self.bs - 1) // self.bs):
            p = self.bmap(ptrs, levels, i)
            out += self.blk(p) if p is not None else b'\0' * self.bs
        return bytes(out[:size])

    def inode(self, ino):
        off = (ino - 1) * 128
        d = self.blk(self.bmap(self.inode_root[1], self.inode_root[2], off // self.bs))[off % self.bs:][:128]
        return (struct.unpack_from('<Q', d, 0)[0], struct.unpack_from('<H', d, 32)[0],
                struct.unpack_from('<16I', d, 36), d[100])

    def longname(self, idx):
        d = self.blk(self.bmap(self.long_root[1], self.long_root[2], idx))
        return d[2:2 + struct.unpack_from('<H', d, 0)[0]].decode(errors='replace')

    def listdir(self, ino):
        size, mode, ptrs, levels = self.inode(ino)
        d = self.read(ptrs, levels, size)
        for o in range(0, len(d), 32):
            dino, dsz = struct.unpack_from('<IB', d, o)
            if dino == 0: continue
            name = self.longname(struct.unpack_from('<I', d, o + 8)[0]) if dsz > 27 else \
                d[o + 5:o + 5 + dsz].decode(errors='replace')
            if name not in ('.', '..'):
                yield name, dino

    def walk(self, ino=1, path=''):
        for name, dino in self.listdir(ino):
            size, mode, ptrs, levels = self.inode(dino)
            p = f'{path}/{name}'
            yield p, dino, size, mode
            if (mode & 0o170000) == 0o040000:
                yield from self.walk(dino, p)


def main():
    q = Q6(sys.argv[1]); cmd = sys.argv[2]
    if cmd == 'list':
        for p, ino, size, mode in q.walk():
            t = {0o040000: 'd', 0o120000: 'l', 0o100000: 'f'}.get(mode & 0o170000, '?')
            extra = ''
            if t == 'l':
                s, m, ptrs, lv = q.inode(ino); extra = ' -> ' + q.read(ptrs, lv, s).decode(errors='replace')
            print(f'{t} {size:11d} {p}{extra}')
    elif cmd == 'extract':
        out = sys.argv[3]; prefixes = sys.argv[4:] or ['/']
        for p, ino, size, mode in q.walk():
            if any(p.startswith(x) for x in prefixes) and (mode & 0o170000) == 0o100000:
                dst = os.path.join(out, p.lstrip('/'))
                os.makedirs(os.path.dirname(dst), exist_ok=True)
                s, m, ptrs, lv = q.inode(ino)
                with open(dst, 'wb') as fh: fh.write(q.read(ptrs, lv, s))


if __name__ == '__main__':
    main()
