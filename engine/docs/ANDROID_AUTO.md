# Android Auto (2026-11-05: built, not yet run with a phone)

The CCPA dongle does Android Auto itself (its BoxSettings: `"supportLinkType":
"HiCar,CarPlay,AndroidAuto"`) and sends it to us with the same USB messages as
CarPlay: H.264 video, PCM audio, MediaData; touch, keys and the car mic go back
the same way. PLUGGED says which phone: 3 = CarPlay, 5 = Android Auto.

## What is built

- **Phones setting** (launcher Phone_Settings -> ride.conf `PHONES=both|carplay|android`
  -> supervisor -> `carplayd -y`; laptop: `cpcapture -y`). What the dongle is told
  (CCPA docs, ProceessCmdOpen; node-CarPlay writes the same file):
  | -y | `/etc/android_work_mode` (before and after Open) + BoxSettings `androidWorkMode` | Open `phoneMode` |
  |---|---|---|
  | both (default) | 1 = Android Auto | 2 = CarPlay |
  | carplay | 0 = Android side idle | 2 |
  | android | 1 | 0 = iPhone side idle |
  The Android side resets to 0 when a phone disconnects (docs), so it is sent
  at every session start.
- A phone of a type not allowed that connects anyway is ignored by carplay_ctl
  (no screen, keys, cluster); other link types (HiCar, mirroring) always.
- Logs/HMI: "phone connected: Android Auto (type 5)", DEVICE "Android phone
  (Android Auto)", the cluster's source name "Android Auto" (CL_SONG 4th field;
  older hooks read 3 fields and keep "CarPlay").
- Tests: test_proto (bytes for the 3 settings), test_ctl (phones), carplayd_test
  (a simulated Android Auto session: mkfakestream.py --android; the dongle's
  settings per -y through the stand-in libusbdi's log; ignored phones).

## Not known until a real Android Auto session (laptop first)

1. The video stream (profile, POC type, keyframe behaviour, resolution the
   phone picks from androidAutoSizeW/H) - h264wp and the decoder settings were
   tuned on CarPlay's stream.
2. Audio: which decode/audio types and START/STOP commands the dongle uses for
   Android Auto media, navigation, Google Assistant and calls.
3. The voice button: whether SiriButtonDown/Up starts Google Assistant.
4. Keys and knob (back, rotary) and night mode.
5. MediaData now-playing and NaviJSON (Google Maps route data) for the cluster.
6. Both phones paired with the dongle: which one connects.

## Laptop test (dongle on the laptop, an Android phone with wireless Android Auto)

1. Pair: phone Bluetooth -> AutoKit-xxxx, accept Android Auto.
2. `../../private/dongle_tests/run_cap.sh cap_aa1 300 -y both -a "60:tap:400:240,90:knobr,95:knobl"`:
   home screen, a Google Maps route, music (song title), "Hey Google" / the
   voice button (`-S 120`), a call.
3. Check messages.log: PLUGGED type 5, BoxSettings MDLinkType AndroidAuto,
   audio types, MediaData; video.h264 with ffprobe (profile, POC type).
4. Replay through carplayd: add the capture to DONGLE_CAPS_CTL (make replay-real).
5. Modes, with both phones: `-y carplay` (the Android phone must not connect),
   `-y android` (the iPhone must not connect), `-y both`.

The iPhone half of step 5 (does `-y both` still give CarPlay, does `-y android`
keep the iPhone away) can be run now, with the iPhone only.

## Laptop check with the iPhone (2026-11-05, cpcapture -y, dongle fw 2026.07.31.1733)

| -y | result |
|---|---|
| both | iPhone CarPlay in 4.5 s, 943 video frames / 60 s |
| android | no PLUGGED in 60 s (the iPhone stays away); 143 frames in the first 0.6 s were the previous session's data still in the USB pipe (cpcapture -n, no reset) |
| both (again) | iPhone CarPlay in 3.3 s, steady video |
| carplay | iPhone CarPlay in 3.6 s |

The dongle's SoftwareVersion suffix shows the Android side: `...OHY` before we ever
set it, `...OAY` with android_work_mode 1, `...OOY` with 0 (`O` = iPhone side?).
Captures: ../../private/dongle_tests/cap_y_*.
