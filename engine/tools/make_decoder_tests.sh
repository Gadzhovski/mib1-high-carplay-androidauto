#!/bin/sh
# Generate H.264 test clips that mimic the CarPlay stream from a CCPA dongle,
# to check the MIB1 High (Tegra 2) hardware decoder with the stock media player.
#
# CarPlay main video (per CPC200-CCPA docs): H.264 High profile, progressive,
# no B-frames, one IDR at start then only P-frames, ~1.2 Mbit/s with peaks.
#
# Usage: tools/make_decoder_tests.sh [outdir]      (FFMPEG=... to override)
set -eu

HERE=$(cd "$(dirname "$0")/.." && pwd)
OUT=${1:-$HERE/build/decoder_tests}
FFMPEG=${FFMPEG:-$("${FFMPEG_PY:-$HERE/.venv/bin/python}" -c 'import imageio_ffmpeg; print(imageio_ffmpeg.get_ffmpeg_exe())')}
DUR=60

mkdir -p "$OUT"

# name profile level width height fps gop
clip() {
    name=$1 profile=$2 level=$3 w=$4 h=$5 fps=$6 gop=$7
    # testsrc: scrolling gradient + running counter, so stutter, frozen
    # frames and corruption are easy to see. (This static ffmpeg has no drawtext.)
    "$FFMPEG" -hide_banner -loglevel error -y \
        -f lavfi -i "testsrc=size=${w}x${h}:rate=${fps}:duration=${DUR}:decimals=2" \
        -f lavfi -i "sine=frequency=440:sample_rate=44100:duration=${DUR}" \
        -c:v libx264 -profile:v "$profile" -level:v "$level" -pix_fmt yuv420p \
        -bf 0 -g "$gop" -keyint_min "$gop" -sc_threshold 0 \
        -x264-params "rc-lookahead=0:sliced-threads=0" \
        -b:v 2M -maxrate 4M -bufsize 4M \
        -c:a aac -b:a 128k -ac 2 \
        -movflags +faststart "$OUT/$name.mp4"
    # Raw Annex-B elementary stream, as delivered by the dongle (for later OMX tests).
    "$FFMPEG" -hide_banner -loglevel error -y -i "$OUT/$name.mp4" \
        -map 0:v -c:v copy -bsf:v h264_mp4toannexb -f h264 "$OUT/$name.h264"
    echo "  $name"
}

ONE_IDR=100000 # only the first frame is an IDR, like CarPlay

echo "Generating into $OUT"
clip 01_cp_high_800x480_30      high     3.1  800  480 30 $ONE_IDR
clip 02_cp_high_800x480_60      high     3.1  800  480 60 $ONE_IDR
clip 03_high_800x480_30_gop60   high     3.1  800  480 30 60
clip 04_main_800x480_30         main     3.1  800  480 30 $ONE_IDR
clip 05_baseline_800x480_30     baseline 3.1  800  480 30 $ONE_IDR
clip 06_cp_high_1280x720_30     high     3.1 1280  720 30 $ONE_IDR

cat > "$OUT/README.txt" <<'EOF'
MIB1 High decoder test - copy the .mp4 files to the root of an SD card (FAT32),
insert in the MIB, open Media > SD card, play each clip while parked.

For each clip note: plays? smooth? frame counter steady? corruption/green blocks? audio ok?

01 CarPlay-like (High, one IDR, 30 fps)   <- the important one
02 same at 60 fps
03 High with an IDR every 2 s (normal file) - if 01 fails but 03 plays, the one-IDR stream is the problem
04 Main profile (CABAC, no 8x8 transform)  - isolates the 8x8 transform
05 Baseline (control - should always work)
06 High at 1280x720 (headroom)
EOF
ls -la "$OUT"
