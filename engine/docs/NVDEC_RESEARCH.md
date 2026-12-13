# Picture speed research (2026-11-10)

Question: can the picture get smoother (more fps) or faster (less delay)?
Sources: the unit's own S1054 firmware (`unit_appimg/app.img`, MMX boot
images in `build/fw`), Ghidra 11.0 headless decompilation + radare2
(`build/nvdec_re/`: `bin/` the libraries, `out/*.c` every function,
`DecompAll.java` the script), the dongle research repos, our car logs
(`car_results/results_*`, `rides_2026-11-10`).

## 1. Dongle "VideoBitRate": not usable

- Not settable from the head unit: the dongle program that handles our USB
  messages (`ARMadb-driver`, unpacked copy in lvalen91 `_evidence`) has no
  `bitRate` string at all. BoxSettings (0x19) and 0xA2 walk a fixed 29-key
  table (fps, mediaDelay, ScreenDPI, ...); bitRate is not in it. Only the
  dongle's web page (its Wi-Fi) or its shell can set it.
- No effect on CarPlay anyway: AppleCarPlay uses it as the size of the video
  UDP socket buffer. The iPhone's own controller (`DataRateLimits`, about
  1.2 Mbit/s steady, 0.75-1.8 at start) chooses the bit rate. For Android
  Auto it is a cap (`maxVideoBitRate`).
- So no option was added. Nothing in the dongle was changed.

## 2. What the unit has (checklist)

| Looked for | On MIB1 S1054 |
|---|---|
| NvMedia, nvss, `/dev/nvss` | **none** (MIB2.5 / Tegra 3 generation only; "CNvMediaPlayer" in io-media-nvidia is just a class name) |
| NvMM | `libnvmm*.so` (video, audio, image, manager, utils), AVP firmware `/avp/nvmm_*.axf` |
| OpenMAX IL | `libnvomx.so` (OMX.Nvidia.*), used by `io-media-nvidia`, `libnmsdk.so`, our carplayd |
| TVMR (NvMedia's predecessor) | `libvmr.so`: mixer, flip queue, output surfaces |
| Other | `libnvvideodecoder.so` (unused), `libnvvideoencoder.so` |
| EGL / GLES / VG / KD | `libEGL`, `libGLESv1_CM`, `libGLESv2`, `libOpenVG(U)`, `libKD` (MMX stage 2 + app.img) |
| Device nodes | `/dev/nvavp`, `/dev/nvrm`, `/dev/nvos`, `/dev/nvcapture`, `/dev/nvgpio/*`, `/dev/nvsku/*`, `/dev/nvtmon/*`, `/dev/nvaudio-tdm` |

The MHI2 Android Auto project (MIB2.5, Tegra 3, NvMedia/nvss) is a design
reference only: none of its NVIDIA APIs exist here.

## 3. The decoder

- Chip: Tegra 2 (AP20; the AVP firmware is built `release_nvap20`). Two
  Cortex-A9 cores, no NEON.
- The H.264 decoder is NvMM block type **0x105**, split between the main CPU
  and the AVP (`NV_IS_DECH264_LOCALE=2` = both). The AVP firmware says
  "CABAC for AVP only config not allowed": the iPhone's CABAC entropy
  decoding runs on the main CPU, which is the ~1-1.4 cores we see.
- `OMX.Nvidia.h264.decode` and `OMX.Nvidia.h264ext.decode` are the same
  (init functions 0x18830 / 0x18730 in libnvomx are identical apart from the
  name): block 0x105, 10 input buffers of 0x4b000 (307200) bytes.
- **libnvvideodecoder.so** (`NvVideoDecoderOpen` -> thread ->
  `VideoDecoderOpen`): a DVB/MOST TV player. It opens the same block 0x105
  (`NvMMOpenBlock` with type 0x105), the same 10 x 0x4b000 input buffers,
  marks each buffer as a complete frame (field 0xe8 = 1, the same as OMX
  does for 0x105: libnvomx sets 0xf78 = 1 for that block), parses SPS/PPS/
  slice headers itself only to find picture boundaries (H.264 or MPEG-TS
  input), and shows pictures through TVMR (mixer + flip queue onto a KD
  stream) with a PCR clock and "load balancing" (frame pacing to a clock).
  Limits: 1280x720, input type 1 (H.264) or 2 (TS).
  **Verdict: no gain.** Same decoder, same speed. Its clock pacing would add
  delay. Our path from decoder to screen is already 7 ms (zero-copy EGL).
  Using it would also need its config struct (0x68+ bytes) and KD stream
  setup reverse-engineered further, for nothing.

## 4. Where the delay really is (old bench runs)

| Run | Feed | Pictures/s | Delay feed -> picture |
|---|---|---|---|
| s47 paced test clip | steady 30/s | 30.0 | **54 ms** (max 179) |
| s41-s49 as fast as possible | flood | 37-107 | 90-290 ms (queue) |
| h04 real stream as fast as possible | flood | 23.9 | 449 ms (queue) |
| h11 live CarPlay (run 22) | phone, on change | 7.0 | **229 ms** (max 1149) |

The decoder decodes a picture in about 10-25 ms (56-107 fps when flooded).
At 30/s the delay is 54 ms, at 7/s it is 229 ms: both are about **1.6 gaps
between pictures**. So the decoder hands out a picture only when the next one
arrives (it holds one). CarPlay sends pictures only when the screen changes.
The last picture of a change (a tap, the end of a scroll) can wait until the
phone sends another one: up to 1.1 s seen.

The 0.4 s figure is a flood measurement (frames queued in front of the
decoder), not what you see while driving. The live delay is ~0.23 s on
average, with long spikes, and it comes from the held picture.

60 fps: no. The phone is asked for 30. The decoder floods at 24-57 fps on
CarPlay-like streams, and the CPU part (CABAC) can't go faster.

## 5. Built (2026-11-10)

Only our own program changed. Nothing on the unit's flash and nothing in the
dongle.

- **Measured every drive**: carplayd prints `stats: picture delay avg X ms,
  max Y ms (N pictures), in the decoder now D | release HOW: S sent, B back,
  F not possible` every stats interval (a ring of feed times keyed by
  timestamp; each picture counted once). Status -> Last drive: "picture
  delay: about X ms on average, most Y ms (as before / faster: HOW)".
- **Release ways** (`carplayd -r off|aud|eoseq|eos|skip -d ms`, `omxdec -R
  -D`; after 40 ms without a new picture, while one is inside the decoder):
  - aud / eoseq / eos: that NAL unit alone in a buffer;
  - skip: `h264wp_skip()`: our PPS 255 (CAVLC, weighted_pred 1 as h264wp
    needs) + a P slice, nal_ref_idc 0, frame_num = last reference + 1, every
    macroblock skipped, `ref_pic_list_modification` naming the last picture.
    **The iPhone marks pictures long-term (MMCO 6)**: without the list
    modification, list position 0 was an older picture (FFmpeg: the copies
    showed the picture before). Only made when the decoder sees POC type 2,
    the last picture was a reference picture and its marking was read.
  - The release buffer's timestamp is the picture's + 1: its picture coming
    back is recognised, not shown, not counted.
  - `make h264wp-test` proves it with FFmpeg on 4 real iPhone recordings and 4
    test clips: every real picture bit-identical, every copy = the picture
    before. The Android recordings get no copies ("not possible": safe).
- **Bench test on the unit** (launcher Phone_Diagnostics -> "Picture delay
  test", `mibcarplay/vtest.sh`, ~3 min, read-only): `vtest.dat` (a real
  iPhone recording, not named .h264 because of the car's media player) at 10
  pictures/s, plain then skip, aud, eoseq, eos. A way counts if every picture's
  Adler-32 equals the plain run's and its delay is below 70 % of it. Of those
  within 5 ms / 10 % of the fastest, the first in that order wins:
  `mibcarplay/vtest/best`. Ride mode's carplayd is paused for it
  (`/tmp/mcp_bench`: the supervisor waits, then starts it again, not counted).
- **Setting**: ride.conf `VIDEO_RELEASE=auto` (default: the test's result,
  read at every carplayd start; no test yet = off), `off`, or a way.
  Launcher Phone_Settings: "Picture delay: as the delay test found" /
  "always as before".

Tested on the PC (mock decoder holding one picture: 36 -> 18 ms in
carplayd_test, 100 -> 44 ms in vtest.sh) and on QNX in QEMU (rehearsal
zz_vtest with the card's omxdec, zz_ride_bench). **Not yet in the car**:
which way the real decoder accepts, and how much faster.
