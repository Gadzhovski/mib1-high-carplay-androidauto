# The CarPlay engine

This folder is the part of [MIB1 HIGH CarPlay / Android Auto](../README.md)
that runs in the car. On the SD card it is the `mibcarplay/` folder. Users
never need to look in here: see the [main README](../README.md). For how to
build and test, see [CONTRIBUTING.md](../CONTRIBUTING.md).

## What runs in the car

```
 phone ──Wi-Fi/BT──▶ Carlinkit CPC200-CCPA ──USB──▶ carplayd (QNX 6.5, NVIDIA Tegra 2)
                                                    │ picture: H.264 ─▶ h264wp fix-up ─▶ OMX.Nvidia.h264.decode ─▶ GLES layer
                                                    │ sound:   PCM ─▶ the car's channels (nvaudio, io-media)
                                                    │ mic:     the car's microphone ─▶ dongle (Siri, calls)
                                                    ▼
                    mibcp.jar inside the car's screen software (OSGi bundle, IBM J9, Java 1.4)
                    touches, knob, buttons, power states, screen switching, MENU tile,
                    audio focus, cluster texts ◀── TCP 127.0.0.1:7655 ──▶ carplayd
```

| Part | Where | What |
|---|---|---|
| Dongle protocol | `src/cp_proto.*`, `src/cp_session.*` | messages, init sequence, heartbeat, reconnect. Portable C99, no I/O. |
| Controller | `src/carplay_ctl.*` | all decisions: which screen, keys, audio streams and focus, mic, keyframes |
| H.264 fix-up | `src/h264wp.*` | rewrites the phone's stream for the car's decoder (weighted prediction, picture order) |
| `carplayd` | `target/carplayd.c`, `cp_usb`, `vidplay`, `audio_out`, `iom`, `pcmfs`, `mic_in` | the program in the car: USB, decoder, display, sound, microphone |
| The hook | `java/src/mibcp/` | `mibcp.jar` in the car's screen software: `Hook`, `Keys`, `Spies`, `Tile`, `Cluster`, ... |
| Install / Remove | `tools/mib/hook/`, `target/mibpatch.c` | patch the screen software's start file by fingerprint (`known_firmwares.txt`), keep and restore the original |
| Ride mode | `tools/mib/ride/` | starts `carplayd` at every start, logs every drive to the card, the safety counter |
| Everyday sheet | `tools/mib/RIDE.txt` | copied to the card |
| Firmware tools | `tools/fw/` | unpack QNX IFS / app.img / J9 classes; `fwcheck.py` compares a firmware with the tested one |
| Emulator | `tools/qemu/` | real QNX 6.5 in QEMU: runner, car rehearsal and its stand-ins of car-only programs |
| Tests | `tests/` | PC tests, mocks of the car's libraries (copied from the car's real behaviour), replay of real dongle sessions |
| Developer tools | `tools/cpcapture.c`, `tools/mib/plan*.txt`, ... | the dongle on a laptop, test plans that were run in the car during development |

All C is C99, so it builds with the host GCC (tests with ASan/UBSan) and the
QNX 6.5 cross compiler (`make qnx`, Docker).

## Documents

| | |
|---|---|
| [docs/STATUS.md](docs/STATUS.md) | what works, what doesn't, the next steps |
| [docs/HMI_HOOK.md](docs/HMI_HOOK.md) | the full development diary: every car test and drive, causes and fixes |
| [docs/FIRMWARE_CHECK.md](docs/FIRMWARE_CHECK.md) | other firmware versions, Install by fingerprint |
| [docs/ANDROID_AUTO.md](docs/ANDROID_AUTO.md) | Android Auto: what is built, what is untested |
| [docs/NVDEC_RESEARCH.md](docs/NVDEC_RESEARCH.md) | the car's video decoder: speed and delay |
| [docs/DISPLAY_NOTES.md](docs/DISPLAY_NOTES.md) | how the car composes its screen |
| [docs/DONGLE_LAPTOP_TEST.md](docs/DONGLE_LAPTOP_TEST.md) | the dongle on a Linux laptop: record real sessions for the tests |
| [CLAUDE.md](CLAUDE.md) | rules, commands and pitfalls (also read by Claude Code) |

## Protocol notes

- Init: heartbeat first, then DPI, Open (`format=5`, so keyframe requests
  work), night/hand/charge files, box name, BoxSettings, Wi-Fi enable/band, mic,
  audio over USB; `WifiConnect` 1 s later; a heartbeat every 2 s (the dongle
  drops the session after ~10 s without one).
- CarPlay sends one keyframe at the start; after any loss, request one
  (`CP_CMD_REQUEST_KEYFRAME`). Dropping late pictures beats showing them.
- Encryption (0xF0) is started by the host and never enabled: picture and sound
  are always in the clear.
- The dongle also has a mass-storage interface: claim the vendor interface
  (class 0xFF) only.
- Don't update the dongle firmware.
