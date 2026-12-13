# Project status (2026-11-05)

CarPlay on a VW Golf 7 MIB1 High with a Carlinkit CPC200-CCPA dongle. This
page: the stages, what works, what does not, what is next. Details and the
evidence for everything: `docs/HMI_HOOK.md`. Rules for working on it:
`CLAUDE.md`.

## How it works (target design)

```
iPhone --WiFi--> CPC200-CCPA dongle --USB--> carplayd (QNX, on the MIB's MMX)
                                              |- video: NVIDIA OMX H.264 decoder -> our GL window
                                              |         in our own display context 250
                                              |- music: our io-media graph -> mixer:MIX_MP1_O (car stereo)
                                              |         (stereo only; a dead graph is set up again)
                                              |- nav prompts: nvaudio ANN1 (label 117)
                                              |- calls/Siri: nvaudio ANN2 (label 112) + car mic SSE_REC (113)
                                              '- touch/keys/audio permission: mibcp.jar hook inside the HMI
```

The car's own audio manager (RCC "labels") is asked for each audio channel,
so the volume knob, ducking and the radio's return work as for the car's own
sources. Music shows as source "AUX" in the car (that is label 20).

## Stages

| # | Stage | State |
|---|---|---|
| 0 | Reverse engineering: firmware, HMI, display manager, audio, dongle protocol (AutoKit, CCPA docs, node-CarPlay, dongle firmware) | done |
| 1 | Car access + safe hook (M.I.B./GEM, one-shot HMI bundle, install/uninstall) | done, proven runs 5-12 |
| 2 | Video on our own screen (OMX decode, GL window, context switching) | done in the car with a demo stream |
| 3 | Touch + steering-wheel keys | done; smooth at priority 10 (run 12) - recheck in run 13 |
| 4 | Audio: nav/voice (ANN1/ANN2), volume knob, radio returns | done in the car |
| 5 | Audio: stereo music through the car's media engine | **done** (runs 16-18; run 18: 215 s of CarPlay music, stereo, no gaps) |
| 6 | Calls and Siri: car mic -> dongle, call audio | mic and call channels proven (runs 7, 12); end to end needs the dongle |
| 7 | Dongle on the laptop (`docs/DONGLE_LAPTOP_TEST.md`) | **done 2026-11-03**: picture, 48 kHz stereo music, Siri via our mic packets, touch, knob, media keys; real sessions replayed through carplayd (`make replay-real`). Night/day: open |
| 8 | First real CarPlay in the car (carplayd with the dongle) | **done, run 18**: Waze, Spotify, YouTube, touch, nav voice. Blocky picture after swipes + slow first picture -> fixed for **run 19**. Calls in the car: not tested yet |
| 9 | Permanent install: CarPlay starts by itself when the phone connects | not started |
| 10 | Smoothness: display thread (video), MENU 1 s, night mode | run 15: display thread 12 ms decoder->screen, MENU 1 s, night signal from the lights - done (CarPlay's own day/night switch still open) |

## What works (proven in the car)

- Hook in the HMI (`mibcp.jar`), one-shot, uninstall restores the original.
- Own display context 250 / displayable 99; switching to and from the car
  screen (MENU -> car screen after 1 s; hold steering ">" -> CarPlay, always;
  hold "<" -> car screen).
- H.264 decode on the NVIDIA OMX decoder, ~20-29 fps on screen.
- Touch from the HMI's KeyPanel (KP_GESTURE), mapped to 0..10000.
- Steering keys (KP_KEY 4 code): > 36, < 37, up 38, OK 40, next 46, prev 47,
  voice 50, phone 53. Keys beside the screen: MENU 78, knob 16.
- nvaudio ANN1 + label 117 (nav), ANN2 + label 112 (voice/calls), audible,
  volume knob works, radio comes back; reopening 10x stable.
- Our io-media graph (trackplayer -> mixer:MIX_MP1_O, the car's own
  "defaultoutput" for USB music) plays a WAV file in stereo. Firmware
  (Ghidra): stereo is never downmixed (only 3+ channels), 48 kHz is not
  resampled (the DSP channels run at 48 kHz).
- Calls: car mic level about -22 dBFS while speaking (run 14), clear.
- Car mic: nvaudio SSE_REC channel 0 with label 113, together with 112.
- Priority: carplayd at 10 keeps the HMI's touch smooth.

## Built and tested, not yet proven in the car

- Streaming music to io-media through `pcmfs` (seekable, complete reads; QNX/QEMU
  test and the rehearsal with a stand-in that reads like io-media's player pass).
- Display thread (decoder never waits for drawing), MENU wait 1 s (-w), night
  mode (hook DSIGeneralVehicleStates attr 16 -> dongle commands 16/17).
- carplayd's full music path (label 20, prebuffer, clock-drift correction,
  failover to ANN2/112 if io-media refuses), PC test bit-exact.
- Mic to the dongle (16 kHz, 20 ms packets, format from INPUT_CONFIG),
  phone key = answer/hang up, voice key held = Siri.
- Dongle protocol and USB (checked against AutoKit 2023/2025, CCPA docs,
  node-CarPlay, Carlink and the dongle's own firmware: USB interface class
  FF, VID 1314 PID 1521; BtAudio forced off -> audio over USB; 48 kHz forced).

- Picture delay (2026-11-10, docs/NVDEC_RESEARCH.md): the decoder holds a
  picture until the next one; carplayd releases it (-r, ride.conf
  VIDEO_RELEASE=auto = the result of the launcher's "Picture delay test").
  Delay in every drive's stats and in Status. PC + QEMU only so far.

## What does not work / open

- Run 19 must show: no blocky picture after page swipes (USB reads without
  a timeout), CarPlay's picture faster (pic_order_cnt_type 0 -> 2 rewrite).
- A phone call through CarPlay in the car (needs a second phone).
- CarPlay's own day/night switch (DayNightMode) did not switch on the laptop.
- carplayd uses about one CPU core while showing video (GL path); fine at
  priority 10, could be optimised.
- The HMI never leaves our screen by itself on MENU; we switch back after 3 s
  (could be shortened once proven safe; an immediate switch hung in runs 8/9).
- Permanent start (no GEM, CarPlay when the phone connects) not designed yet.

## Car runs (results in ../../private/car_results/results_N)

| Run | Result |
|---|---|
| 1-4 | probes: unit info, USB, OMX decoder, display, audio devices |
| 5-7 | hook works; MirrorLink app unusable -> own screen; touch, audio labels |
| 8 | CarPlay demo on own screen; MENU hang, crash in nav prompt (fixed) |
| 9 | ANN1/ANN2 solid, MPL2 absent, key codes, MENU black screen (fixed) |
| 10 | wasted: demos skipped (GEM screenshot size), no FIFO in /tmp, mic stack crash |
| 11 | interrupted at the stereo test |
| 12 | demo/touch/MENU fine; stereo file plays; FIFO stream fails (io-media seeks) -> pcmfs |
| 13 | screens, demo, touch, call fine (mic level good); music fell back to mono: io-media could not see our stream name (root /net/mmx.mibhigh.net from "on -f mmx") -> fixed, rehearsed with a stand-in io-media |
| 14 | call/touch/screens fine; music silent: io-media's player took a short read as the end of the file -> pcmfs complete reads (rehearsal reproduces it) |
| 15 | night signal, display thread, MENU 1 s fine; stream played but STOP hung, so test 2 had no music (fixed) |
| 16 | stereo stream + music demo fine (clean stop); real CarPlay: dongle seen, but endpoint 0 = control in the MIB's libusbdi -> bulk IN never found (fixed) |
| 17 | the same endpoint failure: the MIB's usbd_endpoint_descriptor takes the ADDRESS (Ghidra) -> fixed, mock now a copy of the car's code |
| 18 | **real CarPlay works** (Waze, Spotify, YouTube, music stereo 215 s); blocky picture after swipes (USB data lost at 1 s read timeouts), decoder held ~12 frames (POC type 0) -> both fixed |
| 19 | MENU tile, keys, touch, picture fine; zero-copy proven on the real driver (vidplay); carplayd crashed after 214 s |
| 20 | CarPlay fine until it crashed after 215 s: libnvomx's copy path leaks the picture mappings (~9 MB/s, Ghidra + core); zero-copy (no leak) was refused because the window was closed at set-up -> fixed; Siri never answered (recordings in run 22) |
| 22 | no crash in 8 min, zero-copy used (memory flat), but picture upside down; Siri answered but muted (the car's own voice control closed 112); music silent after MEDIA (car's Bluetooth player kept the mixer) -> all fixed |
| 23 | 10 min stable: picture right way up, Siri heard (re-request), music after Bluetooth, song on the cluster (ActiveSource 16); carplayd 95 % of one core |
| rides 1-2 | ride mode (2026-11-04): CarPlay at every start, songs on the cluster, Siri too quiet (+6 dB now), no route data from iOS 27 |

## Next steps

1. Next drive (card of 2026-11-05, evening): the new launcher in the green menu
   (MIB1_HIGH_CarPlay_AndroidAuto, the repository root), steering
   keys on, rear camera safety, hold mode, per-thread CPU line, Phones setting
   (both; iPhone checked on the laptop for all three settings).
   Run Install once from the launcher (new hook jar: the cluster names the
   phone kind).
2. Android Auto: a laptop session with an Android phone (Android 11+, 5 GHz
   Wi-Fi; the Realme C11 cannot) - docs/ANDROID_AUTO.md.
3. CPU: from the drive's "stats: cpu:" lines, make the busiest part cheaper.
4. Music source: pause the phone when the car takes the music; track keys only
   for the phone's music (after the owner's radio-on-pause check).
5. Release: a one-time green-menu link setup for units without one.
6. Cluster turn arrows: iOS 27 + dongle fw 2026.07.31 send no NaviJSON.
- 2026-11-15 drives 16-29: fixed short-wake failed starts, USB error while paused, hidden HMI getting touch/knob/RADIO (language, AM), decoder overload (VIDEO_FPS=20). docs/HMI_HOOK.md "Drives 16-29". Not yet verified in the car.
- 2026-12-09 drives 30-59: reconnect after the phone leaves (session re-init, 1002 rescans, tile scan), periodic keyframe (VIDEO_REFRESH_S=10). Not yet verified in the car.
- 2026-12-09 fwcheck.py: K1540 works after small changes (tile numbers now read by name - done; Install must learn its lsd.sh). docs/FIRMWARE_CHECK.md
- 2026-12-10 Install by fingerprint (mibpatch, known_firmwares.txt: S1054 driven, K1540 checked), no VW files on the card, publish_check.py, release-zip + START_HERE.txt, README for users. docs/FIRMWARE_CHECK.md
