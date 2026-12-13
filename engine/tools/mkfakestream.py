#!/usr/bin/env python3
"""Build a fake CPC200 bulk-IN stream (what the dongle would send) from an
Annex-B .h264 file, for testing cp_session / cpcapture -r without a dongle.

usage: mkfakestream.py input.h264 output.bin [width height] [--siri] [--android]
--android: an Android Auto phone (PLUGGED type 5, the dongle's BoxSettings
"MDLinkType":"AndroidAuto") with a song in MediaData - as the CCPA docs
describe it; not yet compared with a real Android Auto capture.
"""
import math
import struct
import sys

MAGIC = 0x55AA55AA
T_PLUGGED, T_VIDEO, T_AUDIO, T_COMMAND, T_SWVER, T_UNPLUGGED = 0x02, 0x06, 0x07, 0x08, 0xCC, 0x04


def msg(t, payload=b""):
    return struct.pack("<IIII", MAGIC, len(payload), t, ~t & 0xFFFFFFFF) + payload


def access_units(data):
    """Split Annex-B into access units: SPS/PPS/SEI join the next slice."""
    starts = []
    i = 0
    while True:
        i = data.find(b"\x00\x00\x01", i)
        if i < 0:
            break
        s = i - 1 if i > 0 and data[i - 1] == 0 else i
        starts.append((s, data[i + 3] & 0x1F))
        i += 3
    starts.append((len(data), None))
    au, pending = [], b""
    for (s, t), (e, _) in zip(starts, starts[1:]):
        pending += data[s:e]
        if t in (1, 5):  # slice ends the access unit (single slice per frame)
            au.append(pending)
            pending = b""
    if pending:
        au.append(pending)
    return au


def main():
    args = [a for a in sys.argv[1:] if a not in ("--siri", "--android")]
    android = "--android" in sys.argv
    siri = "--siri" in sys.argv  # a Siri session (mic on) over the middle third
    src, dst = args[0], args[1]
    w, h = (int(args[2]), int(args[3])) if len(args) > 3 else (800, 480)
    data = open(src, "rb").read()
    out = bytearray()
    out += msg(T_SWVER, b"2025.10.15.1127")
    if android:
        out += msg(0x19, b'{"MDLinkType":"AndroidAuto","MDModel":"Pixel 8","MDOSVersion":"15","btName":"Pixel","cpuTemp":47}')
        out += msg(T_PLUGGED, struct.pack("<II", 5, 1))       # Android Auto, wifi
        out += msg(0x2A, struct.pack("<I", 1) + b'{"MediaSongName":"Test Song","MediaArtistName":"Test Artist",'
                                                  b'"MediaAlbumName":"Test Album","MediaAPPName":"YouTube Music","MediaPlayStatus":1}\x00')
    else:
        out += msg(T_PLUGGED, struct.pack("<II", 3, 1))       # CarPlay, wifi
    out += msg(T_COMMAND, struct.pack("<I", 500))              # video focus request
    out += msg(T_AUDIO, struct.pack("<IfI", 4, 1.0, 1) + bytes([10]))  # media start
    pts = 0
    aus = access_units(data)
    for n, au in enumerate(aus):
        if siri and n == len(aus) // 3:  # the mic format, then Siri listens
            out += msg(T_AUDIO, struct.pack("<IfI", 5, 0.0, 1) + bytes([3]))  # INPUT_CONFIG 16 kHz
            out += msg(T_AUDIO, struct.pack("<IfI", 5, 0.0, 1) + bytes([8]))  # SIRI_START
        if siri and n == 2 * len(aus) // 3:
            out += msg(T_AUDIO, struct.pack("<IfI", 5, 0.0, 1) + bytes([9]))  # SIRI_STOP
        if siri and len(aus) // 3 <= n < 2 * len(aus) // 3:  # Siri talks: 16 kHz mono, 440 Hz at 3000 (-20.8 dBFS rms)
            out += msg(T_AUDIO, struct.pack("<IfI", 5, 1.0, 1) + b"".join(
                struct.pack("<h", int(3000 * math.sin(2 * math.pi * 440 * (n * 528 + i) / 16000))) for i in range(528)))
        out += msg(T_VIDEO, struct.pack("<IIIII", w, h, 1, pts, 0) + au)
        pts += 33
        if n % 3 == 0:  # some 48 kHz stereo PCM interleaved with video
            out += msg(T_AUDIO, struct.pack("<IfI", 4, 1.0, 1) + bytes(1920 * 2))
    out += msg(T_UNPLUGGED)
    open(dst, "wb").write(out)
    print(f"{len(access_units(data))} video frames, {len(out)} bytes -> {dst}")


if __name__ == "__main__":
    main()
