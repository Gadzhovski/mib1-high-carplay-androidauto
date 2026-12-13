#!/usr/bin/env python3
"""tile_rgba.py tile.png out.rgba - the MENU tile picture as the HMI keeps its
skin pictures (BufferImage format 7): 196x200 raw R,G,B,A bytes, straight
(not premultiplied) alpha, rows top to bottom - like the records of
images.mif (docs/HMI_HOOK.md "The tile's text and icon")."""
import sys
from PIL import Image
im = Image.open(sys.argv[1]).convert('RGBA')
if im.size != (196, 200):
    sys.exit("tile picture must be 196x200, not %dx%d" % im.size)
data = im.tobytes()
assert len(data) == 196 * 200 * 4
open(sys.argv[2], 'wb').write(data)
