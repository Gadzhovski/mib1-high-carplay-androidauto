# HMI hook: CarPlay through the HMI's own MirrorLink app

Reverse engineering of the unit's HMI (S1054 `lsd.jxe`, read with our own
J9 ROM reader `tools/fw/j9rom.py`) and the design that follows from it.

## Findings

| Topic | Finding | Evidence |
|---|---|---|
| Touch | No touch device on the MMX; the RCC sends touch to the HMI over DSI as `DSIKeyPanelListener.updateGesture(8 ints)` (attribute 13). KD window events never get touch (run 4: 0 events). | DSITracer emulator `sendUpdateTouch` -> `updateGesture`; run 4 |
| MirrorLink app | The HMI contains a complete MirrorLink client (`de.vw.mib.asl.internal.mirrorlink`, DSI `org.dsi.ifc.mirrorlink.DSIMirrorLink`, 26 requests). No MirrorLink service exists on S1054 or K1540, so the menu entry does nothing. | rom dump, K1540 app.img listing |
| What the app does | device list -> connect -> app list -> launch -> app view: `requestContextVisible(true)`; touch in the app view -> `requestSendTouchEvents(Event{x,y,id,pressure})`; phone audio -> HMI requests the RCC route itself and answers `requestAudioConnectionAudible(type, true)` | `MirrorLinkController` disassembly |
| Display | `DISPLAYABLE_MIRRORLINK = 56`. The HMI switches contexts itself; we never call DMRCClient. Run 4: `-sc 250` while 250 was active -> servicemgrmibhigh crash -> watchdog reset. | displaymanagement.Constants, run 4 slog |
| DSI from Java | A DSI service is an OSGi service named after its interface with `DEVICE_NAME`/`DEVICE_INSTANCE`; listeners are OSGi `org.dsi.ifc.base.DSIListener` services. The HMI's `DSISkeletonTarget` picks up any `org.dsi.ifc.*` service, so a Java provider we register is used like a native one. | DSISkeletonTarget, ListenerTracker, TestServer |
| Audio labels | HMI knows `CL_ENT_AMP_MIRRORLINK` 240, `..._PHONE` 241, `..._NAV` 242, `..._SDS` 243, `..._ANNOUNCEMENT` 244, but neither RCC audio table (S1054, K1540) has MirrorLink connections -> may be refused. Usable existing labels: 20 media (MFP), 117 nav voice, 112 voice control, 104 BT call, 113 speech input. HMI sequence: `requestConnection(label,1,0)` -> `startConnection` -> `setVolumelock` + `fadeToConnection(label,1)` -> `fadedIn`; `releaseConnection(label,1)`. | audio.Constants, HsmSoundConnectionHandling, MIB_AudioTable_VW |
| Loading our code | `lsd.sh` builds the HMI boot class path and names `bundles.properties`; both are plain files on /mnt/app. Bundle 97 on the boot class path runs inside the HMI; it starts in `Managed.TARGET` just before the ASL (21), see run 5 below. J9 is CDC Foundation 1.1 (Java 1.4 API, `-noverify`); the core java.* classes are inside lsd.jxe. | lsd.sh, bundles.properties, J9 under QEMU |
| Firmware K1540 | MirrorLink interfaces, constants and ML classes identical; NVIDIA lib file set identical (versions 12.0185 vs 12.0176). Hook works unchanged; `install.sh` refuses any lsd.sh it does not know. | romk dump, app.img lists |

## Components

- `java/` mibcp.jar (bundle 97): spies on KeyPanel/AudioManagement/DisplayManagement,
  `DSIMirrorLink` provider (`MirrorLink.java`), bridge on 127.0.0.1:7655.
  Active only when `/fs/sda0/mibcarplay/hook/hook.properties` exists (SD card).
  Checks: `j14check.py` (no Java 5+), `j9api.py` (every java/org.osgi/org.dsi
  member exists in the unit's lsd.jxe), `HookTest` (mock OSGi + fake HMI),
  `make hook-j9` (runs in the unit's own J9 VM under QEMU).
- `tools/mib/hook/` install/uninstall/enable/disable (verify-before-change,
  refuse unknown lsd.sh; `test_hook_scripts.sh` sandbox test), test plan
  `plan_hook.txt`.
- `target/carplayd.c` the CarPlay program: dongle (`cp_usb`, `cp_session`) ->
  `src/carplay_ctl.c` (PC-tested state machine) -> decoder/GL window on 56,
  hook bridge, `audio_out` (io-audio). `-D file` = demo without dongle.
  Tests: `make ctl-test`, `make carplayd-test` (mock dongle/decoder/GL + fake hook).

## Bridge protocol (one line each way)

hook -> program: `EV VISIBLE 0|1`, `EV VIEWPORT x y w h`, `EV TOUCH x y id pressure`
(pressure 0 = release), `EV AUDIBLE type 0|1`, `EV CONNECT`, `EV DISCONNECT`,
`EV LAUNCH`, `EV KP_GESTURE ...`, `EV AM_START label x`, `EV AM_FADEDIN ...`,
`EV AM_ERROR ...`, `EV DM_ACTIVE_CONTEXT ...`, `EV ML_IN ...` (log).

program -> hook: `PING`, `STATE`, `DEVICE name`, `NODEVICE`, `AUDIOREQ type 0|1`
(type 0 ent, 1 phone, 2 nav, 3 ann, 4 voice), `AM_REQ label`, `AM_FADE label`,
`AM_REL label`, `AM_GET`, `DM_SWITCH a b c`, `QUIT`. Reply `OK ...` / `ERR ...`.

## Safety: one start only

- `lsd.sh` (the HMI start, run once per boot by `runHMI.sh`) uses the hook only
  when `mibcp/armed` exists, run mode is `normal` and `BASE_DIR` is `/eso/hmi`.
  It deletes `armed` (remount `/mnt/app` rw, `rm`, `sync`, ro) before j9 starts,
  in the background with a 6 s limit; if the delete fails or hangs the hook is not
  used and the HMI starts stock (a hang only delays that start by ~6 s). Every later start, including after
  a crash or watchdog reset, is stock without GEM or SD card. Never in SWDL.
- Armed by `install.sh` and `enable.sh`; `disable.sh` disarms; `uninstall.sh`
  restores the byte-identical original `lsd.sh` and removes `mibcp/`.
- `make hook-qnx`: original and patched `lsd.sh` with the real QNX 6.5 ksh under
  QEMU in 16 situations (incl. a hanging mount); the HMI command line must be identical to the original
  except for the one armed normal start (33 checks; a broken patch fails 8).
  The test's reference command line equals the unit's real one (run 4 `pidin arg`,
  72 arguments; only OEM/REGION come from another script).

## Run 5 (car) and what changed

| Result | Evidence |
|---|---|
| Hook ran inside the HMI, HMI stable (no fault/reset in slog) | `h00` "hook used for this start", `h01` PONG |
| Touch reaches us without MirrorLink: `KP_GESTURE 13 <phase> x y ...` (phase 4 = down, 1/3 = move/up), plus `KP_ENCODER`, `KP_KEY 1 <code>` (HMI keys), `KP_KEY 4 <code>` (steering wheel; 50 = voice starts the HMI's SDS: AM 112/113) | `h10`, `h13` |
| RCC audio manager grants our requests for labels 117, 112, 20, 104, 113 (`AM_START`, `AM_FADEDIN`); nvaudio ann1/ann2/mpl1 open | `h20`..`h25` |
| No io-audio devices (`/dev/snd` missing, 0 cards): audio must go to nvaudio devices | `h27`, `h28` |
| nvaudio `mic` delivers all zeros (runs 3 and 5), `ent1ent2` cannot be opened | `mic_sds.wav` |
| MirrorLink app never used our service: no `ML_IN` calls; menu entry disabled after every restart | `h10` STATE `listeners 0 1` |

Root cause (lsd.jxe): `MirrorLinkTarget.startup()` -> `initializeDSI()` takes a proxy
from `DSIServiceLocator.getService` and calls `setNotification` on it at once.
`DSIProxyTarget.handlerInvoke` drops calls to a service that is not registered
("The DSI service instance is null") and `serviceStateChangeHandler` does not
repeat them when the service appears later; it only calls `registered()`
(-> `MirrorLinkController.registered()` loads the persisted MirrorLink-active
flag into the menu; without a service the menu shows the default, disabled).
In run 5 bundle 97 was a late-load bundle and its activator waited ~15-20 s for
the SD card, so the provider appeared long after MirrorLinkTarget subscribed.

Changes for run 6: bundle 97 starts in `Bundle.Startup.Managed.TARGET` before
the ASL (21) and registers the provider synchronously in `start()` (SD config
only as an optional `enabled=0` off-switch); hook log in `/tmp/mibcp.log`
(the card is read-only at boot); `Watch` logs every MirrorLink OSGi
service/listener event; test plan keeps the person in GEM until the end (GEM
can open a script console only once per start), numbered sound tests, mic via
`mic`/`sse_rec`/during the HMI's voice control, own-screen test (context switch,
run-4 method) before MirrorLink; scripts record their actions in
`hook/actions.log`; read-only `hook/status.sh`.

AutoKit 2025.03.19 APK: the app code is packed with 360 Jiagu (encrypted DEX,
only decrypted at runtime) - not unpacked. Unprotected parts: `libconnection.so`
= libusb transport only; `libAudioProcess.so` = WebRTC APM (AEC/AECM, AGC, NS at
16 kHz): the head unit cleans the car microphone before sending it to the
dongle, so CarPlay calls/Siri need echo-cancelled mic audio (the MIB's
`sse_rec` may already be that).

## Runs 6/7 (car) and the own-screen design

| Result | Evidence |
|---|---|
| Hook started before the ASL; the HMI's skeleton accepted the DSIMirrorLink provider, but MirrorLinkTarget still never called it (no `ML_IN`), the menu entry stayed disabled | `hook_log_start` OSGI lines, user |
| Own screen (vidplay, context 250 / displayable 99): 1800 frames at ~24 fps; 195 touches with coordinates while it showed; the HMI behind did NOT react; switching back worked; `DM_ACTIVE_CONTEXT` reported both ways | `h51_*`, photo |
| Announcing a phone to the HMI's MirrorLink app (carplayd on displayable 56) was followed within seconds by a blank screen in both runs (only a restart helped) | `h60_ml_demo`, user |
| Audible: label 117 + ANN1, label 112 + ANN2 (not: 117+ANN2, 112+ANN1, 20+MPL1, 104+ANN1, MPL1 alone) | user, run 7 |
| Microphone: `sse_rec` (6 ch, voice on channel 0) after `AM_REQ 113`; raw `mic` only while the HMI's own voice control runs | `micB_sse.wav`, `micC_voice.wav` |
| KP_GESTURE phases: 4 finger at x,y, 5/6 drag, 1 tap done, 3 drag done; keys: source 1 beside the screen (16 = knob), source 4 steering wheel | `h51_events`, `h13_keys` |

Design since run 8 (MirrorLink provider off, hook late-load again):
`carplayd -o 250` draws on displayable 99 and switches the display to context
250 itself (`DMRCClient -dc/-sc`, run outside the controller lock; never to the
active context; an existing context is not defined twice). `carplay_ctl`
(own mode) tracks the active context from the hook (`DM_ACTIVE_CONTEXT`, the
hook replays the last one to new clients), shows CarPlay when the phone
connects, maps KP_GESTURE to dongle touches, goes back to the HMI's last
context on any key beside the screen (not the knob) or the phone's "back to
car", toggles on a 2 s steering-wheel key hold, and goes back on exit. Audio:
direct RCC labels (nav/alert 117, Siri/call 112) on nvaudio devices through
`audio_out` `nv:` (libnvaudio.so API reconstructed from nvaudio_play, tested
with `tests/mocknvaudio.c` on the PC and on QNX/QEMU). `nvplay` plays WAVs with
the same code. `monitor.sh` logs health to the card every 2 s (synced).

## Run 8 (car) and fixes for run 9

| Result | Evidence |
|---|---|
| Own-screen CarPlay demo shown, touch worked (red square) but slowly | photo/user, `h51_carplay_demo` |
| MENU recognised (`car key 78`), but `DMRCClient -sc 0` never returned while our window was drawing; the tick thread hung with it (no stats, no 2 s hold detection) | `h51_carplay_demo`, `monitor.txt` (context stayed 250) |
| carplayd SIGSEGV in memcpy during its third navigation prompt (third nvaudio ANN1 open); `back_to_car.sh` restored the car screen; servicemgr/HMI alive throughout | console, `monitor.txt` |
| Audible: T1 (117+ANN1, nvaudio_play), T7 (117+ANN1, our nvplay), T8 (112+ANN2, our nvplay) - our audio code works | user |
| MPL1 cannot be opened: "nvaudio_pcm_open 152 failed to allocate connection" (also with nvaudio_play): held by another process (media player); label 20 does switch the source (AM_STOP 12 = FM off) | `h22`, `h23` |
| Steering-wheel codes seen: 36 37 38 39 40 42 43 46 47 (order unknown) | `h55_keys` |
| System very slow during the demo (monitor samples up to 13 s apart): SD writes per touch + monitor sync every 2 s | `monitor.txt` |

Run 9: carplayd closes its window (EGL surface + KD window, GL context kept) on
the decoder thread before every switch back and opens it before showing
(`vp_hide`/`vp_show`; vidplay in runs 6/7 switched back after closing its
window); DMRCClient runs via posix_spawnp with a 4 s limit; one touch log line
instead of hundreds, recordings to /tmp, monitor syncs every ~6 s; demo
without beeps; `nvplay -n 10` tests repeated nvaudio open/close; 30 s melody on
112/ANN2 (music over an announcement channel); crash dumps copied to
`results_N/cores` (carplayd/nvplay built with -g; run-8/9 binaries kept in
build/run8, build/run9); `pidin fd` saved to find the MPL1 owner.

## Music quality

- Resampler (`src/pcm_conv.c`): 64-tap Kaiser windowed sinc (beta 8.6, passband
  0.94 of the lower Nyquist rate). CarPlay rates are exact fractions of 48 kHz
  (44.1 kHz = 147/160, 16 kHz = 1/3, 24 kHz = 1/2, 8 kHz = 1/6): exact
  precomputed phases, fixed point (Q22 coefficients, 64-bit sums; the Tegra 2
  has no NEON). 48 kHz input is passed through bit-exact. Other rates:
  float coefficients interpolated between 256 phases.
- Measured (`make ctl-test`): 44.1 -> 48 kHz flat within 0.007 dB to 19 kHz,
  SNR 88-90 dB from 100 Hz to 19 kHz (the 16-bit limit); output independent of
  chunking. CPU: QEMU (emulated ARM) 12% of a core, real Tegra measured by
  `nvplay -b` in run 9.
- Output path: the nvaudio announcement devices (ANN1/ANN2) are mono, so they
  are only a fallback for music. MPL1 (stereo media) is held by another process
  ("nvaudio_pcm_open 152 failed to allocate connection"); run 9 tries MPL2 with
  labels 20/21/16 and records the MPL1 owner (`pidin fd`). Best-quality music
  needs a stereo entertainment path: MPL2 if it works, otherwise feeding the
  car's own media player.

## Keys, touch and the MIB2 projects (2026-10-31)

KeyPanel constants from the unit's own HMI (`org.dsi.ifc.keypanel.Constants`):
keyboards KBD_FCC 1 (beside the screen), KBD_MFW 4 (steering wheel),
KBD_TOUCHSCREEN_FRONT 13; key states 0 released, 1 pressed, 2 double, 3/4/5
long pressed (the car's own long-press detection); steering keys
KEY_MFW_ARROW_RIGHT 36, ARROW_LEFT 37, UP 38, DOWN 39, ROLLER_LEFT 40,
CANCEL 41, VOLUME_UP 42, VOLUME_DOWN 43, ROLLER_RIGHT 44, ARROW_A_UP 46,
ARROW_A_DOWN 47, PTT_ON 50, HOOK 53, MUTE 57; panel KEY_MED 1, TEL 3, NAV 4,
CAR 6, SET 7, PREV 10, NEXT 14, TUN 15, DDS 16 (knob), VOL 17, MENU 78;
gestures TAP 1, DOUBLETAP 2, RELEASE 3, PRESS 4, DRAG 5, FLICK 6, PRESS2 8,
DRAG2 9, ZOOM 11. No raw touch attribute exists (attributes 1, 2, 7, 8, 9, 12,
13, 18). carplay_ctl uses state 3 for "hold to show CarPlay" (any steering key
except volume, mute, voice, phone) and maps the gestures above.

Touch rate (run 8 hook log): during drags a gesture event every ~6 ms
(~170/s) - the car's touch data is fast; run 8's lag was SD-card I/O in
carplayd/monitor and the stuck tick thread.

Repos reviewed (read only): harman-f/mhi2_altscreen_carplay and
kamgurgul/mib2q-carplay extend the *native* CarPlay of MIB2 units (cluster
map, guidance, calls) - their audio/touch come from the OEM CarPlay stack and
do not exist on MIB1. Useful: the measured MHI2 key map (same VW KeyPanel
API), and the technique of overriding the HMI's
`de.esolutions.fw.dsi.keypanel.DSIKeyPanelDispatcher` (boot class path
prepend) to consume steering keys while CarPlay is shown (future: ⏭/⏮ to
CarPlay instead of the radio). djskual/MibExplorer is a PC tool for MIB2
file access, not relevant here.

Music "same as USB/BT": USB/BT play through the car's media engine (QNX MME,
mme-generic, nvidia_writer) into MPL1 (stereo). Options: MPL2 (run 9 tests
4-6), or feeding CarPlay PCM to MME through a pipe (fildes_streamer /
wav_parser exist on the unit; run 9 records mmecli's help and MPL1's owner).

### Dongle and MIB research, round 2 (2026-10-31, repos read only)

Changes made from it (tests: test_ctl 122, test_proto 670, carplayd 33, nvaudio 11):

- Audio commands 14 INCOMING_CALL_INIT, 15 TBT_START, 16 NAVI_COMPLETE
  (CCPA `audio_protocol.md`, capture-verified). Notification sounds are
  NAVI_START ... NAVI_COMPLETE with no NAVI_STOP: without 16 the nav label
  stayed claimed (radio muted). NAVI_STOP releases at once; the ~2 s of
  silence before NAVI_COMPLETE no longer restarts the stream (PCM within 3 s
  of an explicit stop never restarts a stream).
- Routing by command state + format (as Carlink): call/Siri only for 8/16 kHz
  mono on audio_type 1, ringtone during ALERT_START, everything else media;
  audio_type 2 is always nav. Nav end marker (all 0xFFFF) and near-silent
  warm-up noise in the first 250 ms are dropped.
- Direct mode shares labels properly (call + Siri on 112, nav + alert on
  117): requested once, released with the last stream (a call placed by Siri
  starts ~130 ms before SIRI_STOP); one AM_FADE per AM_START; a hook
  reconnect re-requests shared labels.
- Mic: UseCarMic (7), not UseBoxI2SMic (15): the CCPA has no microphone;
  AutoKit and Carlink send UseCarMic + UseBoxTransAudio (23). Mic upload must be
  16 kHz mono (dongle WebRTC AECM accepts only 8/16 kHz); the dongle does
  AEC/AGC/NS itself.
- First heartbeat one interval after start, not at t=0 (CCPA
  heartbeat_analysis.md; node-CarPlay does the same). Dongle resets if it cannot
  write to the host for 4.5 s, or sees no heartbeat for 15 s.
- One extra keyframe request 2.5 s after the session's first IDR (it can be the
  phone's low-quality boot screen).

Checked, no change needed: media is 48 kHz stereo by default (decode_type 4,
11520-byte / 60 ms packets) -> pcm_conv bypass, bit-exact; 44.1 kHz only with
mediaSound=0. The dongle's ZLP bug (512-aligned transfers > 16 KB, e.g. album
art, never terminate) does not affect us: cp_usb reads 64 KB with a 200 ms
limit and splits by the length header.

MIB side: the stereo entertainment input MPL1 is held by io-media-nvidia (the
media engine; also plays BT A2DP, URL `BT@44100.16.2.SBC`), controlled by
/eso/bin/apps/media; nothing on the unit except NVIDIA's test tools opens MPL2.
MME accepts `file:`, `stream:` (fildes_streamer), `tmpfile:` URLs -> route B
(CarPlay music through the media engine, label 20 = ENT_MEDIA_MFP, as on
MHI2Q). luka-dev/mib2q-carplay-rgi (MHI2Q, same Harman naming:
mpl1_int_ent, mpl5_dio_ent, ann3_dio_ann) documents why: each source has its
own input and amp connection and becomes audible only with focus from
DSIAudioManagement; writing into another source's input lands ducked or
unrouted. Run 9 h07 records `pidin arg` and mmecli for route B.

Not useful for us: jilleb/mib1-toolbox (skins/dumps; says CarPlay impossible
natively on MIB1), M.I.B 3.8.0 (CarPlay app refuses MHIG), mib2-toolbox,
lvalen91/ocbm and f-io/LIVI (replace the dongle firmware; host would decode
AirPlay/HEVC), Veyron2K (old dongle firmware images, USB-stick flashing),
electric-monk/PyCarplay (2019), f-io/pi-carplay (gone, now LIVI).

### AutoKit APKs (2026-10-31, static analysis only, nothing executed)

AutoKit_2023.02.27.1452.apk: not packed, decompiled with jadx (1339 classes;
protocol in cn/manstep/phonemirrorBox/m/f.java, audio m/a.java, video m/b.java,
mic c/b/a/c.java). AutoKit_2025.03.19.1126.apk: 360 Jiagu packed (Java encrypted,
not unpacked); native libs identical except libtools 2.1 (adds amplifyPcmData,
mono2Stereo, checkSignature) and a bundled libusb (libconnection.so); UI adds
only settings/test mocks. The CCPA docs' 2025 decompilation covers the rest.

Same as ours: framing; Open 28 B (format 5, packet 49152, box version 2, phone
mode 2); BoxSettings keys mediaDelay/syncTime/androidAutoSizeW/H; video header
20 B; touch 14/15/16 with 0..10000 coordinates; key commands 100-106, 200-205,
300/301; keyframe = command 12 on "decoder 2 queues behind" (drop all, wait IDR)
and when the view is shown again; mic choice 0 -> UseCarMic 7 (1 -> 15, 2 -> 21);
dongle echoes 7; mic packets dt from INPUT_CONFIG, volume 0.0, audio_type 3;
StartRecordMic 1 / StopRecordMic 2 gate the mic. Audio players are bound to
(decode_type, audio_type) pairs.

Changed from it: Open is resent every 1 s until the dongle answers with its own
Open (max 10), and a late answer gets the whole setup again; charge_mode 0
(AutoKit and dongle default; only matters for a phone cabled to the dongle).

Not adopted: AppInfo 0xA0 (firmware has no handler) and USB encryption 0xF0
(only gates Android screen mirroring; a plaintext session on firmware 2025.02.25
is fully captured in the CCPA docs); heartbeat at t=0 (2023 AutoKit does it,
node-CarPlay and Carlink do not); touch word 3 orientation (AutoKit echoes the
video flags, node-CarPlay and Carlink send 0); host-side WebRTC AEC (the car's
sse_rec is echo-cancelled already); volume packets (AutoKit ducks its own
player; on the MIB the RCC ducks media for announcement labels).
Asset 8848 (2023) = RTL88x2 WiFi driver built for the CCPA kernel
3.14.52+g94d07bb, never uploaded (command 1012 only logged); removed in 2025.
AutoKit can push dongle firmware (*Update.img via SendFile, CMD_UPDATE 187) -
carplayd never sends such files.

AutoKit 2025 full code: not recoverable here. It is real Qihoo 360 Jiagu
(com.stub.StubApp, libjiagu*.so, native n0... methods = method-level VMP); the
1.2 MB classes.dex is the stub plus an encrypted payload that libjiagu decrypts in
memory. SafaSafari/jiagu_unpacker targets a different packer (Frezrik/Jiagu,
fixed AES key) - format check fails; 0xgf-18 unpacker's 360 path is "runtime dump,
device needed" (like frida-dexdump). No device, no KVM for an emulator. Manifest
diff 2023 -> 2025: new CarPlayService/BackgroundService, AdjustSizeActivity, AAOS
volume permission - Android-side features, no protocol hint.

### USB transport vs AutoKit (2023 jadx, 2025 from the CCPA docs' device dump)

AutoKit: VID 0x1314 (any PID, at most 3 interfaces), first interface with two
endpoints, bulk IN/OUT by direction, `claimInterface(force)`; no reset, no
SET_CONFIGURATION/SET_INTERFACE, no control transfers. Reads exact lengths
(16 B header, then payload) in 49152 B (2023) / 16384 B (2025) chunks without
timeout; writes header and payload as two transfers, 2000 ms (2023) / 4000 ms
(2025) timeout; a failed or short transfer counts as disconnected and it
re-detects. 2025 additions are host-side only: a libusb path (libconnection.so)
for head units without Android's UsbManager, and a debug record/replay of the
USB stream ("saveUsbData"). Other IDs it watches (0525:a4a5/a4a6, 1d6b:a4a5)
only change UI state.

Ours matches, except: one transfer per message (node-CarPlay and Carlink do the
same with the CCPA), 64 KB reads with stream reassembly, 1000 ms write timeout
(Carlink's value), SET_INTERFACE only for alt != 0. The interface choice used to
require class 0xFF; it now falls back to AutoKit's rule (any non-mass-storage
interface with bulk IN+OUT), covered by `make mock-tests` (MOCKUSB_IFCLASS=0).

## Run 9 results (2026-11-01) and run 10 changes

- Sound: test 1 (117/ANN1) and test 2 (ANN1 reopened 10x, 0 underruns: the run 8
  crash is gone) audible; test 3 (112/ANN2 melody) audible, the volume knob works
  and the radio comes back by itself. MPL2 does not exist ("nvaudio: TDM2 is not
  supported on this platform"), so tests 4-6 were silent although labels 20/21/16
  were granted. Music: ANN2 (mono) works today; stereo needs MPL1 = the media
  engine (route B). The resampler takes 5.4 % of one core for 44.1 -> 48 kHz stereo.
- Steering wheel (Golf 7, no scroll wheel; volume is on the left side): right
  arrow 36, left 37, up 38, OK 40, next track 46, previous 47 (KP_KEY 4 code).
  46/47 now send NEXT/PREV to the phone; holding them does not toggle CarPlay.
- MENU from CarPlay: the HMI switches the display itself. Our DMRCClient -sc 0
  at the same moment blocked that switch until we killed it after 4 s
  (DM_ACTIVE_CONTEXT 0 came right after the kill); the second time the HMI did
  not switch, our window was already closed and the display stayed on context
  250 = black. Then "hold >" did nothing because 250 was already active and the
  window was not reopened. Fixed: on a car key we wait up to 3 s for the HMI's
  own switch (fallback: our -sc), close the window only once it switched, reopen
  it if a switch back fails, and make sure it is open when 250 is (re)selected.
- Touch lag: KP_GESTURE events reached the hook in bursts (first event, ~2.5 s
  nothing, then the rest of the stroke at once). The hook logs on arrival, so
  the delay is in the HMI/RCC path or CPU starvation, not in carplayd. Run 10:
  touch on the car's own screen (baseline), demo at normal and at 3 lower
  priority (carplayd -P -3), top and pidin recorded.
- mmecli is an interactive curses client (no batch use); h07 timed out.

### Stereo music route (research 2026-11-01, firmware + results_1/etc, no car test yet)

MPL2 does not exist, so stereo = MPL1, which io-media-nvidia owns through its
permanent "mixer" graph (`-G mixer`). The media DB (/etc/db/mme_data.sql)
defines two players: control context `default` -> zone 1 -> output
`mixer:MIX_MP1_O` (USB/BT music, MPL1), and `context2` -> zone 2 ->
`mixer:MIX_MP2_O`; renderer /dev/io-media. The HMI's media app
(/eso/bin/apps/media) connects to both. io-media inputs: fildes_streamer (any
path, pipes: seek disabled), tmpfile_streamer (`tmpfile:` = a file read while
it is still written, made for live streams), wav_parser (PCM WAV). No MME
headers in the toolchain, but mmecli has debug info:
`mmecli [-c /dev/mme/<ctx>] <command> <args>` runs one command without the
curses UI (`-s file` = script, `-e` = events, `-v` verbose); `getmsid
<mountpath>`, `play_file <msid> <file>` -> mme_play_file(hdl, u64 msid, file),
plus play_set_zone / play_attach_output / zone_create / stop.
Plan: (1) car probe with mmecli: label 20 requested, a left/right WAV on
context2, else default; (2) carplayd writes CarPlay PCM as a growing WAV
(tmpfile:) and starts it through libmme (dlopen, signatures from mmecli).

### Stereo music: own io-media graph (implemented 2026-11-01, car test = run 10 S1/S2)

`mme_play_file` only plays files already in the media library (SQL lookup by
msid + filename), so the MME is not used. Instead carplayd runs its own
io-media graph, exactly as mme-generic builds one (iom_* wrappers, devctl):
create `/dev/io-media/graphs/trackplayer/mibcp_media_<pid>` (O_CREAT|O_EXCL,
then 0xC0040F00 = 1), attach output `mixer:MIX_MP1_O` type 1 (0x80080F20),
attach input = FIFO path `/tmp/mibcp_media_<pid>.wav`, seq 1 (0x80040F01),
play 0x0F06; stop 0x0F07, detach input 0x0F02, detach output 0x80040F21,
close = destroy. The input is a never-ending 48 kHz/16/2 WAV (data size
0xFFFFFFD0 = 6.2 h). target/iom.c, audio_out "iom:MIX_MP1_O"; carplayd -o
defaults: media iom:MIX_MP1_O (label 20), nav/alert nv:ANN1 (117),
call/siri nv:ANN2 (112).
Quality: 48 kHz stereo passes bit-exact (no conversion); 44.1 kHz is
converted once (pcm_conv). Playing starts with 200 ms queued; the level after
3 s is the reference; clock drift between phone and car is corrected by
dropping/repeating single frames (<= 208 ppm) when the 2 s average moves
80 ms away; gaps > 300 ms are filled with silence. Tests: make nv-test
(tests/iom_test.py: call order, header, bit-exact, no correction with equal
clocks, 3 % slow clock corrected without overflow). nvplay now feeds by the
clock (the run 9 melody's 20864 dropped frames were nvplay feeding 11 % fast).
Unknown until the car: whether io-media accepts a FIFO (fildes_streamer
"disabling seek"), and whether MIX_MP1_O takes a second graph next to the
HMI's. Fallbacks: tmpfile: streamer, MIX_MP2_O.

### Research round 3 (2026-11-01): ludwig-v firmware extract, abuharsky/jjtempey85 apps

- ludwig-v/wireless-carplay-dongle-reverse-engineering has the CCPA's own
  firmware extracted (A15W = CPC200-CCPA, 2025.02.25; repos kept in
  /home/kali/mib_research/repos). Its USB gadget is g_android_accessory,
  functions=accessory, VID 1314 PID 1521 (USBVID/USBPID in riddle.conf); the
  accessory interface is class FF / sub FF / proto 00 with 2 bulk endpoints,
  so cp_usb's first rule (class 0xFF) matches. Module option accZLP = the ZLP
  behaviour (our 64 KB reads are immune).
- BtAudio (stored on the dongle): 0 = audio over USB, 1 = Bluetooth A2DP; set
  by cmd 22/23. That unit had 1; we send 23 at every start (comment added).
- MediaQuality (stored): 0 = 44.1 kHz, 1 = 48 kHz. BoxSettings now sends
  "mediaSound":1 (plus mediaVol/navVol/callVol 1.0 like the CCPA host guide),
  so music always arrives at 48 kHz and passes our path bit-exact.
- NaviAudio: captures show CarPlay nav on its own audio_type 2 with defaults;
  CallQuality is parsed but ineffective (firmware bug) - not sent.
- abuharsky/carplay (original Android app), jjtempey85/Carlink (older Flutter
  Carlink), LIVI (build-only commit): nothing new; mic = 16 kHz mono, ducking
  via the volume field (the car's audio manager ducks for us).

### Calls and Siri: car mic to the dongle (implemented 2026-11-01, car test = run 10 CALL)

The dongle (UseCarMic, cmd 7) wants the car's mic as AudioData packets:
decode_type from its INPUT_CONFIG (CarPlay: 5 = 16 kHz mono; 3 = 8 kHz for
Android Auto calls), volume 0.0, audio_type 3, 20 ms each (640 bytes at
16 kHz); it does the echo cancelling and noise suppression (WebRTC AECM).
- src/cp_proto.c cp_build_mic, cp_session_send_mic.
- src/carplay_ctl.c: mic on for SIRI_START, PHONECALL_START and the dongle's
  StartRecordMic (cmd 1), off at their ends / StopRecordMic (2) / phone gone;
  INPUT_CONFIG sets the rate (restart when it changes); RCC label 113 (the
  car mic, run 7) is held meanwhile and asked again after a hook reconnect.
- target/mic_in.c: nvaudio SSE_REC (48 kHz, 6 ch; read as nvaudio_rec does:
  nvaudio_pcm_read(h, buf, one fragment, 15)), channel 0 (run 7: the voice
  at -39 dBFS, ch 1-5 silent), optional fixed gain (-G dB), pcm_conv to the
  dongle's rate, 20 ms packets. Never blocks the controller.
- carplayd -m SOURCE (own screen default nv:SSE_REC:0), -G dB.
- target/mictest: the same mic code into a WAV, optionally with a "caller"
  on an audio_out output at the same time (run 10: 112/ANN2 + 113/SSE_REC).
- Tests: test_proto (packet), test_ctl (13 mic checks), tests/mic_test.py
  (mock SSE_REC: channel, level, 16/8 kHz, packets, gain, caller in
  parallel), carplayd_test (fake Siri session in the dongle stream -> 102
  mic packets of 640 bytes out over USB).
Open until the car: whether 112 and 113 can be held together, the mic level
(gain), how much of the caller the mic picks up (echo for the dongle's AECM).

## Run 10 (2026-11-01): nothing ran as planned - causes and fixes (run 10b)

- Both demos skipped by dm_guard: "HMI not on screen (screenshot 4956 /
  8399 bytes)". The person stayed in the green GEM menu as told, and GEM
  compresses to 5-8 KB; the limit was 10 KB (black = 2.6 KB). Now 3.5 KB.
- Stereo: mkfifo /tmp/... "Function not implemented" - the MIB's /tmp holds
  no FIFOs. Now /fs/tmpfs, then /ramdisk (qnx4 RAM disks), then /tmp
  ($MIBCP_FIFO_DIR first). Label 20 itself worked: the radio stopped and the
  car showed source "AUX" (that is how the HMI presents label 20).
- A failed open was retried at every write (700 KB of log): now every 2 s,
  queued audio dropped meanwhile.
- mictest SIGSEGV at once: mic_in's thread had ~159 KB of locals
  (pcm_conv), more than a QNX thread's stack. Buffers on the heap; mic_in
  and audio_out threads now get an explicit 128 KB stack, so the PC tests
  run with the car's limit.
- Good news: AM_REQ 112 and AM_REQ 113 were granted together (call = voice
  output + car mic at the same time).
- top fails without a terminal ("Unable to enter cbreak mode"): CPU use now
  from two "pidin times" snapshots.
- Cue beeps (1-5 on ANN1/117) announce each test, so the GEM screen is not
  needed to follow the plan; longer waits before each test.

## Before every car trip: make car-rehearsal and make stack-check (2026-11-01)

Run 10 failed on things that differ between the PC and the MIB, all of which
QNX under QEMU shows too. Now checked before the car:
- `make car-rehearsal`: tools/mib/plan_hook.txt, unchanged, run by steprun on
  QNX 6.5 under QEMU with the card's own QNX binaries and scripts, from a
  card-like folder; /tmp -> /dev/shmem like the MIB (no FIFOs), QNX thread
  stacks, no terminal. Stand-ins only for car-only parts (tools/qemu/car/):
  hookctl (answers like the hook), /eso/bin/apps/DMRCClient (GEM-sized 5 KB
  screenshot), nvaudio_play, servicemgrmibhigh, and QNX builds of the mock
  libnvaudio (SSE_REC mic), libnvomx, libKD/EGL/GLESv2.
  tests/rehearsal_check.py fails on: steps not finished, skipped demos,
  crashes, missing programs/commands, tools needing a terminal, floods
  (> 100 KB output), a missing/short mic recording. Expected in QEMU only:
  the io-media steps (io-media-nvidia needs the Tegra; tried: it starts with
  the unit's libraries but its built-in DVD module needs NVIDIA's nvmm).
  tools/qemu/qnxrun.sh gained -b (SDK program by name), -m (file at an exact
  path), usr/sbin on the mkifs path.
- `make stack-check`: -fstack-usage of every car-side source; fails above
  16 KB per frame (largest now 8 KB: hookctl main).

## More before the dongle (2026-11-01)

- Steering wheel: KEY_MFW_HOOK 53 answers a ringing CarPlay call / hangs up a
  running one (if the HMI opens its phone screen, CarPlay comes back);
  PTT_ON 50 held (the car's long press) = SiriButtonDown (5), release = Up
  (6); a short press stays the car's own voice control.
- Music failover: carplayd -o media = "iom:MIX_MP1_O|nv:ANN2": if io-media
  takes no audio (graph refused, or < 64 KB taken before a 3 s stall) the
  stream switches to ANN2 mono for good and the controller moves media from
  label 20 to 112 (cpc_set_label). Music is never silent.
- io-media tmpfile: protocol (tmpfile_streamer.so): URL "tmpfile:PATH", data
  in PATH, PATH.tmp starts with "tmpfile\0"; at the data's end the reader
  checks byte 7 of PATH.tmp every 100 ms (0 = still being written, else the
  end). The data file only grows (690 MB/h for music), so not used for
  streaming; the FIFO stays, with the failover above.
- iomplay: one absolute-path file through our graph, every step's errno
  logged; car test S1 (file: graph + mixer) vs S2 (FIFO stream) separates
  "io-media plays our graph" from "streaming works".

## Run 12 (2026-11-02) and the fixes for run 13

- All steps ran (cue beeps worked; GEM's screen does not come back once
  left - run 13 waits for OK on the steering wheel before each test, with a
  printed list RUN13.txt on the card).
- Demo: MENU and hold > worked many times. The HMI never switches away from
  our context itself on MENU; carplayd's 3 s fallback does (once the first
  DMRCClient -sc 0 hung 4 s; CarPlay stayed visible). Touch: no 2.5 s bursts;
  at carplayd's inherited priority 13 touch events still came in clumps, at
  10 (-P -3) as smoothly as on the car's own radio screen. carplayd used a
  whole core (pidin times: 30 s CPU in 30 s). Defaults now: main/video 10,
  USB reader 12, audio and mic threads 15 (HMI threads: 10-11, some 13-16;
  io-media audio 17).
- S1 (iomplay, a WAV file through our graph): create ok, attach_output
  mixer:MIX_MP1_O ok (id 1), attach_input ok, play ok - heard. Our io-media
  graph plays on the car's stereo path.
- S2 (FIFO): io-media/aoi "filedes streamer sniff: lseek() failed (29)",
  "trackplayer: Couldn't find a parser for '/fs/tmpfs/mibcp_nvplay_*.wav'":
  the parser is chosen by sniffing and seeking back. Fix: target/pcmfs.c, a
  resource manager at /dev/mibcp/<name>_<pid>.wav: regular file of size
  0x7FFFFFF0, the first 64 KB kept (header + sniff), later data in a 512 KB
  ring, reads past the data deferred until it arrives (unblock and close
  handled), the writer at most 64 KB (~0.33 s) ahead of the reader. Tested
  on QNX under QEMU with a client reading like fildes_streamer (make
  pcmfs-qemu): open64, fstat64, sniff, lseek64 0, streaming with
  timer_timeout, pause, EOF on close. Found there: SETIOV evaluates its
  arguments twice (iov[parts++] skipped entries) and _RESMGR_FLAG_SELF is
  needed for opens from the same process.
- Call: 112 + 113 together, 12.6 s recorded, played back with 0 drops; the
  caller tune came back through the mic at ~-55 dBFS (for the dongle's
  AEC); the person did not know when to speak (run 13: speak at once).
- Keys confirmed: phone 53, voice 50.
- carplayd: a missed wakeup in audio_out's loop could hang the exit (running
  checked under the lock before every wait now); -X music.wav: the demo
  phone plays music as the dongle sends it (MEDIA_START + 48 kHz stereo);
  MIBCP_FAKE_HOOK=1 (QEMU rehearsal only - no TCP there: io-pkt's
  cache_init fails on QEMU's virt board) answers the audio requests itself.

## Run 13 (2026-11-02): screens fine, stereo stream "does not exist"

- Instruction screens, demo, touch, MENU/hold, call: fine. The car mic at
  -32 dBFS while counting (peaks 9000): a good level, no gain needed. The
  "chord" heard while counting was the call test's caller tune (by design).
- Music (demo) and the stream test: io-media "trackplayer: Unable to open
  /dev/mibcp/x.wav does not exist" -> EIO on ATTACH_INPUT; the demo fell back
  to ANN2 mono as designed. Cause: GEM -> test.sh starts everything with
  "on -f mmx", so our root is /net/mmx.mibhigh.net (the doubled
  /net/mmx.mibhigh.net/net/mmx.mibhigh.net/... working directory), and a
  resource manager's name is registered below its root. Proven on QNX in
  QEMU: served from chroot /proc/boot, /dev/mibcp/x is only visible as
  /proc/boot/dev/mibcp/x. Fix: pcmfs_global_path() = realpath("/") + path
  (getcwd after chdir("/") does not show the root); audio_out tries that,
  the plain path, /net/mmx.mibhigh.net+path and /net/mmx+path in turn.
- tools/qemu/car/fake_iomedia.c: io-media's graph devctls for QEMU, opens
  inputs as fildes_streamer does (ENOENT -> "does not exist", sniff + lseek
  back), reads at real-time pace; also serves below an extra root (QNET's
  /net/<node> alias). The rehearsal now runs with it: the demo's music and
  the stream test play through it, and step02 plays from below the root
  /proc/boot (nvplay MIBCP_TEST_CHROOT) - run 13's failure is reproduced
  without the fix and passes with it.

## Run 14 (2026-11-02): call/touch fine, the stream silent - io-media's reader

- Call (mic -22 dBFS, clear), touch, MENU/hold, next/prev, the instruction
  screens: fine. Demo 19.5 fps, decoder feed->output 412 ms avg, carplayd
  88 % of one core, 372 of 3000 AUs dropped by the AU queue.
- Music: io-media now opened our stream (run-13 fix) and accepted PLAY, then
  read nothing more ("took nothing for 3 s"); the demo fell back to ANN2.
- Cause, from io-media-nvidia (not stripped, Ghidra headless decompile):
  the trackplayer's WAV player is CDemuxWav on CFileDirectory ->
  CNvFileHandleQnx. Configure() opens the URL ITSELF (CParser::SetFile, a
  second open besides fildes_streamer's sniff), searches "RIFF" (16 K),
  "WAVE", "fmt " (format 1 or 0xFFFE), "data", then reads 4 KB blocks
  (block align x 1024) through a 32 KB cache. CNvFileHandleQnx::Read refills
  the cache with ONE read() (optionally under timer_timeout) and a refill that
  returns less than 32 KB sets EOF (0x8000001F). pcmfs answered every read at
  once with what it had (often < 32 KB): EOF after the first block. A file on
  the SD card always returns full reads (run 12 played). Size() uses a 32-bit
  signed stat size.
- Fix: pcmfs answers a read only when ALL its bytes are there (up to half the
  ring); the writer may run ahead to the furthest waiting read. WAV data size
  = 0x7FFFFFF0 - 44 (matches the reported size; 3.1 h, then a new graph).
  pcmfs_report() prints opens, read sizes, waits and the first 40 reads at
  every close: the evidence of how the real io-media reads.
- fake_iomedia's player now does exactly what CDemuxWav/CNvFileHandleQnx do
  (own open, tag search, 32 KB single-read refills, short = end); the
  rehearsal judges its log (zz_fake_iomedia). With the run-14 binaries the
  rehearsal now fails as the car did (0 bytes played).
- Music has no mono fallback any more (owner): a graph that does not play is
  set up again every 2 s.

### The audio chain after our stream (Ghidra, io-media-nvidia)

- mixer:MIX_MP1_O is the car's own "defaultoutput" (etc/db/mme_data.sql):
  USB/SD music takes the same path.
- CNvAudioTDM::SrcAndQueueMPL (mixer -> the DSP's MPL channel):
  CNvPcm::ConfigureDownmix only when the input has 3+ channels (stereo passes
  as stereo); CNvPcm::ConfigureSampleRateConvert only when the input rate
  differs from the MPL channel's (nvaudio_pcm_info at CMPL::Init; the
  DSP's channels run at 48 kHz: ANN1/ANN2/SSE_REC report 48000), or in ASRC
  mode. The rate and channel layout go to the DSP with nvaudio_create_metadata.
  So 48 kHz stereo 16-bit (dongle mediaSound:1) reaches the DSP unchanged;
  balance/fader/EQ/speakers are the car's (owner's car: tweeter in each
  A-pillar, front door woofers, rear doors woofer + tweeter).
- MakeMono / Downmix exist for codecs (mono MP3, AC3/DTS 5.1), not for PCM
  stereo.

### Video, touch, night (run 15 preparation)

- libnvomx has no OMX_UseEGLImage (no EGLImage strings), libGLESv2 has
  GL_OES_EGL_image but nothing can fill one from OMX: the YUV upload stays.
  The win is not to block the decoder: carplayd's display thread (-V 1,
  default) gets a copy of each frame, draws the newest, skips older ones and
  opens/closes the window at once (before: only when the decoder asked for
  input). Stats: upload+draw and swap ms, decoder->screen ms. Instruction
  screens keep the old path (-V 0).
- The HMI's touch drag events come every ~42 ms (run 14 hook log, 638
  drags): ~24 Hz is the touchscreen's rate; smoothness = drawing speed.
- MENU: the HMI never switched by itself (runs 12-14) -> carplayd -w ms
  (run 15: 1000 instead of 3000).
- Night: DSIGeneralVehicleStates (attr 16 ATTR_DISPLAYDAYNIGHTDESIGN,
  updateDisplayDayNightDesign(boolean night, int validity); also 1
  illumination, 5 dipped headlight, 7 car moving). The hook's Spies.Vehicle
  reports VS_NIGHT/VS_ILLUMINATION/VS_HEADLIGHT/VS_MOVING and replays the last
  VS_NIGHT to late clients; carplayd sends dongle commands 16/17 (night
  on/off) when the phone connects and on every change. Checked in the unit's
  own J9 (hook-j9).

## The dongle on the laptop (2026-11-03)

CPC200-CCPA "A15W", firmware 2026.07.31.1733 (MFD 2025-10-15), BT/WiFi name
AutoKit-xxxx, owner's iPhone, Kali VM (VMware passthrough). Recordings in
../../private/dongle_tests/capN (cpcapture; the owner's data, not in git).

- VMware: libusb_reset_device makes the dongle re-enumerate and VMware may
  hand it to the host: cpcapture -n (no reset). Without a host talking to it
  the dongle restarts every ~30 s (USB re-enumeration); dongle_tests/run_cap.sh
  waits for it and retries. During a session: 0 USB errors in all runs.
- Video: H.264 High, 800x480, only when the screen changes; ONE keyframe per
  session (at the connection). Command 12 (request keyframe) is answered with
  an IDR in 150-250 ms; command 26 does nothing. So carplayd's keyframe
  request when CarPlay is shown is essential.
- Music: decode type 4 = 48 kHz stereo 16 bit, real stereo, about -10 dBFS.
  Pause: MEDIA_STOP, then ~1.5 s of the phone's fade-out, then OUTPUT_STOP ->
  the controller now keeps the channel for that tail (CPC_TAIL_GAP_MS 300,
  CPC_TAIL_MAX_MS 3000); before, the fade-out was cut (1.56 s dropped).
- Siri with our mic packets (cpcapture -m -S): SiriButtonDown/Up -> SIRI_START,
  INPUT_CONFIG decode 5 (16 kHz), StartRecordMic window 6.9 s = 343 packets of
  20 ms sent; Siri answered "7:40" (audio_5_1.pcm, continuous, no dropouts).
- Touch (0..10000 scaled from 800x480): taps and drags land exactly. Knob
  111/112 moves the focus; select = 104 then 105 (104 alone does nothing).
  Media keys 203/204/205 work; MediaData (0x2a) brings Spotify song name,
  artist, album, duration, play position every ~0.5 s and the cover (JPEG,
  76 KB).
- Night/day: the dongle's DayNightMode defaults to 2 (force night, commands
  16/17 ignored); BoxSettings now sends "DayNightMode":0. Even then (second
  session, CarPlay Appearance "Automatic") "day" did not turn CarPlay light
  on this firmware/iOS: open. CarPlay stays in its dark theme.
- tests/replay_real.py (make replay-real): a recorded session through
  carplayd in the car's mode (-o 250, the HMI's audio answers): PLUGGED, real
  video, keyframe request, real music bit-exact, 0 dropped. Passes for the
  music, Siri and pause/next/previous sessions.
- Navigation (cap11, Google Maps/Waze + Spotify): audio_type 2, decode 4 (48 kHz
  "stereo", L = R within -43 dB: mono voice). Per prompt: TBT_START (first
  only) + OUTPUT_START, VOLUME(media 0.2 over 0.5 s) + NAVI_START, ~0.1 s
  after the last speech VOLUME(media 1.0) + NAVI_STOP, ~2 s of silence,
  NAVI_COMPLETE + OUTPUT_STOP. The phone does NOT lower the music itself:
  it asks the head unit (VOLUME messages, ignored by us so far; the car's
  RCC ducking under label 117 is what run 15 checks). Switching an output
  off empties its queue, so the nav channel now stays CPC_NAV_TAIL_MS
  (500) after NAVI_STOP/COMPLETE; the media fade-out gap is 1 s (WiFi).
- Phone call (cap12): INCOMING_CALL, MEDIA_STOP + OUTPUT_STOP, ALERT_START
  (ringtone, 48 kHz on type 1), answered -> PHONECALL_START, ALERT_STOP,
  INPUT_CONFIG 5 (16 kHz), 29 s of call (caller's voice 16 kHz mono, our mic
  file heard by the caller: 1474 packets), PHONECALL_STOP, music resumes
  0.4 s later by itself.
- tests/replay_ctl.c (make replay-real): the sessions through the controller
  with the music (or, without music, the call/Siri voice) as the clock; every
  label released as often as requested, no music lost. Passes for cap2-4,
  cap11 (navigation), cap12 (call).

## Run 15 (2026-11-03): night signal fine, the stream's STOP hung

- Night: DSIGeneralVehicleStates attr 16 works in the car: VS_NIGHT 1/0 on
  every light switch change (7 changes recorded); at boot VS_NIGHT 1,
  VS_HEADLIGHT 0 2, VS_MOVING 0 2 (validity 2). The hook replays VS_NIGHT.
- Display thread: decoder->screen 12 ms, upload+draw 9.8 ms, swap 2 ms; the
  decoder itself gives 18.5 fps on the demo (feed->output 419 ms, CPU 85 %):
  the demo (testsrc, every frame changes) is heavier than CarPlay.
  MENU -> car screen after 1 s (-w 1000) fine, hold > fine.
- Test 1: the beeps WERE heard through io-media (the run-14 fix works), but
  nvplay hung at the end and was killed after 45 s. Cause: iom_close sent
  STOP while io-media's player waited for its next 32 KB (pcmfs answers only
  complete reads) and io-media's STOP waits for the player: STOP never
  returned; the killed program left the graph holding mixer:MIX_MP1_O, so
  test 2's music got EIO on every attach_output (no music).
  Fix: pcmfs_finish() (EOF to waiting reads) before STOP; STOP/detach/close
  limited to 2 s (TimerTimeout); on attach_output EIO, leftover mibcp_*
  graphs are removed (iom_remove_stale) and the output attached again.
  fake_iomedia's STOP now waits for its player and an output stays taken
  until detached/closed (EIO for others): with the run-15 nvplay the
  rehearsal hangs as the car did, the fixed one plays twice in a row.
- Left beeps "quiet", right "louder": the file had 440 Hz left / 880 Hz
  right at -25 dBFS (equal levels; the ear hears 880 Hz louder at low
  level). stereo_lr.wav is now 1 kHz on both sides at -12 dBFS.
- The owner left before h32/h90 (no slog/hook end log this time).

## Run 16 preparation (2026-11-04)

- Test 3 = first real CarPlay. Rehearsed by replaying the owner's recorded
  dongle session (../../private/dongle_tests/cap3: music + Siri) through
  tests/mockusbdi.c built for QNX as libusbdi.so.2: PLUGGED, music through
  (fake) io-media, mic on for Siri, 252 mic packets and a keyframe request
  sent to the "dongle"; usbprobe lists it.
- The rehearsal found a race in pcmfs: a waiting read is answered by the
  writer's thread, which updated ocb->offset after MsgReplyv; io-media's
  sniff (4 KB, lseek 0, header) could lose the lseek -> "not a WAV", EIO.
  The MIB has 2 cores; QEMU now runs -smp 2 (the race showed 1 in 40 there,
  never on 1 core). Offset now updated before the reply.

## Run 16 (2026-11-04): stream and music fixed, CarPlay: endpoint numbering

- Test 1: nvplay played all 600000 frames, STOP clean, AM_STOP 20. The car's
  io-media read 64 KB per read() (not 32 KB): fake_iomedia now reads 64 KB.
- Test 2: music through io-media, nav beeps over it, 20.5 fps, CPU 92 %.
- Test 3: usbprobe saw the dongle (1314:1521, iface 0 class ff/f0/00) before
  and after. carplayd: "cfg 1 iface 0 alt 0 class 0xff eps 2" then "RESULT
  FAIL no vendor bulk interface", every retry for 5 minutes. The MIB's
  libusbdi returns the DEFAULT CONTROL endpoint at index 0 (usbprobe: ep 0x00
  attr 00) and the interface's endpoints at 1..bNumEndpoints; carplayd read
  0..n-1 (control + OUT 0x01), never IN 0x81. Fixed: 0..n, bulk only (also
  usbprobe). tests/mockusbdi.c now numbers like the car: the old loop fails
  carplayd-test with exactly the car's message. The car's media screen said
  something about the USB device (not logged): the dongle is not a device
  it knows; harmless.
- carplayd -R file keeps the first 6 MB from the dongle (run 17: copied to
  the card) for tests/replay_ctl and replay_real.
- Keys (owner, 2026-11-04): holding > (36) ALWAYS shows CarPlay (never hides
  it): after MENU, from any HMI context, while a switch to the car is still
  pending, and when the display says ours but our picture is not up (switched
  again). Held while shown: a fresh keyframe; held right after MENU: CarPlay
  stays (no switch). Holding < (37): the car's screen. Other held keys keep
  their own job (before: any key held toggled - a lagging screen state could
  hide CarPlay instead). tests/test_ctl.c test_ctl_hold_always.

## Run 17 (2026-11-04): the same failure - the run-16 diagnosis was wrong

- carplayd: 74 x "cfg 1 iface 0 alt 0 class 0xff eps 2" + "RESULT FAIL no
  vendor bulk interface"; usbprobe (0..n) listed ep 0x00 (attr 00, maxpkt 0)
  and 0x01 OUT, nothing for 2. So it is not an index at all.
- The car's libusbdi.so.2 (both firmware copies, Ghidra):
  usbd_endpoint_descriptor(dev, cfg, iface, alt, endpoint) walks the
  interface node's endpoint children (usbd_parse_descriptors type 5) and
  returns the one whose bEndpointAddress == endpoint. The interface lists a
  synthetic control endpoint (address 0) first. Bulk IN is only found with
  0x81. Fix: walk the children with usbd_parse_descriptors(); fallback ask
  0x01..0x0F and 0x81..0x8F.
- Also checked there (no further problem): usbd_open_pipe takes a device
  (1) or endpoint (5) descriptor, the pipe's async flag is the endpoint
  address (bulk = asynchronous, the callback comes; control 0 = synchronous,
  no callback); usbd_io refuses async I/O (EBADF) without the connection's
  event thread, which usbd_connect starts when funcs are given (ours are);
  usbd_setup_bulk translates the buffer with usbd_mphys (usbd_alloc memory,
  ours is); timeouts in ms.
- tests/mockusbdi.c: descriptor tree + usbd_interface_descriptor /
  usbd_endpoint_descriptor copied from the car's code, the real dongle's
  addresses (0x01/0x81), the library's EINVAL/EBADF rules. The run-16 and
  run-17 cp_usb.c both fail carplayd-test there with the car's message.

## Run 18 audit (2026-11-04): what run 18 depends on, verified how

Car-proven (ran in the car): KD/EGL/GLES + shader compiler, libnvomx decode
(demo, type-2 streams), libnvaudio ANN1/ANN2/SSE_REC, io-media (run 16),
DMRCClient, the hook (touch, keys, AM, DM, night), usbd_connect/attach and
the configuration/interface descriptors (runs 16/17).

Decompiled this time (car's libusbdi.so.2, all 155 functions; devb-umass and
devnp-ecmplus.so as the reference for how the MIB's own drivers use it):
- usbd_endpoint_descriptor: by ADDRESS (the bug of runs 16/17) - fixed.
- eventloop: a completed URB (event 3) stores length (+0x50) and status
  (+0x3c) and calls the URB's callback (urb, pipe, handle) - as we assume.
- usbd_urb_status returns those two; usbd_alloc = DMA memchunk (usbd_mphys
  in usbd_setup_bulk); usbd_alloc_urb(NULL) = a fresh URB; usbd_reset_pipe =
  CLEAR_FEATURE(HALT); usbd_close_pipe refuses (EBUSY) while I/O is pending
  -> cp_usb_close aborts the pipes first.
- The MIB's drivers: bulk IN flags 5 (DIR_IN|SHORT_XFER_OK), OUT 2 (DIR_OUT);
  devb-umass uses usbd_io timeouts of 4000 ms with callbacks, devnp-ecmplus
  USBD_TIME_INFINITY. carplayd now: OUT 2, reads with 1000 ms, and a timed-out
  read reported as TIMEOUT or ABORTED is "no data" (io-usb itself is not in
  the firmware dump; with "aborted" the old code restarted the session every
  10 reads - tested with MOCKUSB_TIMEOUT_ABORTED).
Not decompilable: io-usb (the USB server). Covered by the above, the logs of
run 18 (-R raw data, usbprobe) and the picture/keyframe log.

Video: the real CarPlay stream (laptop recordings) is High 3.1 with
pic_order_cnt_type 0 and max_num_reorder_frames 0; everything the car decoded
so far was type 2. h264wp changes it (PPS + every P slice, as intended) and
ffmpeg decodes all 311 frames of three recordings pixel-identical. Since the
first frames before the screen switch are dropped, carplayd now asks for a
keyframe every 400 ms until a picture is on screen (max 15) - a decoder that
holds frames would otherwise keep a still CarPlay screen black; mockomx
MOCKOMX_HOLD=4 tests it. h03_decoder measures the car's decoder on the real
stream (paced, latency) next to U10.

## Run 18 (2026-11-04): real CarPlay works

The owner used Waze, Spotify and YouTube; touch, music (215 s, stereo, 0
gaps), navigation voice fine. Two problems (photo: blocky/grey picture after
swiping CarPlay's home pages):
- USB reads with a 1000 ms timeout: the raw dump (-R) misses two 16-byte
  message headers exactly where a read timed out while data arrived; 37
  framing errors/resyncs, each loses a video frame -> the decoder shows
  corrupt references until the next keyframe. Fix: reads with
  USBD_TIME_INFINITY (as devnp-ecmplus), ended by usbd_abort_pipe on quit
  or device removal (cp_usb_cancel). mockusbdi MOCKUSB_LOSS reproduces it:
  3927 framing errors with the old reads, 0 with the new.
- The decoder holds frames of the real stream (pic_order_cnt_type 0):
  h03 497 ms feed->output vs 61 ms for type 2; 9 keyframe requests before the
  first picture. Fix: h264wp rewrites the SPS to type 2 and drops
  pic_order_cnt_lsb from every slice (valid: only I/P reference frames, no
  reordering); 718 frames of 5 recordings decode pixel-identical in ffmpeg
  (-err_detect explode). carplayd -Z 1 (default), omxdec -z, h264wp_file -p.
- Video queue 12 -> 32 (overflowed during swipes while frames were held);
  framing errors logged rate-limited.
Run 19 measures h03 with -z and repeats real CarPlay.
Rehearsal gap found while preparing run 19: the recorded sessions hold one
keyframe, played before the screen is visible, so carplayd's video path never
ran in the rehearsal or replay-real ("fed 0"). mockusbdi MOCKUSB_KEYFRAME=1
now answers command 12 like the dongle (the recording's first IDR message,
sent at a message boundary); the rehearsal requires a picture on screen, the
POC 2 rewrite and no framing errors. Rehearsal (QNX, 2 cores): fed 232,
shown 216, 232 slices to type 2, 0 errors.

## Zero-copy video (prepared for run 19, h04)

libnvomx (Ghidra, all 372 functions): OMX_UseEGLImage on the decoder's output
port works through the generic NvxComponent path (FUN_000168b4 -> 000165d4):
the header has no pBuffer, pPlatformPrivate -> 1; the image's surface comes
from libEGL's client-API table (NvEglRegClientApi(3) <-> NvxEglInit,
FUN_00013744 = image -> NvRm surface). The output path (FUN_00021c18) then
blits each picture into it with NvDdk2dBlit (2D engine, YUV -> RGB) instead
of NvRmMemRead/memcpy into our buffer; nFilledLen is not set there. Today's
path costs three CPU copies of 576 KB per frame (decoder -> our buffer ->
display thread -> glTexSubImage2D). vidplay -E (zero-copy) and -O
(off-screen pbuffer, display untouched) measure both on the real stream;
PIXELS lines compare the picture. Mocks: mockomx UseEGLImage, mockgfx keeps
texture content (shared state found via dlsym: QNX binds a library's own
calls locally).

## The MirrorLink tile in the main MENU (investigation 2026-11-04)

All from the owner's S1054 lsd.jxe + skin viewhandler.zip (765 views) +
/eso/hmi/lsd/res/statemachines.res (33 arrays, decoded exactly):
- The tile is ListItemMirrorLink (widget 67392) in MenuDesktopFlowlist
  (Mdf106A0). Enabled = output 6 of CommonScript
  ...MenuDesktopFlowlistFeatFlags = model datapool boolean 23875.
- 23875 is only toggled by MainActivity internal transition 1873, trigger
  HMI event 3344 = the "Mirrorlink" item of Testmode -> HMI debug
  (TestmodeHmiDebugViewHandler, widget 98273). Not persisted: false after
  every start (what the owner saw).
- Pressing the tile sends HMI event 3435 -> MainActivity internal
  transition 919, whose action is EMPTY: on S1054 the press does nothing
  (no MirrorLink views exist in any skin, only two popups; the MirrorLink
  ASL/DSI is not involved).
- MirrorLinkPersistence._mirrorlinkActive (ASL property 3548) is the
  MirrorLink app's own on/off setting, not the tile.
Safe reuse: the hook sets 23875 = true through the datapool event queue
(DatapoolEventDispatcher.createAndSubmitDatapoolUpdateEvent, processed on
the HMI thread; RAM only) and listens to the tile's widget controller
(WidgetController.addOutEventFiredListener, "buttonReleased") to tell
carplayd "show CarPlay". Nothing is written to the unit; without the hook
the tile is hidden again.

## Run 19 additions (2026-11-04)

- Tile implemented (java/src/mibcp/Tile.java, hook setting tile=1): tested in
  HookTest and in the unit's own J9 with the real lsd.jxe interfaces
  (J9Smoke); carplayd: "EV ML_TILE" -> bring_up() (same path as hold >).
- Right knob (KEY_DDS 16): KP_ENCODER 1 16 +-n -> 112/111 (max 8 per event),
  KP_KEY 1 16 press/release -> 104/105, only while CarPlay shows. The
  direction (+ = clockwise?) and whether the HMI behind also reacts (radio
  station) are checked in run 19 (sheet item i).
- Touch: the car reports drag moves every ~40 ms (run 18 hook log, p10 38,
  p90 54). Bridge sockets without Nagle (Java setTcpNoDelay, carplayd
  TCP_NODELAY); carplayd stats print drag step timing (bunched < 8 ms,
  late > 120 ms) to see any remaining hold-back.
- Memory: pidin info before/during CarPlay and pidin -p carplayd mem (unit:
  1024 MB, 327 MB free in run 2; systracker warns below 65 MB).
- CarPlay step 8 minutes (sheet items a-j).

## Run 19 (2026-11-04) and run 20 preparation

Car: MENU tile works (4 presses, CarPlay on screen ~100 ms after), steering
keys, touch (drag steps 44 ms apart, 0 bunched, 1 late), no framing errors.
h04 zero-copy on the REAL driver: EGL buffers return len 0 flags 0x10, the
same picture (PIXELS within 1-3), 26.3 vs 22.6 fps shown, 373 vs 449 ms, CPU
25.5 vs 29.2 s for 495 frames. h03: the real stream needs ~1.4 cores in the
decoder and reaches only ~26 fps even with POC type 2 (418 vs 498 ms): the
latency is the decoder's throughput at this bitrate, not frame holding.
Memory: 318 MB free before, 278 MB during CarPlay; carplayd data 36 MB.
CRASH: carplayd SIGSEGV in memcpy (ldqnx memcpy+0x64, ip 0x105b140) in tid 22,
an NVIDIA library thread (SEM wait, 0x2eea7xxx), 214 s into CarPlay, ~0.5 s
after a tap; run 18 the same (tid 20, 283 s) - unnoticed then. The knob
"stopped" because carplayd was gone (187 steps sent before). The unit's
dumper keeps carplayd.N.core.gz in /mnt/ota/system/core (flash): run 20 copies
them (h05, read only); uninstall removes them once identical on the card.
Run 20: carplayd draws zero-copy (display thread owns GL, makes the images on
request, gives a buffer back only after drawing it, zc_quiesce before the
decoder takes buffers back; refused -> copy path), logged per 15 s and with
picture checks every ~900 frames.

## Run 20 (results_21, 2026-11-04): the crash explained, zero-copy never ran

Car: CarPlay worked; a few broken frames at the start (queue-drops 32-192,
copy path); MENU tile, keys, touch fine; knob: every turn reached carplayd
and went to the dongle (108 steps, commands 111/112 = CtrlKnobLeft/Right,
CPC200 docs); Siri listened ~8 s and never answered; carplayd crashed again
after 215 s (the same SIGSEGV, memcpy+0x64).
- Core (carplayd.core.gz, parsed by hand: QNX notes, 25 threads): tid 22
  memcpy(0x01eb0020, 0x02840000, 384000 = 800x480) with the source unmapped;
  return addresses -> libnvrm NvRmMemReadStrided <- NvRmSurfaceRead <-
  libnvmm_video FUN_000255d8 (the decoder's copy of each plane).
- `pidin mem` at 60 s: 2745 /dev/mem mappings in carplayd from 0x28000000
  up to 0x4fcd0000 - 908 x 392 KB + 1814 x 108 KB = one Y (832x480) and two
  chroma (448x240) planes per frame shown so far. libnvomx FUN_00024e28
  (Ghidra; called by FUN_000251d4 from the output path FUN_00021c18 when the
  buffer is NOT an EGL image): NvRmMemMap of each plane, memcpy rows into
  our buffer, NO NvRmMemUnmap. ~600 KB of address space per frame, ~9 MB/s:
  the 2 GB space runs out after ~3.5 min - runs 18/19/20 all crashed so.
  The EGL image branch (FUN_00025804: NvDdk2dSurfaceCreate/Blit/Destroy)
  maps nothing. (NvRmMemReadStrided also has a bug in its strided branch -
  munmap of base + stride*rows - but nothing here calls it strided.)
- Zero-copy was refused at once: "eglCreateImageKHR(texture 0, 176x144)
  failed 0x300c". carplayd's window is closed until the phone is there, the
  display thread had NO current context, glGenTextures gave 0. The mock GL
  made textures without a context, so neither the PC tests nor the
  rehearsal saw it; the "(zero-copy)" on the PIXELS lines was the wish, not
  the path (fixed).
Fixes (run 22): mockgfx now acts like the driver (context per thread,
texture 0 / EGL_BAD_PARAMETER without one, no surfaceless contexts,
MOCKGFX_NO_PBUFFER); vp_open makes a 16x16 pbuffer with the window's config
and vp_hide keeps the context current on it; without a pbuffer the images
wait (g_out_use returns 1: normal buffers this time, asked again at the
800x480 port setup - omxdec g_out_egl tells which buffers the port has).
mockomx MOCKOMX_LEAK_KB leaks per copied frame like libnvomx; carplayd logs
its address space (DCMD_PROC_MAPINFO) every stats line and stops cleanly
(screen back to the car) if it grows by 1.1 GB. Siri: every audio command
named and timed (ctl lines end with @seconds), mic packets counted per
period, -K dir records the mic as sent and the phone's Siri/call audio;
"audio in:" lines account every format (in / played / dropped why).
Siri in run 20: the drops (2.4 s) fit music still arriving after media was
released; the HMI's AM_STOP 113 (car mic) came 3.8 s into Siri - to be seen
in the run-22 recordings.

## Run 22 (results_22, 2026-11-04): stable, but upside down; Siri muted; music after MEDIA

- 484 s, no crash: zero-copy used from the start (pbuffer while hidden),
  3366 pictures, address space flat (+35 MB, 60 MB), decoder->screen ~10 ms,
  feed->output 229 ms avg, process CPU 32 %.
- Picture upside down (photo): NvDdk2dBlit writes the EGL image bottom-up
  (GL convention). vs_rgb_src reads v flipped. The PIXELS/picture checks read
  the middle row - the same either way up - now a row a quarter from the top;
  mockgfx stores EGL images bottom-up and follows the shader's "0.5 +/- pos.y"
  (a build with the old shader fails mock-tests: zc_p.txt differs).
- Siri: the phone sent 24 s of Siri voice (decode 5), 21 s dropped "not
  audible". The voice key (KP_KEY 4 50, from the press) also starts the car's
  own voice control: AM_START 112 + 113 at 137.2 s (ours came later and only
  got FADEDIN), then the car's dialog ended and the HMI stopped 113/112 for
  everyone (AM_STOP; no reference counting). The mic recording (-K) shows the
  speech at -31..-33 dBFS - Siri heard. Fix: a label the car stops while a
  Siri/call stream or the mic still uses it is asked for again after 300 ms
  (at most 5 times; never media/nav - the MEDIA key taking 20 is the
  person's choice). test_ctl replays the run-22 order.
- MEDIA key (437 s): the car's own media connection 21 (the iPhone's
  Bluetooth audio: a2dp_player graph on MIX_MP1_O). Back to CarPlay: the
  audio manager gave us 20 (AM_STOP 21, AM_START 20), but our graph got EIO
  on MIX_MP1_O for 8 s+ (the a2dp_player kept it). Now after 2 failures while
  enabled: every io-media graph logged, the a2dp_player graphs STOPPED (not
  removed). IOM_MOCK_A2DP stand-in + carplayd_test.
- "mkdir: /tmp/mcp_voice: Function not implemented": the MIB's /tmp holds no
  folders (QEMU's does) -> -K /tmp, files mcp_mic_*/mcp_voice_*.
- Knob: 1 press, many turns, all forwarded.
Cluster preparation (run 23, read only): BoxSettings "DashboardInfo":5
(now-playing + route guidance; laptop capture 2026-11-04: MediaData subtype
1 now-playing JSON - Spotify, title, artist, album, duration, play time - and
subtype 3 cover JPEG; no route was running). carplayd logs subtype 1/100/200
("phone media/call/route:"). Hook Cluster.java walks ServiceManager
(de.vw.mib.asl.internal.bap).serviceManager.bapDispatcher
.theBAPLogicalControlUnits (mqbab or mqbab2 AudioSD/NavSD/Telephone) into
the hook log ("CLUSTER" lines), 90 s after start and once during CarPlay
(hookctl CLUSTER_PROBE); checked against the real classes in J9Smoke.
AudioSD CurrentStationInfo (mqbab): source 3 (AUX) ->
setStationInfoNoInformationAvailable; media sources -> title/artist/album
(getCurrentTitle..., ASL); a status is sent as the HMI does it:
dequeueBAPEntity() -> fill -> setCurrentStationInfo() (context.sendUpdate).

## Rides 1-2 (car_results/rides, 2026-11-04)

- Both starts confirmed, no carplayd restarts; phone connected 5-11 s after
  carplayd started, picture 2-4 s later.
- Cluster: ActiveSource 16 "CarPlay" + CurrentStationInfo -> the owner saw
  title/artist on the cluster's audio page; ~25 track changes followed.
- iPhone updated to iOS 27 (MDOSVersion 24B119; laptop test was 23H30): no
  MediaData subtype 200 (route) and no 100 (call state) at all in the car,
  though DashboardInfo 5 is sent - iOS 27 + dongle firmware 2026.07.31 pass
  no route guidance. To confirm on the laptop with iOS 27.
- Siri "too quiet": voice channel (112/ANN2), separate car volume; now
  -g siri=6 by default (own screen), soft limit above -2 dBFS, levels logged
  per period ("audio siri: level ...").
- PHONE pressed without a call: nothing (expected without keys.takeover and
  without the car's own BT phone). The call itself played complete (161280
  frames, 0 dropped).
- "Frames missing" on the call screen: no queue drop during the call; 3
  decoder-behind flushes earlier. Now logged with time ("video: decoder
  behind ...").
- Ride logs had no times (no date on that PATH): t+SECONDS now.

## Ride mode (built 2026-11-04 after run 23)

CarPlay at every start while the SD card with mibcarplay/ride/on is in.
- lsd.sh (make_hook_files.py): armed (one-shot GEM test) keeps priority;
  else with mibcp/ride + ride_ok.sh: ride_fails is read (missing = 0, not a
  digit = paused), >= 2 -> stock start ("ride mode paused"); otherwise
  count+1 is written first (6 s limit, else stock), /tmp/mibcp_ride, the hook
  on the boot class path, ride_ok.sh in the background. Tested on QNX ksh
  (hook-qnx): every ride case + all old cases unchanged.
- Hook: Activator in ride mode waits (120 s) for the card's ride switch and
  hook.properties, reads them FIRST (log forced to /tmp), then starts; no
  switch -> idle. 30 s after start (90 until 2026-11-07) it writes /tmp/mibcp_hmi_up (card or not).
- ride_ok.sh (on the unit): HMI up -> ride_fails 0; then, only with the
  card's switch, exec ksh card/ride/supervisor.sh.
- supervisor.sh (card): drive folder rides/ride_NNNN (keeps 30), boot.txt,
  carplayd + hookctl copied to RAM, waits for the hook, carplayd -o 250
  -w 1000 -s 60 -k <keys.takeover> + ride.conf args, restarted at most 5x,
  hook log copied each minute, log.touch=0 keeps it small. Rehearsal zz_ride
  runs it on QNX.
- GEM: Ride: install (install.sh MCP_RIDE=1), Ride: off, status shows ride
  state/count; uninstall removes ride files and the card switch.
- Keys.java (keys.takeover, default 0): DSIKeyPanelProvider.dispatcher ->
  confirmed/unconfirmedListeners.attribute2listeners (TreeMap -> HashSet per
  attribute); the HMI's (de.vw.mib*) listeners in ATTR_KEY (1) are put
  behind a Filter, swapped from our spy's touch/proximity callback (the
  dispatch thread, another attribute's set). While carplayd says KEYS 1,
  4:50 voice, 4:53 PHONE, 1:1 MEDIA (press + own release) do not reach the
  HMI; carplayd (-k 1): voice press = Siri, MEDIA / PHONE without a call =
  CarPlay screen. The owner client gone -> keys back. Tested in the unit's
  J9 against the real DSIKeyPanelDispatcher.
- Cluster: song + ActiveSource as type 16 "CarPlay" (cluster.source; the
  HMI's last ActiveSource copied, put back at CL_CLEAR); navWatch logs the
  NavSD readers when the car's own route state changes and each minute of a
  route (read only).

## Run 23 (results_23, 2026-11-04): Siri works, picture fine, cluster song accepted

- 605 s, no crash, zero-copy all the time, address space flat (61-62 MB).
  Heavy content (Google Maps / lyrics animation): the phone sent 16167
  frames in 600 s (27/s; run 22: 7/s, 2.3 vs 0.6 Mbit/s) -> decoder ~95 % of
  one core, 17.6 fps shown, feed->output 421 ms. The decoder's limit, content
  driven; the owner saw a fine screen.
- Siri: the car's voice control again took 113/112 after ~1.3 s; both asked
  again at once (ctl "label ... asked again (1)"), Siri audible after 0.4 s:
  119040 of 125760 Siri frames played. Mic -32.7 dBFS.
- Cluster: BAP units on this car are the mqbab generation (AudioSD, NavSD,
  Telephone, MFL). CL_SONG reached de.vw.mib.bap.mqbab.audiosd.functions
  .CurrentStationInfo; setCurrentStationInfo -> true on every change, false
  on the 20 s repeats (unchanged entity, the HMI's own dedupe). What the
  cluster showed: owner to confirm.
- Song bug: Spotify sends many new tracks without MediaSongName - the title
  is in MediaLyrics with the new MediaArtistName; "Listening on iPhone"
  passes as an artist. The old title stayed. Fixed: cl_song_update (cltext),
  test_proto replays the run-23 messages.
- NavSD stages = u1.dataPool.bapStages.values[n]; idle readers: RG state
  0, navigation status 0, NaviDomainAvailable 1, compass 90, distances 0,
  time -1, lane guidance setup true. No phone route data arrived (no
  "phone route" lines) although a nav prompt played.
- Not done this run: knob, call, MEDIA/Bluetooth, day/night switch.

## Run 23 cluster test: the song on the audio page; nav entries read

- src/cltext.c: JSON string/number fields of the phone's MediaData, UTF-8 ->
  printable ASCII for the cluster (Bulgarian official transliteration +
  Russian/Ukrainian letters, accents dropped, quotes/dashes mapped, emoji
  dropped). "бул. „Александър Малинов“" -> bul. "Aleksandar Malinov".
- carplayd keeps title/artist/album (Latin) and sends the hook
  "CL_SONG title|artist|album" while the phone is connected and media is
  audible (label 20 ours), again every 20 s, "CL_CLEAR" 3 s after it stops.
- Hook Cluster.song: finds, in the AudioSD unit's objects, the stage that has
  dequeueBAPEntity() + setCurrentStationInfo(x) (mqbab or mqbab2), fills the
  status as the HMI does for USB/BT music (primary = title, pi_Type 72,
  pi_Id 0; secondary = artist, si_Type 73; tertiary = album, ti_Type 74;
  quaternary "" type 0) and sends it. Cleared = all empty, types 0 (as for
  AUX). Checked on the real status classes of both generations in J9Smoke.
  Open: whether the cluster draws lines while the source is AUX, and whether
  the HMI resends its own "no information" (the 20 s repeat covers it).
- NavSD needs 732 (RG state), 733 (nav status), 741 (distance to next
  maneuver + unit + bargraph), 744 (turn-to street, sign post), 749/750
  (distance/time to destination), 751 (maneuver list: main element,
  direction, side streets, z-level; 32->15, 33->16 mapped by the HMI), 1584
  (distance unit). Most are ASL lists - written through the ASL list API,
  not ASLDatapool.setInteger. Run 23 logs every generated stage reader
  (getX()) of AudioSD/NavSD/Telephone twice during CarPlay (~2 and ~5 min,
  Google Maps guiding) to learn the formats before anything is written.

## Route data from the owner's phone (laptop capture cap_nav1, 2026-11-04)

DashboardInfo 5 took effect at once (no dongle-side cache problem). Google
Maps (standing still): NaviStatus 0/2/1, NaviAPPName "Google Maps",
NaviDestinationName, NaviTimeToDestination 240 s, NaviDistanceToDestination
1300 m, NaviRoadName in Cyrillic (UTF-8; whether the cluster can draw it is
open), NaviManeuverType 11 then 1 with NaviTurnAngle 2 / NaviTurnSide 1 /
NaviOrderType 6 (+ an undocumented NaviOrderTypeNew 2), NaviStatus 0 at the
end. No NaviRemainDistance ticks (not moving). Waze: nothing at all - it does
not hand route guidance to the car. Apple Maps not used by the owner.
Spotify now-playing (title, artist, album, duration, lyrics line) as before.

## Instrument cluster (decompiled 2026-11-04, S1054 lsd.jxe)

The unit talks to the cluster with BAP (de.vw.mib.bap.mqbab.*), one logical
control unit per cluster page; each BAP function reads ASL properties/lists
(AbstractBAPDataPool.observeAslPropertiesAndLists) and the C++ side sends it on
CAN. The cluster's pages are its own (trip data etc.); the unit fills:
- AudioSD (audio page): ActiveSource / ActiveSourceName / CurrentStationInfo
  (four lines: title, artist, album, folder) from ASL property 8 (current
  audio source: 3 AUX, 6 BT, 7 iPod, 8 USB ...) and ASL list 58 (index 5
  title, 1 artist). For AUX (CarPlay music today, label 20) the lines are sent
  EMPTY (setStationInfoNoInformationAvailable) and the name "" -> the cluster
  shows only AUX.
- NavSD (navigation page): ManeuverDescriptor (ASL 751: main element,
  direction, z-level, side streets), DistanceToNextManeuver (741, unit 1584,
  bargraph), TurnToInfo (744 street/signpost), RGStatus (732 route guidance
  state, 733 nav status), DistanceToDestination, TimeToDestination,
  LaneGuidance.
- Telephone (phone page): CallState, CallInfo, ... from the car's BT phone.
The dongle (lvalen91 CPC200-CCPA docs, firmware-verified): BoxSettings
"DashboardInfo" bitmask (default 1): bit0 NowPlaying (title/artist/album/
cover via MediaData 0x2A), bit2 RouteGuidance -> MediaData subtype 200
NaviJSON (NaviManeuverType 0-53, NaviRemainDistance, NaviRoadName,
NaviRoundaboutExit, NaviDistanceToDestination, NaviTimeToDestination,
NaviStatus); CallStatus (subtype 100: state, name, number) always. Engines are
cached in /etc/RiddleBoxData/AIEIPIEREngines.datastore after the first
connection since boot. Our captures (DashboardInfo default) have no NaviJSON.
Plan: laptop test DashboardInfo=5; then the hook writes CarPlay's maneuvers
into the NavSD ASL properties while the car's own guidance is off (RAM only,
the car's BAP/CAN code sends them); audio text needs AudioSD to see a media
source (property 8) or an AUX override - second step.

## iOS 27 sends no route data (laptop capture cap_ios27b, 2026-11-05)

Same dongle and firmware (2026.07.31.1733OHY), same BoxSettings
("DashboardInfo":5) as cap_nav1. The iPhone 14 Pro on iOS 27 (24B119): Google Maps
navigating on the CarPlay screen for ~5 minutes (video shows the turn card
"towards bul. Aleksandar Malinov", navigation voice on audio stream 2), but
**0 MediaData subtype 200** (cap_nav1, iOS 26 23H30: 11). Matches rides 1-2.
So the cluster turn arrows cannot come from the dongle with iOS 27 + this
firmware; nothing on our side asks for it differently. (Firmware update is
excluded by the owner's rule.) cap_ios27 (first try): the route and call never
reached CarPlay (home screen only) - not usable.

## USB error message with the card out (owner, 2026-11-05)

Card out = no carplayd = nobody talks to the dongle; it restarts every ~30 s
(re-enumerates, seen on the laptop too) and the car shows a USB error each
time. With the card in (ride mode) carplayd holds the session: rides 1-2 had
no dongle restarts. Advice: keep the card in. A unit-side keep-alive would
need a program on the unit's flash (breaks "card out = stock").
Follow-up the same day (owner saw claims online that iOS 27 sends turns):
online, iOS 27 route guidance is reported working for cars with factory
CarPlay (iAP2 directly, e.g. luka-dev/mib2q-carplay-rgi), while
lvalen91/CPC200-CCPA_resources issue #3 (2026-10-31) reports exactly ours:
CCPA fw 2026.07.31.1733, iOS 27 (24A446), DashboardInfo 5, no subtype 200.
Laptop tests: cap_ios27_d7 ("DashboardInfo":7, laptop-only build) and
cap_ios27_pair2 (7 + iPhone "Forget This Car" and re-paired) - Google Maps
navigating on the CarPlay screen for minutes, 0 NaviJSON both times. (With 7
the dongle also sends 0x18 hicar link, 0x23/0x24 BT MAC, 0xa3 blob, 0x25/0x26
empty, and CallStatus 0.) A route started on the iPhone alone (Google Maps
not opened on the CarPlay screen) never reaches CarPlay (cap_ios27, cap_ios27_pair).

## Hold mode and keys on (2026-11-05)

- Laptop: no host -> the dongle re-enumerated 11 times in 150 s (~10 s);
  heartbeats only (no Open/settings) -> it stayed on 150 s, sent nothing,
  the phone did not connect; a normal session right after: phone connected.
- `carplayd -Q [-t s]`: heartbeats every 2 s only (no display/audio/hook).
  supervisor.sh runs it after MAX_RESTARTS+1 ends ("dongle kept quiet
  (hold)"); HOLD_ARGS in ride.conf. Tests: carplayd_test (only 0xaa sent),
  rehearsal zz_ride (hold under the supervisor).
- Owner: keys.takeover=1 in hook.properties (voice = Siri, PHONE/MEDIA =
  CarPlay while the phone is connected). Rehearsal zz_ride now checks -k 1.

## CPU per thread in the drive logs (2026-11-05)

- Run 23 pidin times (times_c1/c2, 60 s): carplayd 35.8 s, devg-nvrm 6.4 s,
  everything else small; the unit ~46 % busy (2 cores). Per thread unknown.
- target/cpustat.c: `stats: cpu: process N % of one core, unit N % of C cores
  busy | video N %, usb N %, ...` every stats period (ride: 60 s). QNX:
  DCMD_PROC_TIDSTATUS sutime + pthread_getname_np; unit load from procnto's
  idle threads (cores = idle threads; QEMU's virt board has 1). Our threads
  are named (main, video, usb, hook, stats, audio <stream>, audio setup, mic,
  pcmfs); library threads show as "tid N (prio P)". Read outside c_mx.

## Rear camera (2026-11-05)

- S1054 ASLDisplayManagementTarget.declareDisplayContexts: context 0 = HMI
  (16), 1 = HMI + map (19), 2 = HMI + AMI video (27), **3 = HMI + rear view
  camera (17)**, 17 = HMI + MirrorLink (56), the rest map/TV/browser variants.
  Ride 1: 250 -> 3 (2.2 s, stopped) -> 0: the HMI closed the camera to its own
  screen, CarPlay stayed away until the tile. Music kept playing (pcm counters);
  the car's own parking "entertainment lowering" (Off/Low/Medium/High,
  dsiSoundUpdateLoweringEntertainment) acts on our MIX_MP1_O music as on its own.
- carplay_ctl: CPC_CTX_CAMERA 3. switch_to(own) while the camera is on is
  deferred (auto show at phone connect, MEDIA/PHONE/hold/tile, call return);
  our switch that lands after the camera opened -> -sc 3 at once; camera closed
  to 0 with CarPlay shown before or asked for -> CarPlay 500 ms later; closed
  to another context -> CarPlay stays away; return_ctx is never 3.
  test_ctl_camera (fails 8 checks without the rule).

## Faster start, native music, start on, MENU wait, drive summary (2026-11-06)

- supervisor: starts carplayd at once when /tmp/mibcp_boot says the hook is
  used (stock start -> only `carplayd -Q`); carplayd `-e 5000`: the first
  screen switch waits for the hook + 5 s (the HMI's start-up switches over);
  a phone that disconnects never causes a switch unless we are on screen.
  The hook not answering in 180 s -> carplayd stopped, hold.
- carplay_ctl: AM_STOP of the media label while the phone plays -> PAUSE after
  1.5 s (the car switched source); AM_PAUSE -> PAUSE after 5 s, label kept,
  PLAY on AM_START/FADEDIN (interruption, e.g. TA - not yet seen in a car log);
  next/prev to the phone only while its music plays or its screen shows.
- Start on (ride.conf START_ON=last|phone|car; carplayd -j, -J ride/last_screen
  written on the person's own switches only, not camera/phone gone).
- MENU_WAIT_MS 500 (was 1000; -w). Dongle temperature (BoxSettings cpuTemp) in
  the stats; ride_N/alive = seconds; the launcher's Status summarises the drive.

## Drives 4-7 (2026-11-06): black screen after the faster start

The faster start (carplayd before the HMI) set up the window and the OMX
decoder while the HMI was starting. Every such drive logged `event: ERROR
0x80001000 InsufficientResources (data 2)` and `timeout waiting for command
0/2`: the decoder never reached Executing (drive 5: video in 4670, shown 0).
Drive 3 (HMI already up when carplayd started) reached `executing:` as
always. Drives 6/7 were under 90 s, so they were not confirmed (unconfirmed
count 1 at drive 7's start); Install resets it.
Fix: carplayd -e waits for the hook + settle before the window/decoder set-up
(the dongle and the phone still connect early); a decoder that does not start
ends carplayd with exit 4, and the supervisor starts it again 5 s later.
Test: carplayd_test "early start" (MOCKOMX_BUSY_FILE refuses Idle like the car).

## The tile's text and icon (research 2026-11-07, not built)

- Text: "MirrorLink" is an ordinary entry of the skin's language tables
  (Resources/skinN/i18n/*.res, en_GB line ~477; the same word in every
  language). Loaded into RAM by de.vw.mib.datapool.internal.I18nLanguageImpl
  (I18nTableDecoder); reloaded on a language change.
- Icon: widgets ask de.vw.mib.skin.internal.SkinImagePoolImpl.getImage(id):
  IMAGE_CACHE[id] (Image = day + night ScaleImage) built from
  SCALE_IMAGE_DATA (mif id per image id) -> CachingImageManager -> native
  ImageSPI.loadImageFromSkin(skin, mifId) from images.mif. A ScaleImage can
  instead carry a file identifier: ImageSPIImpl.loadImageFromSkin(skin, name)
  = loadImageFromFile(VW_RESOURCE_PATH_PREFIX + skin + PREFIX_2 + name), and
  ImageSPIImpl.loadImageFromFile(path, 1, null) decodes a PNG from any path
  (the radio-logo/cover path). Native image calls remember the render thread
  (image_save_threadid): call them only through the HMI's own thread
  (ViewEventDispatcher.invoke, as Tile.java does).
- Possible RAM-only change by the hook: (1) log the tile widget's text id and
  image ids/sizes (read-only car step); (2) replace the one language-table
  string, re-applied on a language change; (3) put an Image for our PNG (one
  decode, ~50 KB) into IMAGE_CACHE for the tile's image ids (day/night, maybe
  pressed/focused). Nothing written to flash; a card-out start is stock.
- Not: editing images.mif / i18n files on flash (what skin tools do): a
  flash write to the HMI's resources, not reversible by taking the card out.
- Icon art: Apple's CarPlay logo is a trademark - an own neutral icon for the
  public release.
- Tile picture: images.mif #1922 = image id 1135 (day and night the same,
  no pressed variant), "Icons/General/Main_Menu/Mirror_Link_NC", 196x200 RGBA.
  images.mif records: [width][height][bytes/pixel][zlib length] + zlib data;
  skinN/mapping.txt names every image id -> mif index -> source file.
  Chosen replacement (owner, 2026-11-07): "phone + apps" in the tiles' silver
  style, tools/mib/hook/tile.png.

## The tile's picture and caption: built (2026-11-07, TileLook.java)

hook.properties tile.look=1 (launcher Phone_Settings "MENU tile"), tile.text
(follows the Phones setting), picture hook/tile_196x200.rgba (raw RGBA from
tools/mib/hook/tile.png). Every few seconds (2 s for 3 min, then 10 s):
- caption: skin ServiceManager.i18nGuiUpdater (I18nDatapoolUpdaterImpl) ->
  currentLanguage: "MirrorLink" replaced in the string pool (rawI18nTable[1]),
  loaded literals and arrays; then every registered I18nListener.updateI18n()
  on the HMI thread (what a language change does). A new language: again.
- picture: only once widgets ServiceManager.imageManager is the HMI's
  CachingImageManager (the hook must never be the first to touch an HMI class:
  in the J9 test our early Class.forName ran its static set-up before the
  HMI's services -> the class failed for good = no pictures). Tile's mif index
  from skinN/mapping.txt ("/Main_Menu/Mirror_Link_NC/": skin1 1922, skin2 1935,
  skin3 1923, all 196x200x4 - checked against images.mif). On the HMI thread,
  holding skinImageCache: the original out only with reference count 1 (the
  cache's own rule), then BufferImage(key ^ "mcpTI", allocateDirect copy,
  format 7, 196, 200) put under calculateHashCode(skin, 0, mif) and referenced
  once more (never evicted). Its own id: the GPU atlas finds pictures by id.
- dropping a picture calls ImageSPI.releaseImage = ByteBuffer.dispose(), an
  empty method for allocateDirect buffers (Buffer.dispose, lsd.jxe) - the HMI's
  own missing-image placeholder takes the same path.
- undo() at hook stop: text and picture back.
Tests: J9Smoke "tile look" (unit's J9 + REAL lsd.jxe language, cache,
BufferImage, hash classes; only logger/config/thread/SPI services are ours),
make tile-check (the unit's real mapping.txt + images.mif of all 3 skins).
Car: hook.log "TILE text: ..." / "TILE picture: ..." lines.

## Drives 8-13 (2026-11-10): tile picture yes, caption no; frames skipped

Logs: `../../private/car_results/rides_2026-11-10/`. CarPlay picture every drive (the
deferred decoder setup works), calls in and out fine (CallName arrives:
caller name on the cluster is possible), rear camera, MENU tile press.

- **Tile picture**: placed every drive ("TILE picture: ours in place", 1-4 s
  after the hook started). **Caption: no "TILE text" line at all**: keepText
  read `de.vw.mib.skin.internal.ServiceManager.i18nGuiUpdater`, which stays
  null on the car - the car's bundles.properties starts **LscTNG**
  (`de.vw.mib.lsctng.internal.Activator`), not the skin bundle; LscTNG's
  ServiceManager holds the same `I18nDatapoolUpdaterImpl` (GuiLscListener
  calls its languageChanged). The J9 test had filled the skin field itself.
  Fix: LscTNG first, skin as fallback, a note if neither is there; J9Smoke
  sets the LscTNG field and checks the skin one is empty; `tile-check`
  checks the car's bundles.properties starts the bundle TileLook reads.
  "MirrorLink" is in en_GB/de_DE .res as its own string (default.res has
  "Mirror link"/"Mirrorlink", not matched).
- **Frames skipped** (owner: "pixels/frames missing from time to time"):
  `decoder behind - 32 frames dropped` 2-5 times a drive, at moments the
  unit is busy: the first 1-2 minutes (unit 77-85 % busy) and a route
  starting (dongle command 506, process 88 %). The decoder's own threads
  (tid 19/23, inherited prio 10, 35-60 % of a core) took nothing for ~1 s;
  the 32-frame queue overflowed -> a skipped second + keyframe wait. No AU
  ever exceeded the 307200-byte input buffer (0 "exceeds" lines).
  Fix: queue 96 frames (~3 s) with an 8 MB limit, keyframe-sized slots freed
  after use; the drop line says how long the decoder took nothing; stats
  show "video queue most N of 96". carplayd_test: MOCKOMX_STALL_FILE pauses
  the mock decoder - 2 s caught up without a drop (57 queued), 7 s drops.
- Drives 7, 9, 10: power-ons under 1 minute without the dongle (unlocking /
  door): each counts as an unconfirmed start; 9 + 10 paused ride mode
  ("2 failed starts"), the owner installed again.
- **Cluster: "loading audio source" instead of the song** (owner, drives
  11-13). Two causes found:
  1. S1054 `ActiveSource.lastReportedData()` is `aconst_null; areturn` - it
     never gives anything. Cluster.source therefore never had the HMI's
     ActiveSource: every drive logged "CLUSTER source: nothing to put back",
     and our type-16 source went out with empty reference/list fields. The
     value the cluster got last lives in the stage's context = the unit's
     data pool (AbstractBAPDataPool, the only BAPStageContext):
     `context.dataPool.get(functionId()).getLastValidValue()`; sendUpdate
     compares against it (equalTo -> false, nothing sent). Cluster.lastSent
     reads it; the HMI's own source is kept and put back again, and the log
     says what the HMI had ("the HMI had type T reference R list state L").
  2. Ours went out once a drive (source) / every 20 s (song); the HMI's
     stages send theirs whenever its media state changes (song -> false/true
     pattern in hook.log). Hook "mibcp-clkeep": every 2 s while CarPlay music
     plays, Cluster.keep puts the source back if the data pool has another
     type and re-sends the song (sent only if it differs - the HMI's own
     dedupe). carplayd leaving without CL_CLEAR (crash) -> Bridge
     CLIENT_GONE -> the HMI's own back.
  PC stand-ins now copy the car (lastReportedData null, data pool, dedupe);
  J9Smoke checks the data-pool names and getLastValidValue on the real classes.

## Short power-ons, caller on the cluster, Status, tile name (2026-11-10)

- **Short power-ons** (drives 9/10 paused ride mode): the hook spies on
  DSIPowerManagement (attr 1 power state, 4 clamps; `spy.power=1`). A change
  from on into OFF/STANDBY/STANDBY_RESTRICTED/STANDBY_PWR_SAVE (0/2/4/9) =
  the car switching the unit off normally -> Activator.markUp("switch-off")
  writes /tmp/mibcp_hmi_up at once (else "up" after 30 s); ride_ok.sh resets
  ride_fails and logs "start confirmed (switch-off)". The first report only
  sets the state (a door wake may start in standby); a crash sends nothing,
  so real failures still count. PM_STATE / PM_CLAMP lines in hook.log.
  Limit: without the SD card the hook stays idle (no power spy) - short
  power-ons then still count.
- **Caller on the cluster**: carplayd reads MediaData 100 (cltext
  cl_call_update / cl_call_state: phone 1 -> ringing, then active once the
  call audio plays; 2/3 -> dialing; 4 -> active; 0 -> end) and sends
  `CL_CALL state|name|number` (change + every 10 s) / `CL_CALL_END`. Hook
  Cluster.call: Telephone unit (mqbab) CallStateStage.setCallstate
  (callState0, callType0 1) + CallInfoStage.setCallInfo (pbName0,
  telNumber0, category0 0), filled from the data pool's last values; the
  HMI's own put back at the end / CLIENT_GONE; the 2 s keeper re-sends
  (deduped). `cluster.call=1`. Untested in the car: whether the cluster's
  phone page shows a call while the car's own phone is not connected.
- **Status**: the last drive shows picture skips ("decoder behind" lines),
  the highest processor load (stats cpu: unit % / CarPlay % of one core)
  and calls on the dashboard.
- **MENU tile name**: Phone_Settings long / short (CarPlay) / two lines
  (`tile.text=CarPlay\nAndroid Auto`, Java properties -> a line break; try).
  `tile.style` + the Phones setting give tile.text. The launcher writes
  setting lines with `print -r` (ksh; printf is not on the unit, ksh's echo
  turns \n into a line break).

## Drives 14-15 (2026-11-12): the tile did nothing after a start from standby

- Drive 14: started on; the iPhone was not found by the dongle (1003
  scanning, 1005 DeviceNotFound); 5 tile presses logged ("no CarPlay phone yet").
- Drive 15: PM_STATE 9 (power-save standby) at the start, 0/9 back and forth,
  ON (1) only at 51 s. The iPhone connected at 11 s, video arrived all drive,
  but from 0.1 s on the hook logged no KP_KEY / KP_ENCODER / ML_TILE (every
  other drive: 10-50), and DM had no initial context (ctx -1). The owner
  pressed the tile several times: nothing.
- Cause (decompiled de.esolutions.fw.dsi.base.AbstractProvider): on a lost
  connection the provider unregisters its OSGi service and the dispatcher,
  on reconnect registers them again; the HMI's clients subscribe again, our
  spies (one setNotification at the start) did not.
- Fix: Again.java - every spy remembered; a REGISTERED event of its service
  or PM standby -> on: setNotification again at +2/+10/+30 s, Keys.rewrap
  (new HMI listener wrapped, a second copy of a wrapped one removed). Logged:
  "DSI gone/again ...", "PM the car switches the unit on from standby",
  "REFRESH (...): KeyPanel n ... | keys ...". HookTest: service again ->
  subscribed again in ~2 s, listener not registered twice; Power rules.
  Not yet seen in the car: whether the services really came again (the log
  lines will show it).

## Drives 16-29 (2026-11-15, logs: car_results/rides_2026-11-15)

Owner's reports and what the logs showed:

- **Not starting until Install again**: drives 18/19, 22, 26/27 lasted under
  a minute, no `alive`, no hook log; the HMI was up in all of them (hook
  answered at 12-17 s). Drives 23/24/25/29 show the pattern: the car
  unlocked wakes the unit in power-save standby (PM_STATE 9), without the
  ignition it goes 9 -> 0 and powers off. Only on -> down counted as a
  switch-off, so each wake was a failed start; two paused ride mode. Fix:
  any change into a down state counts; a start whose first state is down
  counts as good 10 s on ("standby start"); ride_ok.sh checks every 1 s; the
  supervisor copies the hook log at 15/30/45/60 s.
- **USB error while paused**: a paused start ran nothing (stock lsd.sh path).
  lsd.sh now starts `ride_ok.sh hold` there: the supervisor's stock path keeps
  the dongle quiet (carplayd -Q). Nothing in the HMI. The unit's 2026-11-12
  patched lsd.sh is kept as known/lsd.sh.patched.prev-2026-11-12.
- **Radio on AM**: RADIO (KP_KEY 1 15) pressed while CarPlay was shown ->
  entertainment source 12 -> 13 (drives 21, 25; all 4 presses). The HMI's
  radio screen is still its current screen behind our window, so RADIO = next
  band.
- **Language French, then Russian** (drive 20, hook 410 s / 471 s, TILE text
  shows fr_FR then ru_RU): CarPlay on screen the whole time (ctx 250 from 6.8
  s), no key/knob event, touches 4 -> 14 in those minutes. The hidden HMI
  screen (MENU, CarPlay opened by the tile) got the touches: MENU -> Setup ->
  Language. Run h51's "the HMI behind did NOT react" was a different screen.
  Same mechanism as the "messed up radio stations" (presets behind CarPlay).
- Fix (Keys.java): the Filter is now on the key, encoder and gesture sets
  (attrs 1, 2, 13); while the display's active context is carplayd's own
  (DM_ACTIVE_CONTEXT, Keys.context) and carplayd has a phone (`KEYS <owned>
  <ctx> <phone>`), the HMI gets no touch (whole touches, press to release),
  no right knob 1:16 and no RADIO 1:15 (`keys.screen`, `keys.screen.touch`).
  carplayd still sees them; RADIO -> "the HMI did not switch" -> car screen
  after MENU_WAIT_MS. Independent of keys.takeover. The dispatcher iterates
  copies (ListenerMap.iterate), so wrapping from our spy's callbacks is safe;
  Again's re-wrap now runs there too (Keys.rewrapSoon), not on its thread.
- **Freezes, "previous song" picture, frame drops, blocks**: "decoder behind -
  96 frames dropped" up to 732 times a drive (29); the phone sent ~30/s
  (Waze), the decoder showed ~22/s with both cores at 96-99 %, the queue grew
  to 96 (3+ s late), then dropped and waited for a keyframe. Delay avg ~470 ms
  in map drives vs 54-85 ms in drive 20. Fix: carplayd -F (dongle Open fps;
  ARMadb-driver passes it as `AppleCarPlay --fps`; CustomFrameRate 0/20-60,
  the iPhone treats it as a ceiling, no effect on Android Auto), ride.conf
  VIDEO_FPS=20 (launcher: 20/25/30); queue max 1.5 s of pictures; stats
  `picture rate asked N/s | freezes N (... avg, max)`. The decoder keeps -f 30.
- Waze's turn box (owner photo): the phone draws it; the car can't remove it.
- Audio clean in every drive (0 fell behind); no carplayd crash or restart.

## Drives 30-59 (2026-12-09, logs: car_results/rides_2026-12-09)

- Every start confirmed (short unlock wakes: "standby start" / "switch-off"),
  no pauses; language stayed en_GB; the hidden HMI got no touch/knob/RADIO
  (hook "did not get: touch events 158 ..."). AM once (drive 36) = RADIO
  pressed on the car's own radio screen (stock behaviour).
- Decoder drops down from up to 732 to 0-8 per drive (20/s asked), freezes
  ~140 ms each; delay median 76 ms, p90 375 ms.
- **No reconnect, ever**: drive 59 - Wi-Fi lost 201.9 s (1010), phone gone
  231.6 s, phone back on the dongle's Wi-Fi 269.2 s (1009), no session; tile
  pressed 3 times. In all 29 logs with "phone gone" CarPlay never came back;
  after 1005 (not found at start) never either. We sent StartAutoConnect
  (1002) only once at the start. Carlink restarts its whole init (Open,
  setup, 1002) 2 s after Unplugged. Now cp_session does the same
  (CP_RESTART_MS), and after 1005 sends 1002 again every 15 s while no phone;
  the MENU tile without a phone sends 1002 at once. Logged as "dongle: the
  phone went: the dongle set up again ..." and in stats ("dongle set up
  again N, scans N").
- **Stale areas** (owner: parts of an earlier screen stay): no framing error,
  no decoder event, no oversized picture in any log. CarPlay sends keyframes
  only on request, so a damaged area lasts until the screen changes. carplayd
  -I / ride.conf VIDEO_REFRESH_S=10: a keyframe request every 10 s while
  CarPlay is shown (Carlink uses 30 s; 2 s before with no visible effect).
  Not for Android Auto (resets its screen).
