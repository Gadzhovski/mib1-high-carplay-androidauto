#!/usr/bin/env python3
"""
menu.py - builds the MIB1 HIGH CarPlay / Android Auto launcher for the unit's green
engineering menu (GEM 3.0, as on MIB1 High S1054):

    menu.py <card_dir>

writes into <card_dir>:
    MIB1_HIGH_CarPlay_AndroidAuto/launcher.esd        the menu (GEM screen definitions)
    MIB1_HIGH_CarPlay_AndroidAuto/launcher/act.sh     every entry runs here (copied)
    MIB1_HIGH_CarPlay_AndroidAuto/launcher/actions/   one tiny starter per entry
    MIB1_HIGH_CarPlay_AndroidAuto/VERSION
    esd/Launcher-MHIG-sda0.esd            the same menu, at the path the
                                          unit's green-menu link reads

Only elements GEM 3.0 understands are used (screen, keyValue as text lines,
script). GEM 3.0 stops reading a file at its first error, so the generator
checks every line it writes (see validate()); tests/gem_parse runs the unit's
own GEM parser on the result.
"""
import os
import shutil
import stat
import sys

VERSION = "0.3.0"
CARD_HOME = "MIB1_HIGH_CarPlay_AndroidAuto"
SD = "/net/mmx/fs/sda0"           # the card as the green menu sees it
LINK_ESD = "esd/Launcher-MHIG-sda0.esd"
ROOT = "MIB1_HIGH_CarPlay_AndroidAuto"        # the entry on the green menu's first page
MAX_LABEL = 60                    # wider labels are cut off on the 800 px screen

HERE = os.path.dirname(os.path.abspath(__file__))


class Text:
    def __init__(self, label):
        self.label = label


class Entry:
    def __init__(self, action, label):
        self.action = action
        self.label = label


class Screen:
    def __init__(self, name, items, children=()):
        self.name = name
        self.items = items
        self.children = list(children)


SEP = Text("_" * MAX_LABEL)

# The menu. Sub-pages show up in their parent's list.
MENU = Screen(ROOT, [
    Text("MIB1 HIGH CarPlay / Android Auto - v%s" % VERSION),
    Text("Wireless CarPlay and Android Auto for VW MIB1 High"),
    Text("Needs a Carlinkit CPC200-CCPA dongle in the car's USB port"),
    SEP,
    Entry("status", "Status - what is installed, settings, last drive"),
    Entry("check", "Compatibility check - read-only, ~10 s"),
    SEP,
    Text("Do not press Back or pull the card while an entry runs"),
], [
    Screen("Phone_Install", [
        Text("Starts with the car while this card is in."),
        Text("Card out = the car is completely stock."),
        SEP,
        Entry("install", "Install - then restart the unit"),
        Entry("off", "Pause - hook stays, the car starts stock"),
        Entry("uninstall", "Remove - the unit exactly as before"),
        SEP,
        Text("Restart = hold the power knob for about 10 seconds"),
    ]),
    Screen("Phone_Settings", [
        Text("Saved on the card, used from the next start on"),
        SEP,
        Entry("phones_both", "Phones: CarPlay + Android Auto"),
        Entry("phones_carplay", "Phones: CarPlay only"),
        Entry("phones_android", "Phones: Android Auto only"),
        SEP,
        Entry("start_last", "Start on: the screen used last"),
        Entry("start_phone", "Start on: the phone screen"),
        Entry("start_car", "Start on: the car's screen"),
        SEP,
        Entry("tile_on", "MENU tile: phone picture + name"),
        Entry("tile_off", "MENU tile: the car's own (MirrorLink)"),
        Entry("tile_long", "MENU tile name: CarPlay / Android Auto"),
        Entry("tile_short", "MENU tile name: short (CarPlay)"),
        Entry("tile_twolines", "MENU tile name: two lines (try)"),
        SEP,
        Entry("keys_on", "Steering-wheel buttons: phone"),
        Entry("keys_off", "Steering-wheel buttons: the car's own"),
        SEP,
        Entry("volume_normal", "Voice assistant and call volume: normal"),
        Entry("volume_louder", "Voice assistant and call volume: louder"),
        SEP,
        Entry("video_auto", "Picture delay: as the delay test found"),
        Entry("video_off", "Picture delay: always as before"),
        SEP,
        Entry("fps_20", "Pictures per second: 20 (recommended)"),
        Entry("fps_25", "Pictures per second: 25"),
        Entry("fps_30", "Pictures per second: 30 (as before, can freeze)"),
    ]),
    Screen("Phone_Diagnostics", [
        Text("For a problem report: collects logs onto the card"),
        SEP,
        Entry("diagnostics", "Collect diagnostics - read-only"),
        Entry("vtest", "Picture delay test - ~3 min, read-only"),
        Entry("status", "Status - what is installed, settings, last drive"),
    ]),
    Screen("Phone_Advanced", [
        Text("For testing and development"),
        SEP,
        Entry("once", "Hook for one start only (test mode)"),
        Entry("enable", "Hook: one more start"),
        Entry("disable", "Hook: switch off (stock after restart)"),
        Entry("car_test", "Car test plan - after restart, ~11 min"),
        Entry("unit_tests", "Unit tests - read-only, 10-25 min"),
        Entry("backup", "Back up unit software to card - 5-10 min"),
    ]),
])

GEM_ELEMENTS = {"screen", "keyValue", "script"}


def esd_text(menu):
    out = ["# MIB1 HIGH CarPlay / Android Auto launcher v%s - generated by launcher/menu.py, do not edit" % VERSION, ""]

    def screen(s, parent):
        out.append("screen %s %s" % (s.name, parent))
        out.append("")
        for it in s.items:
            if isinstance(it, Text):
                out.extend(["keyValue",
                        "    value   String sys 0x00000000 0",
                        '    label   "%s"' % it.label,
                        "    poll    0", ""])
            else:
                out.extend(["script",
                        '    value   sys 1 0x0100 "%s/%s/launcher/actions/%s.sh"' % (SD, CARD_HOME, it.action),
                        '    label   "%s"' % it.label, ""])
        for c in s.children:
            screen(c, s.name)

    screen(menu, "main")
    return "\n".join(out) + "\n"


def all_screens(s):
    yield s
    for c in s.children:
        yield from all_screens(c)


def actions(menu):
    seen = []
    for s in all_screens(menu):
        for it in s.items:
            if isinstance(it, Entry) and it.action not in seen:
                seen.append(it.action)
    return seen


def validate(menu, text):
    """Problems GEM 3.0 would choke on (empty list = fine)."""
    errs = []
    names = [s.name for s in all_screens(menu)]
    if len(names) != len(set(names)):
        errs.append("duplicate screen names")
    for n in names:
        if not n or any(ch.isspace() for ch in n) or '"' in n:
            errs.append("bad screen name %r" % n)
    for s in all_screens(menu):
        for it in s.items:
            if len(it.label) > MAX_LABEL:
                errs.append("label longer than %d: %r" % (MAX_LABEL, it.label))
            if '"' in it.label or "\\" in it.label:
                errs.append("quote/backslash in label %r" % it.label)
            if not all(32 <= ord(ch) < 127 for ch in it.label):
                errs.append("non-ASCII in label %r" % it.label)
    for line in text.splitlines():
        w = line.split()
        if w and not line.startswith((" ", "#")) and w[0] not in GEM_ELEMENTS:
            errs.append("element GEM 3.0 does not know: %r" % line)
    return errs


def starter(action):
    return ("#!/bin/ksh\n"
            "# menu entry \"%s\" of the MIB1 HIGH CarPlay / Android Auto launcher (generated by menu.py)\n"
            "exec ${MCP_SHELL:-/bin/ksh} ${MCP_LAUNCHER:-%s/%s/launcher}/act.sh %s\n"
            % (action, SD, CARD_HOME, action))


def build(card):
    text = esd_text(MENU)
    errs = validate(MENU, text)
    if errs:
        sys.exit("menu.py: " + "; ".join(errs))
    home = os.path.join(card, CARD_HOME)
    adir = os.path.join(home, "launcher", "actions")
    if os.path.isdir(adir):
        shutil.rmtree(adir)
    os.makedirs(adir)
    os.makedirs(os.path.join(card, "esd"), exist_ok=True)
    for path in (os.path.join(home, "launcher.esd"), os.path.join(card, LINK_ESD)):
        with open(path, "w", newline="\n") as f:
            f.write(text)
    shutil.copyfile(os.path.join(HERE, "act.sh"), os.path.join(home, "launcher", "act.sh"))
    for a in actions(MENU):
        p = os.path.join(adir, a + ".sh")
        with open(p, "w", newline="\n") as f:
            f.write(starter(a))
        os.chmod(p, os.stat(p).st_mode | stat.S_IXUSR | stat.S_IXGRP | stat.S_IXOTH)
    with open(os.path.join(home, "VERSION"), "w", newline="\n") as f:
        f.write(VERSION + "\n")
    print("launcher v%s: %d screens, %d entries -> %s" % (VERSION, len(list(all_screens(MENU))), len(actions(MENU)), card))


if __name__ == "__main__":
    if len(sys.argv) != 2:
        sys.exit("usage: menu.py <card_dir>")
    build(sys.argv[1])
