# Contributing

Thanks for helping! If you are a *user* with a problem, you don't need any of
this — open an [issue](https://github.com/Gadzhovski/mib1-high-carplay-androidauto/issues/new/choose). This page is for changing the
code.

## Start here

All you need is **Docker** (Docker Desktop on Windows and Mac) and **make**
(Linux: usually there; Mac: `xcode-select --install`; Windows: use the Ubuntu
terminal of WSL, which Docker Desktop also works in).

```sh
git clone https://github.com/Gadzhovski/mib1-high-carplay-androidauto
cd mib1-high-carplay-androidauto
make dev-image        # once: the test container with every tool
```

The first `make dev-image` takes **10–30 minutes** (10 on a 4-core PC),
because it builds the QNX compiler from source (a ready-made one can't be
shared: it contains QNX's files). After that it takes a minute or two, and
only when the container's recipe changes.

Then, while you work:

| Command | Takes | What it tests |
|---|---|---|
| `make dev-quick` | seconds | the dongle protocol, the car logic (262 checks), the menu |
| `make dev-check` | about 9 minutes | all of that, plus audio, CarPlay end to end on the PC, the car programs compiled for QNX, real QNX in the emulator |
| `make dev-shell` | | a shell inside the container, for single tests |

Each ends with `CHECK OK`, or names what failed and where its log is. Run
`make dev-quick` often and `make dev-check` before a pull request. Tests that
need files you don't have are listed as *skipped* with the reason; that is
fine for a pull request.

After `git pull`, just run them again. If the container's recipe
(`Dockerfile.dev`) changed, they stop and say so: run `make dev-image` again
(a minute or two).

The container is the same on every computer: every tool pinned to the
versions the release check passed with (`Dockerfile.dev`). Your files stay
where they are; the container only works on them while it runs. The hook
tests also need your own unit's files; without them they are listed as
skipped (see [Private inputs](#private-inputs-never-in-the-repository)).

> **Apple Silicon Macs (M1–M4)** run the container in emulation: expect it to
> be several times slower, and the emulator tests may time out for that reason
> alone.

**Everything below is reference** — read a section only when you reach it.
The one thing to read first is [The three rules](#the-three-rules); they keep
people's cars safe.

- [The three rules](#the-three-rules) — read these
- [How it works](#how-it-works-in-one-minute)
- [Repository layout](#repository-layout)
- [Setting up (private inputs, working without the container)](#setting-up)
- [Building and testing](#building-and-testing)
- [Making a release](#making-a-release)
- [Adding a new firmware](#adding-a-new-firmware)
- [Pull requests](#pull-requests)

## The three rules

People install this in their cars, and most of them can't repair a broken
head unit. Every change must keep these:

1. **Reversible and safe.** The only change on the unit is the one start file
   (`lsd.sh`), made by `mibpatch` from the unit's own file and only for a known
   fingerprint. Never write anything else to the unit's flash: logs go to the
   SD card, runtime files to RAM (`/tmp`). The safety counter (two failed starts → stock)
   must keep working.
2. **No Volkswagen files and no private data in the repository.** Firmware
   files, extracted classes, your unit's backup, drive logs with phone names
   or positions stay outside the repository (see [Setting up](#setting-up)).
   `make release-zip` runs `engine/tools/publish_check.py`, which refuses
   them; run it yourself before a pull request.
3. **Never look up or crack the unit's passwords.** The project does not need
   them and does not use them.

Also: do not update the dongle's firmware (the protocol is matched to the
firmware the CPC200-CCPA ships with).

## How it works in one minute

```
 iPhone ──Wi-Fi/BT──▶ Carlinkit dongle ──USB──▶ carplayd (on the unit, QNX 6.5)
                                                 │  picture: H.264 ─▶ NVIDIA decoder ─▶ screen layer
                                                 │  sound:   PCM ─▶ the car's audio channels
                                                 ▼
                         mibcp.jar (inside the car's own screen software, Java)
                         touches, knob, buttons, screen switching, MENU tile,
                         audio focus, cluster texts  ◀── TCP 127.0.0.1:7655 ──▶ carplayd
```

- **`carplayd`** (C, `engine/target/carplayd.c` + `engine/src/`) talks to the
  dongle, decodes the picture with the unit's own NVIDIA decoder, plays the
  sound through the car's channels, and runs the screen and audio logic
  (`engine/src/carplay_ctl.c`).
- **The hook `mibcp.jar`** (Java 1.4 for the unit's IBM J9, `engine/java/`) is an
  OSGi bundle loaded by the car's screen software (the "HMI"). It reports
  touches, keys, power states and screen changes to `carplayd` and switches the
  screen on its request.
- **Install** (`engine/tools/mib/hook/install.sh` + `engine/target/mibpatch.c`)
  adds one line block to the HMI's start file `lsd.sh` so that it loads the
  hook, and **ride mode** (`engine/tools/mib/ride/supervisor.sh`) starts
  `carplayd` at every start while the card is in.
- **The launcher** (`launcher/`) is the menu in the car's green engineering
  menu: `menu.py` generates the menu file, every entry runs `act.sh`.

The long story, with every car test: `engine/docs/HMI_HOOK.md`. Current
state: `engine/docs/STATUS.md`.

## Repository layout

```
README.md, docs/          for users (install, everyday use)
CONTRIBUTING.md           this page
Makefile                  make dev-image / dev-quick / dev-check, the launcher,
                          the release check, the card, the zip
Dockerfile.dev            the test container: every tool, pinned
scripts/setup.sh          without the container: engine/.venv and a readiness report
launcher/
  menu.py                 the green-menu pages (generated, checked line by line)
  act.sh                  every menu entry (QNX ksh)
  START_HERE.txt          the first file users see on the card
  tests/                  menu, entries in a sandbox, real QNX, card contents,
                          release_check.sh
engine/
  Makefile                the engine's builds and tests
  src/                    portable C99 (PC + QNX): dongle protocol, session,
                          controller, PCM resampler, H.264 fix-up
  target/                 QNX programs: carplayd, mibpatch, hookctl, test tools
  java/                   the hook mibcp.jar (src/), its PC test (test/),
                          stand-ins of the car's classes (stubs/)
  tools/mib/hook/         Install / Remove / Status scripts, known_firmwares.txt
  tools/mib/ride/         ride mode (supervisor.sh, ride.conf)
  tools/fw/               firmware unpackers and fwcheck.py
  tools/qemu/             real QNX 6.5 in QEMU: runner, car rehearsal
  tests/                  PC tests and mocks of the car's libraries
  docs/                   technical notes
```

On the SD card the engine folder is called `mibcarplay/` (the scripts on the
unit use that path), the launcher `MIB1_HIGH_CarPlay_AndroidAuto/`.

## Setting up

The [container](#start-here) is the supported way: it has every tool, and the
QNX toolchain and M.I.B. are built into it. The only inputs it can't have are
the private ones below.

### Private inputs (never in the repository)

Some tests need files that may not be published. They live in a folder **next
to** the repository, `../private/` (change it with `make PRIVATE=/path/...`).
`make dev-check` connects that folder to the container (read-only) when it
exists.

**You can work without any of them.** `make dev-quick` and `make dev-check`
need none: without them the hook tests are listed as *skipped* and everything
else runs. Only the full release check (making a card or a release) needs all
of them, from a unit with the tested firmware (S1054); it lists exactly what is
missing before it starts, and changes nothing.

| `../private/...` | Needed for | Where from |
|---|---|---|
| `unit_appimg/app.img`, `unit_appimg/extract/eso/hmi/lsd/` | the hook (compiled and tested against the car's own classes), tile check | your own unit: launcher → Phone_Advanced → **Back up unit software**; unpack with `engine/tools/fw/qnx6x.py` |
| `unit_appimg/k1540_jre/` | `hook-j9` (the hook in the unit's own J9 VM under QEMU) | the J9 files from a firmware's IFS (`engine/tools/fw/ifsx.py`) |
| `unit_backup/*/*-lsd.jxe`, `*-GEM.jar` | `hook-j9`, the green-menu parser test | your unit's backup |
| `dongle_tests/<capture>/` | the release check: the picture fix-up on a real iPhone stream (at least one recording); replays of real sessions | `engine/build/cpcapture` with the dongle on the laptop |
| `publish_private.txt` | optional: extra private words the publish check looks for (one per line) | you |

### Which tests need what

**You rarely need this table:** `make dev-check` runs every test it can and
lists the rest as skipped, with the reason. For reference:

| Command (in `engine/`) | Needs |
|---|---|
| `make test ctl-test nv-test` | nothing extra: protocol, controller, audio (with stand-ins of the car's libraries) |
| `make carplayd-test` | ffmpeg and the QNX graphics/USB headers (EGL/GLES2/KD/usbdi) of the toolchain project; the Makefile copies them into `engine/build/hostinc/` |
| `make qnx stack-check pcmfs-qemu` | the QNX compiler and QEMU |
| `make hook hook-qnx hook-j9 tile-check` | your unit's files |
| `make car-rehearsal` | all of the above: the car's test plan on real QNX in QEMU with the card's own programs |

All but the last two rows run in the container as it is.

### Without the container (Linux)

If you'd rather install the tools yourself, the list with versions is
`Dockerfile.dev`. Also needed in `../private/`: the
[QNX toolchain project](https://github.com/luka-dev/qnx65-armv7-toolchain) at
commit `baa4522`, with its `qnx65-armv7-toolchain:8.5` image built
(`host-scripts/qnx-run.sh build 8.5`), and
[M.I.B.](https://github.com/Mr-MIBonk/M.I.B._More-Incredible-Bash) 3.7.1. Then:

```sh
make setup     # engine/.venv with ffmpeg at the tested version, and what this computer can test
make quick     # the same tests as dev-quick; make check = dev-check
```

Use `DOCKER="sg docker -c"` with the Makefile commands if your user is not in
the `docker` group yet.

## Building and testing

The whole check before anything goes to a car (about 16 minutes; groups
whose inputs did not change since they passed are skipped, `FORCE=1` runs
everything):

```sh
make dev-release-check     # in the container (needs your unit's files in ../private/)
make release-check         # or on your own computer, with the tools installed
```

It builds once and runs, side by side, the engine's PC tests and the emulator
tests (the hook on real QNX `ksh`, the hook in the car's J9, the car
rehearsal) and every launcher test (the menu read by the car's own
green-menu parser, every entry in a sandbox, Install → Status → Remove on
real QNX, the card's contents).

**Nothing goes to a car without a passed release check.** `make card` and
`make release-zip` refuse otherwise.

Single parts while working (in `make dev-shell`, or on your own computer):

```sh
make quick                           # = make dev-quick
make check                           # = make dev-check
make -C engine ctl-test              # the car logic only
make -C engine carplayd-test         # carplayd end to end on the PC
make launcher && make test-menu      # the menu only
```

### Testing in a car

Only on your own car, and only after the release check passed:

```sh
make card CARD=/media/you/SDCARD     # copies the tested card and compares every file
```

The drive logs land on the card in `mibcarplay/rides/ride_NNNN/`. Keep a copy
in `../private/` before you analyse them.

## Making a release

1. Bump `VERSION` in `launcher/menu.py` and the version in `README.md` /
   `docs/INSTALL.md`.
2. `make release-check DOCKER="sg docker -c"`, which must pass.
3. `make release-zip`: runs the publish check, writes
   `build/MIB1_HIGH_CarPlay_AndroidAuto-vX.Y.Z.zip` and its `.sha256`.
4. Attach both to a GitHub release. Say in the notes what was driven in a car
   and what was only tested on the PC / in QEMU.

## Adding a new firmware

Install only touches a unit whose start file it recognises by fingerprint
(`engine/tools/mib/hook/known_firmwares.txt`). To add a firmware version:

1. Get the official update package for it (from a source you trust, not a
   random file share), and keep it in `../private/`.
2. Compare it with the tested one:

   ```sh
   cd engine
   # once: the reference (the driven S1054, from a unit backup + its app.img)
   python3 -I tools/fw/fwcheck.py profile S1054 <unit backup folder>:<app.img>
   # the new firmware (an update package folder)
   python3 -I tools/fw/fwcheck.py check NAME <update package folder>
   ```

   The report (`build/fwcheck/NAME/report.txt`) says WORKS / SMALL CHANGES /
   NO for every part the tool uses: the start file, the Java API and the HMI
   classes the hook uses, the MENU tile, native libraries, audio names, the
   green menu. Details: `engine/docs/FIRMWARE_CHECK.md`.
3. Only with a clean report: add it to `KNOWN_FW` in `engine/Makefile`
   with status `checked`, run `make -C engine known`, then the release check.
   Install and Remove are then tested on that firmware's own files as well.
4. A firmware becomes `driven` only after a real drive with it.

Never commit the firmware's files, its extracted files or the patched
`lsd.sh`. `known_firmwares.txt` holds only fingerprints (SHA-1).

## Pull requests

- One change per pull request, with what and why.
- Say what you tested and where: PC, QEMU, a real car (which unit and software).
- `make dev-check` passes (say what it skipped). If you have a unit's files:
  `make release-check` passed. A maintainer runs the full release check before
  any release anyway.
- `python3 -I engine/tools/publish_check.py` finds nothing.
- Plain language in everything users see (the menu, `START_HERE.txt`,
  `RIDE.txt`, the docs). Most users are not technical.
- Your contribution is published under the project's license,
  [GPL-3.0](LICENSE). Only send code you wrote yourself or code under a
  GPL-3.0-compatible license (say where it comes from).
