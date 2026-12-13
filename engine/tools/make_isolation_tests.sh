#!/bin/sh
# Third MIB player test set: isolate why T07 (H.264 High L3.1) fails while
# T01 (H.264 Baseline L3.0, 720x480, 25 fps, IDR every 2 s) plays.
# Every clip = T01 with exactly one (or a stated set of) change(s).
#
# Usage: tools/make_isolation_tests.sh [outdir]
set -eu

HERE=$(cd "$(dirname "$0")/.." && pwd)
OUT=${1:-$HERE/build/isolation_tests}
FFMPEG=${FFMPEG:-$("${FFMPEG_PY:-$HERE/.venv/bin/python}" -c 'import imageio_ffmpeg; print(imageio_ffmpeg.get_ffmpeg_exe())')}
DUR=20

mkdir -p "$OUT"

# name size fps profile level gop extra-x264-params
clip() {
    name=$1 size=$2 fps=$3 profile=$4 level=$5 gop=$6 xp=${7:-}
    "$FFMPEG" -hide_banner -loglevel error -y \
        -f lavfi -i "testsrc=size=$size:rate=$fps:duration=$DUR:decimals=2" \
        -f lavfi -i "sine=frequency=440:sample_rate=44100:duration=$DUR" \
        -c:v libx264 -profile:v "$profile" -level:v "$level" -pix_fmt yuv420p \
        -bf 0 -g "$gop" -keyint_min "$gop" -sc_threshold 0 \
        ${xp:+-x264-params "$xp"} \
        -b:v 1500k -maxrate 2M -bufsize 2M \
        -c:a aac -b:a 128k -ar 44100 -ac 2 -brand mp42 -movflags +faststart "$OUT/$name.mp4"
    echo "  $name"
}

ONE=100000
echo "Generating into $OUT"
#    name                         size     fps profile  level gop  x264-params
clip U01_ref_baseline_L30         720x480  25  baseline 3.0   50
clip U02_baseline_L31             720x480  25  baseline 3.1   50
clip U03_main_L30                 720x480  25  main     3.0   50
clip U04_high_L30                 720x480  25  high     3.0   50
clip U06_high_L30_cavlc           720x480  25  high     3.0   50   "cabac=0"
clip U07_baseline_L30_800x480     800x480  25  baseline 3.0   50
clip U08_baseline_L30_30fps       720x480  30  baseline 3.0   50
clip U09_baseline_L30_oneIDR      720x480  25  baseline 3.0   $ONE
clip U10_carplaylike_high_L30     800x480  30  high     3.0   $ONE
clip U11_carplaylike_high_L31     800x480  30  high     3.1   $ONE

cat > "$OUT/README.txt" <<'EOF'
MIB player test 3 - isolate the H.264 failure. Copy all files to SD or USB.
For each clip write: listed? plays? (and any glitches)

U01 reference (= T01, should play)
U02 Baseline, level 3.1           -> level limit?
U03 Main profile (CABAC)          -> CABAC/Main ok?
U04 High profile, level 3.0       -> High profile itself?
U06 High L3.0 without CABAC       -> CABAC the problem?
U07 Baseline 800x480              -> resolution?
U08 Baseline 30 fps               -> frame rate?
U09 Baseline, single keyframe     -> CarPlay-style keyframes?
U10 CarPlay-like, level 3.0
U11 CarPlay-like, level 3.1 (expected to fail like T07)
EOF
ls "$OUT"
