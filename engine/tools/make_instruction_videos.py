#!/usr/bin/env python3
"""
make_instruction_videos.py - the videos shown inside the HMI's MirrorLink
screen during the hook test, with the instructions for the person at the car
written on them (that screen is all they see during those steps).

    make_instruction_videos.py ffmpeg outdir

outdir gets:
  carplayd_demo.h264   carplayd -o 250 -D demo (h51): CarPlay on our own screen
  instr_keys.h264      carplayd -o 250 -D key test (h55, no sound)
Both are looped by carplayd (IDR every second).

The text is drawn with PIL into a transparent PNG and laid over the moving
picture with ffmpeg's overlay filter (the bundled static ffmpeg has no drawtext).
Encoder settings are the ones of U10_carplaylike_high_L30 (make_isolation_tests.sh),
which the unit's decoder played without errors in run 4 (High, level 3.0,
800x480@30, no B-frames).
"""
import os
import subprocess
import sys

from PIL import Image, ImageDraw, ImageFont

FONT = "/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf"

DEMO = [
    "TEST 2 running (60 s, ends itself)",
    "Music: bass LEFT, melody RIGHT",
    "Beep every 20 s: music quieter?",
    "Turn the volume knob a little.",
    "Nothing to press - just listen.",
]
# Run 17 instruction screens (tools/mib/screen.sh shows them with carplayd on
# our own screen; the GEM screen does not come back once left). The test
# waits for OK on the steering wheel.
OK = "Press OK (steering wheel) to start"
SCREENS = {
    "instr_t1_wait": [
        "REAL CarPlay test (8 min)",
        "Plug the dongle into the car USB.",
        "iPhone unlocked, Bluetooth+WiFi on.",
        "CarPlay appears within 1 minute.",
        "Then follow the printed sheet.",
        "It ends by itself after 8 minutes.",
        OK,
    ],
    "instr_done": [
        "TEST DONE - thank you!",
        "Unplug the dongle. Wait 1 minute,",
        "then restart (power knob 10 s).",
        "Then GEM: Hook: uninstall, restart.",
        "This screen closes by itself.",
    ],
}
KEYS = [
    "KEY TEST (45 s): steering wheel only",
    "Press every key ONCE, slowly, and write",
    "down the order: LEFT side, then RIGHT.",
    "Skip VOICE and PHONE. Do not hold keys.",
    "Do not press keys beside the screen.",
    "Afterwards: wait 2 min, then restart.",
]


def text_panel(lines, path):
    img = Image.new("RGBA", (800, 480), (0, 0, 0, 0))
    d = ImageDraw.Draw(img)
    d.rectangle([30, 40, 770, 40 + 40 + 52 * len(lines)], fill=(0, 0, 0, 200))
    for i, line in enumerate(lines):
        font = ImageFont.truetype(FONT, 32 if i == 0 else 28)
        yellow = i == 0 or line == OK
        d.text((55, 60 + 52 * i), line, font=font, fill=(255, 230, 0, 255) if yellow else (255, 255, 255, 255))
        if d.textlength(line, font=font) > 700:
            raise SystemExit("line too wide for the screen: %r" % line)
    img.save(path)


def encode(ffmpeg, src, panel, frames, out, gop):
    subprocess.check_call([ffmpeg, "-hide_banner", "-loglevel", "error", "-y", "-f", "lavfi", "-i", src,
        "-i", panel, "-filter_complex", "[0:v][1:v]overlay=0:0", "-frames:v", str(frames),
        "-c:v", "libx264", "-profile:v", "high", "-level:v", "3.0", "-pix_fmt", "yuv420p",
        "-bf", "0", "-g", str(gop), "-keyint_min", str(gop), "-sc_threshold", "0",
        "-b:v", "1500k", "-maxrate", "2M", "-bufsize", "2M", "-an", "-f", "h264", out])


def main():
    ffmpeg, out = sys.argv[1:3]
    os.makedirs(out, exist_ok=True)
    work = os.path.join(out, ".text")
    os.makedirs(work, exist_ok=True)
    text_panel(DEMO, os.path.join(work, "demo.png"))
    encode(ffmpeg, "testsrc=size=800x480:rate=30:decimals=2", os.path.join(work, "demo.png"), 240,
           os.path.join(out, "carplayd_demo.h264"), 30)
    for name, lines in SCREENS.items(): # still screens: 2 s loops, an IDR every second
        text_panel(lines, os.path.join(work, name + ".png"))
        encode(ffmpeg, "color=c=0x102040:size=800x480:rate=30", os.path.join(work, name + ".png"), 60,
               os.path.join(out, name + ".h264"), 30)
    text_panel(KEYS, os.path.join(work, "keys.png"))
    encode(ffmpeg, "testsrc2=size=800x480:rate=30", os.path.join(work, "keys.png"), 300,
           os.path.join(out, "instr_keys.h264"), 30)
    print("instruction videos written to", out)


if __name__ == "__main__":
    main()
