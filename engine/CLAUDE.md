# The CarPlay engine - instructions for Claude

This is `engine/` of the MIB1_HIGH_CarPlay_AndroidAuto repository (one
repository: `launcher/`, `engine/`, user docs in `docs/`, the release check
in the root `Makefile`; `CONTRIBUTING.md` explains the layout). On the SD
card the engine is the `mibcarplay/` folder.

Native Apple CarPlay on a VW Golf 7 head unit **MIB1 High** (MHIG, train
MHIG_EU_VW_S1054, MU 0290, HW H42; NVIDIA Tegra 2 "MMX" running QNX 6.5, HMI in
an IBM J9 JVM) with a **Carlinkit CPC200-CCPA** (= "A15W") wireless CarPlay
dongle on the car's USB port. The dongle does WiFi/iAP2/AirPlay with the
iPhone and gives us H.264 video + PCM audio over USB; we decode and show it
with the unit's own NVIDIA hardware and play the audio through the car.

Read `docs/STATUS.md` first (stages, what works, what does not, next steps).
Deep notes and every car result: `docs/HMI_HOOK.md` (long, chronological).

## The owner's rules (non-negotiable)

1. **CarPlay (and Android Auto, since 2026-11-05) through the dongle only.**
   No Raspberry Pi, no other dongle types. Genuine CPC200-CCPA (USB
   1314:1520/1521). Do not update the dongle's firmware.
2. **Everything reversible and safe.** Nothing on the unit is changed except
   one HMI start file (`lsd.sh`) by `tools/mib/hook/install.sh`, which keeps
   the original; the hook is **one-shot** (active for the next start only, any
   restart after = stock car). Ride mode (owner's choice, 2026-11-04,
   `Ride: install`): the hook at every start while the SD card's ride switch
   is there; 2 starts without the HMI up -> stock until re-installed; card out
   = idle; the only flash writes are mibcp/ride_fails (2 per start). Keep
   these properties in every change. Never write to the unit's flash
   otherwise; logs go to the SD card, runtime files to RAM.
3. **Do not look up or crack the unit's credentials/passwords** (root
   passwords, password lists in M.I.B. etc.). Not opened, not wanted.
4. **No wasted car trips.** The owner drives to the car for every test. Before
   handing over an SD card **all of these must pass**:
   `make test ctl-test nv-test carplayd-test hook`, `make stack-check`,
   `make pcmfs-qemu`, and **`make car-rehearsal`** (the car plan on real QNX
   under QEMU). Several car runs were wasted by things that differ between
   the PC and the MIB (thread stacks, /tmp without FIFOs, GEM screenshot
   sizes, tools needing a terminal); the rehearsal now catches these.
5. Test plans for the car must be **self-paced**: each test waits for OK on
   the steering wheel (`KP_KEY 4 40`) and announces itself with cue beeps;
   give the owner a printed list (`tools/mib/RUN20.txt` style). The GEM
   screen does not come back once left, and instructions on it are too short.
6. Don't run downloaded third-party code without reading it; keep downloads in
   their own folder (`/home/kali/mib_research/repos`); run Python on untrusted
   files with `python3 -I`.
7. One git repository at the repository root (branch `main`, started fresh
   2026-12-12 for publishing; no commits yet). The old engine-only history
   was deleted at the owner's request (2026-12-12) - it carried the owner's
   e-mail, so no git history that identifies the owner remains anywhere.
   Commit only when asked; one commit per finished change with a message
   saying what and why. `build/`, `.venv/` and `third_party/ffmpeg/` are not
   tracked (see `.gitignore`).
   Private inputs (firmware, backups, drive logs) live in `../../private/`
   (Makefile `PRIVATE`), never in the repository.

## Explaining to the owner

The owner is not a programmer: plain language, what it means for them, short
instructions with exact button names. Report failures honestly with the log
evidence. Say clearly what was tested where (PC / QNX in QEMU / car).

## Environment

- Kali Linux VM, user `kali`. `/tmp` is a **6 GB RAM disk** (it filled up once:
  keep big downloads on the main disk).
- QNX 6.5 toolchain in Docker: image `qnx65-armv7-toolchain:8.5` (source in
  `../../private/qnx65-armv7-toolchain`). Docker needs `DOCKER="sg docker -c"`:
  `make qnx DOCKER="sg docker -c"` (the Makefile passes it through).
- QEMU runs real QNX 6.5 (cortex-a15 virt, 2 cores): `tools/qemu/qnxrun.sh`. No network
  and no RAM-disk driver there (QNX's cache_init fails on the virt board).
- ffmpeg: `.venv/lib/python3*/site-packages/imageio_ffmpeg/binaries/ffmpeg-*`
  (imageio-ffmpeg 0.7.0, made by `make setup`; `FFMPEG_PY` points elsewhere).
- Contributors' environment (2026-12-12): `Dockerfile.dev` = Debian 13 + the
  QNX compiler copied from the toolchain image (run through its `qnx` wrapper:
  the toolchain brings its own make/as/ksh, never put it on the normal PATH) +
  QEMU + JDK + pinned ffmpeg + M.I.B.'s menu file. `QNX_DIRECT=1` there makes
  QNX_RUN, qnxrun.sh, car_rehearsal.sh, dev_check.sh and release_check.sh call
  the compiler directly instead of `docker run`. Root `make dev-image /
  dev-quick (5 s) / dev-check (~9 min) / dev-release-check (~15 min)`. The
  full release check passed inside it on a clean copy (2026-12-12). Any new
  tool, Python module, font or system file a test needs must go into
  Dockerfile.dev too: a clean-copy dev-release-check finds what is missing
  (it found Pillow, DejaVu font, ipxe-qemu, libx11-dev, and build/fwcheck,
  which no rule made - now `FWDATA` in the Makefile).
  Missing inputs (2026-12-13): `launcher/tests/private_check.sh hook|release`
  lists the private inputs a run lacks (incl. "unit is not S1054") - dev_check
  skips the hook with that list, release_check stops before building.
  `make card`/`release-zip` check the PASSED stamp first (`release-passed`).
  `make dev-*` stop with a clear line when the container is missing or was
  built from another Dockerfile.dev (image label `mibcp.recipe` = its sha1).
  h264wp-test uses the owner's 4 recordings, else any `dongle_tests/*/video.h264`.
- The green menu (GEM.jar, de.audi.gem) re-reads every .esd (unit's ~90 in
  /eso/hmi/engdefs + the card's) in a thread at each opening and then always
  calls setScreenToShow(main): ~4-5 s after opening it jumps to its first
  page. Not ours, not fixable without changing the car's software: the docs
  tell users to wait ~5 s. GEM shows screen names in lower case, sub-pages
  after a page's own entries. Doc pictures docs/images/green_menu_*.png are
  drawn by launcher/tests/green_menu.py from the real .esd and the sandbox
  outputs (build/actions/shots); test-actions fails when they are stale
  (`make pictures`).
- SD card: `/media/kali/DATA_FAST` (FAT32, also holds M.I.B.). The card image
  is built by `make sdcard-tools` into `build/sdcard_tools/` and copied over;
  check with `cmp` that every file matches.
- Outside this folder: `../../private/unit_backup` (the owner's unit backup incl.
  `lsd.jxe`), `../../private/unit_appimg/app.img` (+ `extract/`), `../../private/car_results/results_N`
  (copies of every car run), `../../private/MHIG_EU_VW_K1540_1` (a newer reference
  firmware), `../../private/node-CarPlay`, `/home/kali/mib_research/repos` (protocol repos,
  dongle firmware extract), `../../private/AutoKit_*.apk`.
  Firmware tools: `tools/fw/ifsx.py` (IFS), `qnx6x.py` (app.img),
  `j9rom.py` (HMI `lsd.jxe` classes). `build/fw/` has extracted copies.

## Build and test

| Command | What |
|---|---|
| `make test` | protocol unit tests (cp_proto/cp_session) |
| `make ctl-test` | the controller (screen, keys, audio routing, mic) |
| `make nv-test` | audio outputs vs mock nvaudio, io-media path, mic, iomplay |
| `make carplayd-test` | carplayd end to end on the PC (mock dongle/decoder/GL/hook) |
| `make hook` / `hook-qnx` / `hook-j9` | the HMI hook jar; its install scripts on QNX ksh; the jar in the unit's own J9 |
| `make qnx` | all car binaries (Docker) |
| `make stack-check` | every function's stack frame <= 16 KB (MIB threads get 128 KB) |
| `make pcmfs-qemu` | the io-media stream server on real QNX |
| `make car-rehearsal` | `tools/mib/plan_hook.txt` unchanged on QNX/QEMU with the card's binaries; `tests/rehearsal_check.py` judges it |
| `make sdcard-tools` | builds the SD card folder |
| `make all` | PC tools incl. `build/cpcapture` (dongle on the laptop) |

The car runs: GEM (engineering menu, needs M.I.B. on the card) -> mibcarplay
-> "Hook: install" -> restart -> "Hook: test" (runs `plan_hook.txt` with
`steprun`, results to `mibcarplay/results_N` on the card) -> restart ->
"Hook: uninstall" -> restart. Copy results to `../../private/car_results/` before
anything else, then analyse.

## Layout (main parts)

- `src/` portable C99 (PC + QNX): `cp_proto` (dongle messages), `cp_session`
  (init, heartbeat, reassembly), `carplay_ctl` (all logic: screen switching,
  keys, audio streams/labels, mic), `pcm_conv` (64-tap resampler), `h264wp`.
- `target/` QNX programs/modules: `carplayd` (the CarPlay daemon), `cp_usb`
  (libusbdi), `audio_out` (nvaudio ANN1/ANN2, io-media `iom:`), `iom` (our
  io-media graph), `pcmfs` (seekable stream resource manager for io-media),
  `mic_in` (car mic SSE_REC), `vidplay` (OMX decode + GLES), `hookctl`,
  `steprun`, test tools `nvplay` `mictest` `iomplay` `cpdongle` `omxdec`.
- `java/` the HMI hook bundle `mibcp.jar` (OSGi, inside the HMI): spies on
  touch/keys/display/audio-manager DSI and bridges them on TCP 127.0.0.1:7655.
- `tools/mib/` everything on the card: `plan_hook.txt` (current car plan),
  `run_tests.sh`, `hook/*.sh`, `dm_guard.sh`, `back_to_car.sh`, `RUN20.txt`.
- `tools/qemu/` QEMU runner, `car_rehearsal.sh`, `car/` stand-ins.
- `tests/` PC tests and mocks (mock nvaudio/omx/gfx/usbdi, fake hook).

## Things that cost us car trips (do not repeat)

- MIB `/tmp` is shared memory: no FIFOs (mkfifo ENOSYS). RAM disks: `/fs/tmpfs`.
- io-media sniffs a file and seeks back: inputs must be seekable -> `pcmfs`.
- io-media's WAV player reads 32 KB per read() and takes a SHORT read as the
  end of the file (run 14): pcmfs answers a read only when complete. The
  rehearsal's fake_iomedia reads exactly like it; don't weaken that stand-in.
- Music is stereo only (owner): no mono fallback; a dead graph is retried.
- QNX `SETIOV` evaluates its arguments twice (`iov[n++]` breaks).
- A process cannot open its own resource-manager path without `_RESMGR_FLAG_SELF`.
- `top` needs a terminal on the car: use `pidin times` snapshots.
- GEM screenshots are 5-8 KB; a black screen is ~2.6 KB (`dm_guard.sh` uses 3.5 KB).
- `DMRCClient -sc` at the same moment as the HMI's own switch hangs both.
- carplayd at the inherited priority 13 starved the HMI (touch lag): video 10, USB 12, audio 15.
- Missed wakeups: check the loop's run flag under the lock right before every wait.
- Stand-ins (mocks) of the car's libraries must be COPIES of the decompiled
  car code, not of our assumptions: runs 16 and 17 were lost because
  mockusbdi.c numbered endpoints as we thought. The MIB's
  usbd_endpoint_descriptor() takes the endpoint ADDRESS (0x81), not an index;
  walk an interface's endpoints with usbd_parse_descriptors().
- The MIB has 2 CPU cores (Tegra 2): QEMU runs with -smp 2 (QEMU_SMP) so races
  show up. pcmfs must update a read's offset BEFORE MsgReply (the reader may
  lseek right after; rehearsal 2026-11-04: io-media's sniff seek was lost).
- Never put `audio_out`/`pcm_conv` structs on the stack (~140 KB each).
- USB bulk reads with a timeout lose the bytes that arrive as it runs out
  (run 18: blocky picture). Read with USBD_TIME_INFINITY, end with
  usbd_abort_pipe (cp_usb_cancel).
- The car's decoder holds ~12 frames of a pic_order_cnt_type 0 stream
  (CarPlay's): h264wp rewrites it to type 2.
- libnvomx's copy into a normal output buffer leaks the picture's mappings
  (~9 MB/s; runs 18-20 crashed after 3.5-5 min). Only the EGL image
  (zero-copy) path is safe; carplayd logs "stats: address space".
- The MIB's /tmp holds no folders (mkdir: Function not implemented; QEMU's
  /tmp does): RAM files go flat into /tmp with an mcp_ prefix.
- The steering-wheel voice key also starts the car's own voice control: it
  takes labels 112/113 and its end stops them for us too (run 22).
- The zero-copy EGL image is bottom-up (run 22 upside down): picture checks
  must read a row off the middle (the middle row looks the same flipped).
- NVIDIA GL needs a context current on the calling thread (no texture
  without one: run 20 lost zero-copy). The mock GL enforces it now; test
  every feature in the car's mode (-o 250: window closed at the start).
- The car's video decoder refuses to start (OMX Loaded->Idle:
  InsufficientResources) while the HMI is still starting (drives 4-7,
  2026-11-06: black screen with the early start). The window and decoder are
  set up only after the hook answers + `-e` settle; a decoder that never
  reaches Executing ends carplayd with exit 4 (the supervisor restarts it).
  The QEMU rehearsal cannot show this (fake hook, no real decoder):
  carplayd_test's early-start scenario (MOCKOMX_BUSY_FILE) covers it.
- Set up HMI stand-ins the way the CAR's bundles.properties starts them:
  the car starts LscTNG, not de.vw.mib.skin - the tile caption read the skin
  bundle's (null) text updater on the car while the J9 test, which filled
  that field itself, passed (drives 8-13). `tile-check` now checks it.
- The car's decoder pauses ~1 s when the unit is busy (start, a route
  starting): the video queue holds ~3 s (96 frames, 8 MB) so a pause is
  caught up, not skipped (drives 11-13: 32 overflowed).
- QEMU's generic timer runs at 62.5 MHz but the BSP's startup-virt programs
  the QNX tick for 12 MHz: QNX time ran ~5x fast and timer interrupts swamped
  the guest (2026-11-10: every rehearsal step timed out). qnxrun.sh passes
  `-cpu cortex-a15,cntfrq=12000000` (QEMU_CNTFRQ): QNX seconds = real seconds.
  If emulator steps time out for no reason, time a `sleep 20` first.
- HMI methods can be stubs on S1054: ActiveSource.lastReportedData()
  returns null (the cluster source was never restored, drives 1-13). Read
  the BAP value the cluster got last from the data pool
  (`stage.context.dataPool.get(functionId()).getLastValidValue()`); check a
  method's bytecode (j9rom.py -d) before relying on what its name promises.
- The release check is `make release-check` in the repository root
  (launcher/tests/release_check.sh): builds hook/qnx/card once, runs the PC lane and
  the emulator lane side by side, skips a group only when the sha1 of every
  file it reads equals a passed run (FORCE=1: all; ~13 min full). `make card`
  refuses unless build/release/PASSED matches the current inputs. Engine
  targets take NO_PREREQ=1 to skip their prerequisite chains. Don't run
  builds by hand while it runs (shared build folders).
- The car's decoder hands a picture out only when the next one comes
  (docs/NVDEC_RESEARCH.md: 54 ms at 30/s, 229 ms live). carplayd -r releases
  it (a "nothing changed" picture, h264wp_skip). The iPhone marks pictures
  long-term (MMCO 6): any picture we make must name its reference
  (ref_pic_list_modification) - list position 0 is an older picture otherwise.
- A start from power-save standby (car unlocked, unit fully on later; drive
  15, 2026-11-12): the hook got no key, knob or tile event the whole drive.
  The HMI's DSI providers (AbstractProvider) unregister their OSGi service on
  a lost connection and register again; the native side forgets every
  notification and the HMI's clients subscribe again. Our spies must too:
  Again.java re-subscribes when a service comes again or PM goes standby ->
  on, and Keys.rewrap takes out the HMI listener's second copy.
- The HMI behind our CarPlay window still gets touches/knob/keys for its own (hidden) screen
  unless Keys' Filter holds them (drives 20/21/25: language changed, radio to AM). Never pass
  input to the HMI while DM_ACTIVE_CONTEXT is ours.
- The decoder manages ~22 pictures/s on moving maps: ask the phone for 20 (-F / VIDEO_FPS).
- Power states: a car-unlock wake is 9 -> 0 without ever being ON; count any change into a
  down state as a normal switch-off.
- Install never ships Volkswagen files (2026-12-09): `mibpatch` (target/mibpatch.c, data from
  tools/mib/hook/known_firmwares.txt) recognises the unit's lsd.sh / bundles.properties /
  lsd.jxe by SHA-1, makes the patched files ON the unit from its own and checks the result's
  fingerprint; `unmake` rebuilds the original. S1054's result must stay sha1 432ae876...
  (mibpatch_test). A firmware joins known_firmwares.txt (`make known`) only after a clean
  tools/fw/fwcheck.py report. build/hookfw = test inputs only; tools/mib/hook/known/ is
  local-only (git-ignored). Before publishing: tools/publish_check.py.
- Generated HMI numbers differ between firmwares (tile datapool 23875/24261, event 3435/3437):
  read them by name from the car's constant classes (Tile.constant), never hard-code.
- QEMU's /tmp is /dev/shmem: files with slashes in their names, no mkdir, no rename (the unit has
  both); the launcher's QNX Install/Remove test uses stand-in mkdir/mv for that.
- Also on QEMU's /dev/shmem: two threads appending to one log file at once can overwrite each
  other's line (NUL bytes, a lost line; 2026-12-12 zz_ride_bench failed now and then on the
  missing "held picture released" line). Rehearsal checks must not hang on one line written
  while other threads log: accept a second record of the same fact (the RESULT summary).
  tests/mockgfx.c writes each log line with one write() (QNX's stderr wrote it in pieces).
