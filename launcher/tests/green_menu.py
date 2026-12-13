#!/usr/bin/env python3
"""green_menu.py - the green-menu pictures in the docs (docs/images/green_menu_*.png).

    green_menu.py ESD SHOTS OUT            draw the pictures into OUT
    green_menu.py --check ESD SHOTS OUT    are the pictures in OUT still right?

Drawn from the real thing, never typed by hand: the menu file the car reads
(ESD, made by menu.py) and what the entries really print (SHOTS: the outputs
test_actions.sh keeps from its sandbox runs of Check, Install and Remove).
OUT/green_menu.txt lists every line drawn; --check rebuilds that list and
fails when the menu or an entry's output changed (make pictures redraws).

The look follows the car's green menu (black, green text, framed; entries
that run something are buttons; sub-pages at the end of a page, names in
lower case as the car shows them). The car's own first page lists its pages
first; their order and names can differ between units.
"""
import os
import re
import sys

W, H = 1280, 640
GREEN, DARK, BAND, WHITE = (0, 255, 0), (0, 70, 0), (12, 40, 12), (230, 230, 230)
ROW0, ROW, ROWS = 90, 40, 13            # first row's middle, row height, rows on a page
FONT = "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf"
MONO = "/usr/share/fonts/truetype/dejavu/DejaVuSansMono.ttf"
CAR_PAGES = ["configsets", "mmx", "version", "debugging", "rcc"]   # S1054's own first page


def parse(esd):
    """screen name -> (parent, [(kind, text)]) in file order; sub-pages appended."""
    screens, order, cur = {}, [], None
    for line in open(esd, encoding="utf-8"):
        m = re.match(r"screen\s+(\S+)\s+(\S+)", line)
        if m:
            cur = m.group(1).lower()
            screens[cur] = (m.group(2).lower(), [])
            order.append(cur)
            kind = None
            continue
        m = re.match(r"(keyValue|script)\b", line)
        if m:
            kind = m.group(1)
        m = re.match(r'\s+label\s+"(.*)"', line)
        if m and cur:
            screens[cur][1].append(("button" if kind == "script" else "text", m.group(1)))
    for name in order:   # the car adds each page's sub-pages after its own entries
        parent = screens[name][0]
        if parent in screens:
            screens[parent][1].append(("link", name))
    return screens, order


def console(path, keep=24):
    """An entry's output as the screen shows it (the last lines when longer)."""
    lines = [l.rstrip() for l in open(path, encoding="utf-8")]
    while lines and not lines[-1]:
        lines.pop()
    return lines[-keep:]


def pictures(esd, shots):
    """[(file, title, kind, rows, selected)] - kind 'menu' or 'console'."""
    screens, order = parse(esd)
    top = order[0]
    inst = next(n for n in order if n.endswith("install"))
    rows = lambda n: [("up", "...")] + screens[n][1]
    pick = lambda n, text: next(i for i, r in enumerate(rows(n)) if r[1].startswith(text))
    return [
        ("green_menu_1_car.png", "", "menu",
         [("link", p) for p in CAR_PAGES] + [("link", top)], len(CAR_PAGES)),
        ("green_menu_2_launcher.png", "/" + top, "menu", rows(top), pick(top, inst)),
        ("green_menu_3_check.png", "/" + top, "console", console(os.path.join(shots, "check.txt")), None),
        ("green_menu_4_install.png", "/%s/%s" % (top, inst), "menu", rows(inst), pick(inst, "Install")),
        ("green_menu_5_installed.png", "/%s/%s" % (top, inst), "console",
         console(os.path.join(shots, "install.txt")), None),
        ("green_menu_6_remove.png", "/%s/%s" % (top, inst), "menu", rows(inst), pick(inst, "Remove")),
        ("green_menu_7_removed.png", "/%s/%s" % (top, inst), "console",
         console(os.path.join(shots, "uninstall.txt")), None),
    ]


def manifest(pics):
    out = []
    for f, title, kind, rows, sel in pics:
        out.append("== %s %s" % (f, title))
        for i, r in enumerate(rows):
            out.append(("> " if i == sel else "  ") + ("%s: %s" % r if kind == "menu" else r))
    return "\n".join(out) + "\n"


def draw(pics, out):
    from PIL import Image, ImageDraw, ImageFont
    font, mono = ImageFont.truetype(FONT, 21), ImageFont.truetype(MONO, 15)
    tri = lambda d, x, y, s, dirn: d.polygon(
        {"r": [(x, y - s), (x + 2 * s, y), (x, y + s)], "d": [(x, y), (x + 2 * s, y), (x + s, y + s)],
         "u": [(x, y + s), (x + 2 * s, y + s), (x + s, y)]}[dirn], fill=GREEN)
    for f, title, kind, rows, sel in pics:
        im = Image.new("RGB", (W, H), "black")
        d = ImageDraw.Draw(im)
        d.rounded_rectangle([10, 10, W - 11, H - 11], 8, outline=GREEN, width=2)
        d.line([10, 50, W - 11, 50], fill=GREEN, width=2)
        d.text((22, 30), title, font=font, fill=GREEN, anchor="lm")
        d.text((W - 26, 30), "Back", font=font, fill=GREEN, anchor="rm")
        if kind == "console":
            for i, line in enumerate(rows):
                d.text((24, 64 + i * 22), line, font=mono, fill=GREEN)
        else:
            first = max(0, sel - ROWS + 2) if sel is not None else 0
            for i, (k, text) in enumerate(rows[first:first + ROWS]):
                y = ROW0 + i * ROW
                if first + i == sel:
                    d.rectangle([12, y - ROW // 2, W - 13, y + ROW // 2 - 1], fill=BAND)
                    tri(d, 20, y, 9, "r")
                if k == "button":
                    w = d.textlength(text, font=font)
                    d.rounded_rectangle([50, y - 15, 70 + w, y + 15], 4, fill=DARK, outline=GREEN, width=2)
                    d.text((60, y), text, font=font, fill=GREEN, anchor="lm")
                else:
                    d.text((50, y), text, font=font, fill=WHITE if k == "up" else GREEN, anchor="lm")
                    if k == "link":
                        tri(d, 62 + d.textlength(text, font=font), y, 7, "r")
            if first > 0:
                tri(d, 20, 60, 8, "u")
            if first + ROWS < len(rows):
                tri(d, 20, H - 30, 8, "d")
        im.save(os.path.join(out, f), optimize=True)


def main():
    check = sys.argv[1] == "--check"
    esd, shots, out = sys.argv[2:5] if check else sys.argv[1:4]
    pics = pictures(esd, shots)
    text, mf = manifest(pics), os.path.join(out, "green_menu.txt")
    if check:
        if not os.path.exists(mf) or open(mf, encoding="utf-8").read() != text:
            print("FAIL green-menu pictures in %s are out of date (menu or entry output changed): run make pictures" % out)
            sys.exit(1)
        print("PASS green-menu pictures match the menu and the entries' output")
        return
    os.makedirs(out, exist_ok=True)
    draw(pics, out)
    with open(mf, "w", encoding="utf-8") as fh:
        fh.write(text)
    print("drew %d pictures into %s" % (len(pics), out))


if __name__ == "__main__":
    main()
