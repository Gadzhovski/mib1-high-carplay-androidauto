#!/usr/bin/env python3
"""
Make M.I.B.'s GEM menu (esd/Launcher-MHIG-sda0.esd) readable by GEM 3.0.

GEM 3.0 (the version on early MHIG firmware such as S1054, which M.I.B. does
not upgrade) has no bitvalue/bitselect/bitcheck elements, and its parser stops
reading a file at the first error - every screen after M.I.B.'s "vim" screen
disappears, including advanced_settings -> run_individual_script.

This drops the unsupported elements (VIM/coding read-outs only) and adds a
"mibcarplay" screen right under the M.I.B. main screen that runs
mod/command.sh via M.I.B.'s own esd/scripts/individual.sh, the app.img
backup (mibcarplay/appimg.sh) and the HMI hook scripts (mibcarplay/hook).

    gem3_esd.py <in.esd> <out.esd>
"""
import re
import sys

UNSUPPORTED = {"bitvalue", "bitselect", "bitcheck"}

MIBCARPLAY_SCREEN = """\
###########################################################################################
#
# Main -> M.I.B. -> mibcarplay (added by mibcarplay/tools/mib/gem3_esd.py)
#
###########################################################################################
screen mibcarplay =>M.I.B.<=

keyValue
    value   String sys 0x00000000 0
    label   "mibcarplay on-car tests - 10-25 min (max), read-only"
    poll    0

script
    value   sys 1 0x0100 "/net/mmx/fs/sda0/esd/scripts/individual.sh"
    label   "Run mibcarplay tests (mod/command.sh)"

script
    value   sys 1 0x0100 "/net/mmx/fs/sda0/mibcarplay/appimg.sh"
    label   "Backup app.img to SD - 5-10 min, read-only, verified"

script
    value   sys 1 0x0100 "/net/mmx/fs/sda0/mibcarplay/hook/status.sh"
    label   "Hook: status (read-only) - what is installed now"

script
    value   sys 1 0x0100 "/net/mmx/fs/sda0/mibcarplay/hook/install.sh"
    label   "Hook: install (active for the next start only) - then restart"

script
    value   sys 1 0x0100 "/net/mmx/fs/sda0/mibcarplay/hook/test.sh"
    label   "Hook: test - after restart, ~11 min, follow the >>> lines"

script
    value   sys 1 0x0100 "/net/mmx/fs/sda0/mibcarplay/hook/disable.sh"
    label   "Hook: disable (stock HMI after restart)"

script
    value   sys 1 0x0100 "/net/mmx/fs/sda0/mibcarplay/hook/enable.sh"
    label   "Hook: enable for one more start - then restart"

script
    value   sys 1 0x0100 "/net/mmx/fs/sda0/mibcarplay/hook/ride_install.sh"
    label   "Ride: install - CarPlay at every start while this card is in"

script
    value   sys 1 0x0100 "/net/mmx/fs/sda0/mibcarplay/hook/ride_off.sh"
    label   "Ride: off (hook stays for tests) - then restart"

script
    value   sys 1 0x0100 "/net/mmx/fs/sda0/mibcarplay/hook/uninstall.sh"
    label   "Hook: uninstall (restores original lsd.sh) - then restart"

keyValue
    value   String sys 0x00000000 0
    label   "Do not press Back or remove the SD card while it runs"
    poll    0

"""


def convert(text):
    out, skipping, dropped, added = [], False, 0, False
    for line in text.splitlines():
        m = re.match(r"([A-Za-z]+)", line)
        if m:  # a top-level element or screen starts in column 0
            skipping = m.group(1).lower() in UNSUPPORTED
            dropped += skipping
        elif line.startswith("#"):
            skipping = False
        if skipping:
            continue
        out.append(line)
        if not added and re.match(r"screen\s+patch_unit_aio\b", line):
            # insert our screen before the first M.I.B. sub-screen
            del out[-1]
            while out and out[-1].startswith("#"):
                out.pop()
            out.extend(MIBCARPLAY_SCREEN.splitlines())
            out.extend(["#" * 91, "#", "# Main -> M.I.B. -> Patch unit", "#", "#" * 91, line])
            added = True
    if not added:
        raise SystemExit("could not find screen patch_unit_aio")
    return "\r\n".join(out) + "\r\n", dropped


def main():
    if len(sys.argv) != 3:
        raise SystemExit(__doc__)
    with open(sys.argv[1], newline="") as f:
        text = f.read()
    res, dropped = convert(text)
    with open(sys.argv[2], "w", newline="") as f:
        f.write(res)
    print("dropped %d unsupported elements, added screen mibcarplay" % dropped)


if __name__ == "__main__":
    main()
