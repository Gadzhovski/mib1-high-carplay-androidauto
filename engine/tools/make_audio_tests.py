#!/usr/bin/env python3
"""
Beep WAVs for the on-car audio test (nvaudio_play): beeps_N.wav has N short
1 kHz beeps at -20 dBFS, so the listener can tell which audio channel played
by counting. 48 kHz, mono, 16-bit: nvaudio_play on the car reported the
ANN1/ANN2 channels as 48 kHz mono (run 3 played stereo files at half speed).

    make_audio_tests.py outdir
"""
import math
import os
import struct
import sys
import wave

RATE = 48000
AMP = 0.1 * 32767  # -20 dBFS


def beeps(n):
    frames = []
    def tone(sec):
        for i in range(int(sec * RATE)):
            v = int(AMP * math.sin(2 * math.pi * 1000 * i / RATE))
            frames.append(struct.pack("<h", v))
    def silence(sec):
        frames.extend([b"\0\0"] * int(sec * RATE))
    silence(0.5)
    for _ in range(n):
        tone(0.25)
        silence(0.35)
    silence(1.0)
    return b"".join(frames)


def melody(sec):
    """A plain tune (48 kHz mono, -20 dBFS) for the long-playback test: music on an announcement channel."""
    notes = [523, 587, 659, 698, 784, 698, 659, 587]  # C D E F G F E D
    out = bytearray()
    n = int(sec * RATE)
    for i in range(n):
        f = notes[(i // (RATE // 2)) % len(notes)]
        env = min(1.0, (i % (RATE // 2)) / 400.0)
        out += struct.pack("<h", int(3270 * env * math.sin(2 * math.pi * f * i / RATE)))
    return bytes(out)


def stereo_lr():
    """48 kHz stereo, for the music path (io-media, MPL1): 3 beeps on the LEFT
    only, 3 on the RIGHT only, then a 4 s chord on both; 1 s of silence at the
    end. Both sides the same 1 kHz tone at -12 dBFS (run 15: 440 Hz left and
    880 Hz right at -25 dBFS made the left seem quieter - the ear, not the
    car), so only the side differs."""
    out = bytearray()
    amp = int(32767 * 10 ** (-12 / 20.0))
    def add(sec, fl, fr, beep):
        for i in range(int(sec * RATE)):
            env = 1.0 if not beep else (1.0 if (i % RATE) < RATE * 0.3 else 0.0)
            l = int(amp * env * math.sin(2 * math.pi * fl * i / RATE)) if fl else 0
            r = int(amp * env * math.sin(2 * math.pi * fr * i / RATE)) if fr else 0
            out.extend(struct.pack("<hh", l, r))
    add(0.5, 0, 0, False)
    add(3, 1000, 0, True)
    add(0.5, 0, 0, False)
    add(3, 0, 1000, True)
    add(0.5, 0, 0, False)
    for i in range(4 * RATE):  # C major chord, the same on both sides
        def s(f):
            return math.sin(2 * math.pi * f * i / RATE)
        fade = min(1.0, i / 2400.0, (4 * RATE - i) / 2400.0)
        v = int(amp * fade * (s(262) + s(330) + s(392)) / 3)
        out.extend(struct.pack("<hh", v, v))
    add(1, 0, 0, False)
    return bytes(out)


def music_demo(sec=24):
    """48 kHz stereo 'CarPlay music' for the demo (carplayd -X): bass on the
    LEFT, a melody on the RIGHT, soft chords in the middle - stereo and sound
    quality can be judged by ear. -20 dBFS peaks, smooth note envelopes."""
    prog = [(130.81, 164.81, 196.00), (110.00, 130.81, 164.81),   # C, Am
            (87.31, 110.00, 130.81), (98.00, 123.47, 146.83)]     # F, G
    mel = [523.25, 587.33, 659.25, 783.99, 659.25, 587.33, 523.25, 493.88]
    out = bytearray()
    beat = RATE // 2
    for i in range(int(sec * RATE)):
        chord = prog[(i // (RATE * 2)) % 4]
        nb = i % beat
        env = min(1.0, nb / 480.0) * math.exp(-3.0 * nb / beat)
        bass = 0.5 * env * math.sin(2 * math.pi * chord[0] / 2 * i / RATE)
        m = mel[(i // beat) % len(mel)]
        menv = min(1.0, nb / 240.0) * math.exp(-4.0 * nb / beat)
        melody = 0.45 * menv * (math.sin(2 * math.pi * m * i / RATE) + 0.3 * math.sin(4 * math.pi * m * i / RATE))
        pad = 0.12 * sum(math.sin(2 * math.pi * f * i / RATE) for f in chord)
        l = AMP * 1.6 * (bass + pad)
        r = AMP * 1.6 * (melody + pad)
        out.extend(struct.pack("<hh", int(max(-32767, min(32767, l))), int(max(-32767, min(32767, r)))))
    return bytes(out)


def main():
    out = sys.argv[1] if len(sys.argv) > 1 else "."
    os.makedirs(out, exist_ok=True)
    for n in range(1, 11):
        path = os.path.join(out, "beeps_%d.wav" % n)
        with wave.open(path, "wb") as w:
            w.setnchannels(1)
            w.setsampwidth(2)
            w.setframerate(RATE)
            w.writeframes(beeps(n))
        print(path)
    path = os.path.join(out, "melody_30.wav")
    with wave.open(path, "wb") as w:
        w.setnchannels(1)
        w.setsampwidth(2)
        w.setframerate(RATE)
        w.writeframes(melody(30))
    print(path)
    path = os.path.join(out, "music_demo.wav")
    with wave.open(path, "wb") as w:
        w.setnchannels(2)
        w.setsampwidth(2)
        w.setframerate(RATE)
        w.writeframes(music_demo())
    print(path)
    path = os.path.join(out, "stereo_lr.wav")
    with wave.open(path, "wb") as w:
        w.setnchannels(2)
        w.setsampwidth(2)
        w.setframerate(RATE)
        w.writeframes(stereo_lr())
    print(path)


if __name__ == "__main__":
    main()
