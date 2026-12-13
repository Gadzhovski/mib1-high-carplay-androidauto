#!/bin/bash
# setup.sh - "make setup", for working WITHOUT the dev container (most people
# should use the container: make dev-image, CONTRIBUTING.md). Creates
# engine/.venv with ffmpeg at the tested version, then says what this computer
# can test and what is missing. Safe to run again; no root; touches no car.
# The full list of tools, with versions, is Dockerfile.dev.
set -u
ROOT=$(cd "$(dirname "$0")/.." && pwd)
E=$ROOT/engine
PRIVATE=${PRIVATE:-$ROOT/../private}
case "$PRIVATE" in /*) ;; *) PRIVATE=$ROOT/$PRIVATE ;; esac
PRIVATE=$(realpath -m "$PRIVATE")
TC=${TOOLCHAIN:-$PRIVATE/qnx65-armv7-toolchain}
IMAGEIO_FFMPEG=0.7.0   # the same as Dockerfile.dev

have() { command -v "$1" >/dev/null 2>&1; }
say() { printf '   %-4s %s\n' "$1" "$2"; }

echo "== ffmpeg for the test videos (engine/.venv, imageio-ffmpeg $IMAGEIO_FFMPEG)"
# a venv that was moved (another folder) no longer runs its pip: made again
if "$E/.venv/bin/pip" --version >/dev/null 2>&1 \
   && [ "$("$E/.venv/bin/python" -c 'import imageio_ffmpeg; print(imageio_ffmpeg.__version__)' 2>/dev/null)" = "$IMAGEIO_FFMPEG" ]; then
    echo "   already set up"
elif have python3; then
    rm -rf "$E/.venv"
    python3 -m venv "$E/.venv" && "$E/.venv/bin/pip" -q install "imageio-ffmpeg==$IMAGEIO_FFMPEG" \
        && echo "   ready" || echo "   FAILED (needs python3-venv and internet)"
else
    echo "   needs python3"
fi

echo
echo "== what this computer can test (make check runs all of it)"
have gcc && have make && have python3 && say yes "protocol, controller, menu (make quick); audio (make check)" \
    || say NO "the basic tests need gcc, make and python3"
[ -f "$TC/sdp/target/qnx6/usr/include/EGL/egl.h" ] && [ -f /usr/include/X11/Xlib.h ] \
    && say yes "CarPlay end to end on the PC" \
    || say "~" "CarPlay end to end on the PC: needs the QNX toolchain project in $TC and libx11-dev"
if have docker && { docker image inspect qnx65-armv7-toolchain:8.5 >/dev/null 2>&1 \
       || sg docker -c "docker image inspect qnx65-armv7-toolchain:8.5" >/dev/null 2>&1; } \
   && have qemu-system-arm; then
    say yes "the car programs and real QNX in the emulator"
else
    say "~" "the car programs and real QNX: need the qnx65-armv7-toolchain:8.5 image and qemu-system-arm"
fi
[ -f "$PRIVATE/unit_appimg/app.img" ] && say yes "the hook and the full release check (your unit's files)" \
    || say "~" "the hook and the full release check: need your own unit's files (CONTRIBUTING.md)"
echo
echo "   Missing something? The dev container has all of it: make dev-image, then make dev-check."
