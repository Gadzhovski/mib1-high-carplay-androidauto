#!/bin/bash
# dev_check.sh - "make check" / "make quick": every test that can run with
# what this computer (or the dev container) has, for anyone changing the
# code. Says clearly what was skipped and why, and how long each part took.
#
#   --quick             engine: protocol, controller; launcher: the menu (seconds)
#   (default) adds      audio (real-time playback through the stand-in, ~1.5 min)
#                       carplayd end to end on the PC (ffmpeg + the QNX headers)
#                       the car programs compiled, stack check, pcmfs on real QNX
#                       the hook and its install scripts on real QNX ksh
#                       (only with your own unit's files in PRIVATE)
#
# Inside Dockerfile.dev (QNX_DIRECT=1) everything except the unit's files is
# there. It never writes the PASSED stamp: a card (make card) or a release
# (make release-zip) still needs the full make release-check.
set -u
QUICK=0; [ "${1:-}" = --quick ] && QUICK=1
L=$(cd "$(dirname "$0")/../.." && pwd)
E=$L/engine
PRIVATE=$(cd "${PRIVATE:-$L/../private}" 2>/dev/null && pwd || echo "${PRIVATE:-$L/../private}")
DOCKER=${DOCKER:-sh -c}
TC=${TOOLCHAIN:-$PRIVATE/qnx65-armv7-toolchain}
PY=${FFMPEG_PY:-$E/.venv/bin/python}
M="make --no-print-directory"
LOG=$L/build/check
mkdir -p "$LOG"
ran="" skipped="" failed=""
T0=$(date +%s)
FIX="use the dev container: make dev-check (CONTRIBUTING.md)"

run() {   # run NAME command... (output to build/check/NAME.log)
    n=$1; shift
    printf '  %-28s ' "$n"
    t=$(date +%s)
    if "$@" > "$LOG/$n.log" 2>&1; then echo "ok    ($(( $(date +%s) - t )) s)"; ran="$ran $n"
    else echo "FAIL  (see build/check/$n.log)"; failed="$failed $n"; fi
}
skip() {  # skip NAME WHY
    printf '  %-28s skipped: %s\n' "$1" "$2"
    skipped="$skipped
  $1: $2"
}
qnx_ok() {   # the QNX compiler: here (dev container) or as the Docker image
    if [ -n "${QNX_DIRECT:-}" ]; then command -v qnx > /dev/null
    else $DOCKER "docker image inspect qnx65-armv7-toolchain:8.5" > /dev/null 2>&1; fi
}

if [ $QUICK = 1 ]; then echo "== make quick"; else echo "== make check (inputs that are never published: $PRIVATE)"; fi

run "engine protocol" $M -C "$E" test
run "engine controller" $M -C "$E" ctl-test
run "launcher menu" $M -C "$L" test-menu

if [ $QUICK = 0 ]; then
    # plays sound at real speed through the stand-in audio: ~1.5 min
    run "engine audio" $M -C "$E" nv-test

    if [ ! -x "$PY" ] || ! "$PY" -c "import imageio_ffmpeg" 2>/dev/null; then
        skip "engine carplayd (PC)" "no ffmpeg (engine/.venv) - $FIX"
    elif [ ! -f "$TC/sdp/target/qnx6/usr/include/EGL/egl.h" ] && [ ! -f "$E/build/hostinc/.staged" ]; then
        # carplayd's PC build uses the unit's graphics/USB headers (EGL/GLES2/KD/
        # usbdi). They are QNX's, so not in this repository: the engine Makefile
        # copies them from the QNX toolchain project.
        skip "engine carplayd (PC)" "no QNX toolchain project at $TC - $FIX"
    else
        run "engine carplayd (PC)" $M -C "$E" carplayd-test TOOLCHAIN="$TC" FFMPEG_PY="$PY"
    fi

    if ! qnx_ok; then
        skip "QNX programs and tests" "no QNX compiler - $FIX"
        QNX=0
    else
        run "engine QNX programs" $M -C "$E" qnx DOCKER="$DOCKER"
        run "engine stack check" $M -C "$E" stack-check DOCKER="$DOCKER"
        if [ -d "$TC/tests/qemu" ] && command -v qemu-system-arm > /dev/null; then
            run "engine pcmfs (QEMU)" $M -C "$E" pcmfs-qemu DOCKER="$DOCKER"
            QNX=1
        else
            skip "QNX in QEMU" "no qemu-system-arm or no QEMU files at $TC - $FIX"
            QNX=0
        fi
    fi

    if [ ! -d "$PRIVATE" ]; then
        skip "engine hook" "optional: needs your own unit's files in ../private (CONTRIBUTING.md, Private inputs)"
    elif ! miss=$(bash "$L/launcher/tests/private_check.sh" hook "$PRIVATE"); then
        skip "engine hook" "needs your own unit's files (CONTRIBUTING.md, Private inputs):
$miss"
    else
        run "engine hook" $M -C "$E" hook PRIVATE="$PRIVATE"
        if [ $QNX = 1 ]; then
            run "engine hook scripts (QEMU)" $M -C "$E" hook-qnx NO_PREREQ=1 DOCKER="$DOCKER" PRIVATE="$PRIVATE"
        else
            skip "engine hook scripts (QEMU)" "needs the QNX compiler and QEMU (above)"
        fi
    fi
fi

echo
echo "passed:${ran:- none}"
[ -n "$skipped" ] && echo "skipped (not tested here):$skipped"
took="$(( ($(date +%s) - T0) / 60 )) min $(( ($(date +%s) - T0) % 60 )) s"
if [ -n "$failed" ]; then
    echo "FAILED:$failed"
    echo "== CHECK FAILED ($took)"
    exit 1
fi
echo "== CHECK OK for what this computer can test ($took)."
if [ $QUICK = 1 ]; then
    echo "   Before a pull request: make dev-check (or make check) runs the rest."
else
    echo "   A card or a release needs the full check (make release-check: the hook in the"
    echo "   car's J9, the launcher on QNX, the car rehearsal) - a maintainer with a unit runs it."
fi
