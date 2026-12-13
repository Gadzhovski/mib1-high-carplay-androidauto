# Test video clips (fixtures)

These are small **synthetic** H.264 clips (ffmpeg's `testsrc` colour pattern
plus a sine tone), used as inputs by the decoder and `carplayd` tests. They
are committed so the tests run on a fresh clone with no extra step - nothing
here comes from a car, a phone or a real recording.

`tests/clips/<name>.h264` and `tests/clips/expected/<name>.framecrc` (the
reference per-frame CRC of each clip decoded by ffmpeg). The Makefile stages
both into `build/` before the tests that need them.

Each name says what the clip is (profile / level / and the one property it
exercises). They were made with `ffmpeg -f lavfi -i testsrc ... -c:v libx264
-profile:v P -level:v L -bf 0 -g GOP`:

| Clip | What it exercises |
|---|---|
| `U01_ref_baseline_L30` | Baseline L3.0 reference |
| `U03_main_L30` | Main profile (CABAC) |
| `U10_carplaylike_high_L30` | High L3.0, single keyframe (CarPlay-like) - the main clip |
| `U11_carplaylike_high_L31` | High L3.1, single keyframe |
| `V07_cplike_high_L30_4slices` | High L3.0, 4 slices per frame |
| `V10_cplike_high_L30_60fps` | High L3.0, 60 fps |
| `W10_high_noweightp` | High profile **without weighted prediction** - the Tegra decoder bug the `h264wp` fix-up targets |
| `W11_high_noweightp_ref1` | same, one reference frame |
| `W12_main_cabac_noweightp` | Main, CABAC, no weighted prediction |
| `W13_main_cabac_noweightp_ref1` | same, one reference frame |

`h264wp-test` also derives `W10f` / `W11f` (the clips after the `h264wp`
rewrite) into `build/` at test time; those are not stored here.

Regenerating is rarely needed (ffmpeg decodes a fixed H.264 bitstream
identically, so the committed `.framecrc` stay valid across ffmpeg versions).
If a clip must ever be remade, keep its exact ffmpeg parameters and refresh
its `.framecrc` with `ffmpeg -i <clip> -f framecrc -`.
