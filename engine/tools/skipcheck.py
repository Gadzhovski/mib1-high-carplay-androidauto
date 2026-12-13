#!/usr/bin/env python3
"""skipcheck.py a.crc b.crc - FFmpeg framecrc of a stream (a) and of the same
stream with a "nothing changed" picture after every picture (b, h264wp_file
-s). Passes when b is a with every picture shown twice: the real pictures
bit-identical, each inserted one identical to the picture before it."""
import sys


def crcs(path):
    out = []
    for line in open(path):
        if line.startswith('#') or not line.strip():
            continue
        f = [x.strip() for x in line.split(',')]
        out.append((f[4], f[5]))  # size, checksum
    return out


a, b = crcs(sys.argv[1]), crcs(sys.argv[2])
want = [x for x in a for _ in (0, 1)]
if b == want:
    print(f"skipcheck: {len(a)} pictures identical, {len(b) - len(a)} inserted pictures = their predecessor")
    sys.exit(0)
bad = next((i for i, (x, y) in enumerate(zip(b, want)) if x != y), min(len(b), len(want)))
print(f"skipcheck: DIFFERS at output picture {bad} ({len(a)} pictures, {len(b)} out, {len(want)} expected)")
sys.exit(1)
