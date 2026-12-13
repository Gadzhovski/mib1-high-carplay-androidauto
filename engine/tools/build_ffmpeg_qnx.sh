#!/bin/sh
# Cross-build a minimal FFmpeg (H.264 decoder only) for QNX 6.5 armle-v7
# (Tegra 2: ARMv7-A, VFPv3-D16, NO NEON) inside the toolchain container.
# Output: third_party/ffmpeg/qnx-out/{include,lib}  (static libs)
#
#   tools/build_ffmpeg_qnx.sh        (DOCKER="sg docker -c" if needed)
set -eu
HERE=$(cd "$(dirname "$0")/.." && pwd)
IMG=${QNX_IMG:-qnx65-armv7-toolchain:8.5}
VER=4.4.5

${DOCKER:-sh -c} "docker run --rm -v $HERE:/src -w /src/third_party/ffmpeg $IMG sh -c '
set -e
rm -rf build-qnx qnx-out && mkdir build-qnx && cd build-qnx
../ffmpeg-$VER/configure \
  --enable-cross-compile --target-os=qnx --arch=arm --cpu=armv7-a \
  --cross-prefix=arm-unknown-nto-qnx6.5.0eabi- --cc=arm-unknown-nto-qnx6.5.0eabi-gcc \
  --extra-cflags=\"-mfpu=vfpv3-d16 -mfloat-abi=softfp -O2 -I/src/third_party/qnxfix\" \
  --prefix=/src/third_party/ffmpeg/qnx-out \
  --disable-neon --disable-fast-unaligned --enable-vfp --enable-armv6 --enable-armv6t2 --enable-vfpv3 \
  --disable-everything --disable-programs --disable-doc --disable-network \
  --disable-avdevice --disable-avformat --disable-swresample --disable-swscale \
  --disable-postproc --disable-avfilter --disable-iconv --disable-zlib --disable-bzlib \
  --disable-lzma --disable-debug --enable-static --disable-shared \
  --enable-decoder=h264 --enable-parser=h264 --enable-pthreads \
  > ../configure.log 2>&1 || { tail -30 ../configure.log; exit 1; }
make -k -j\$(nproc) > ../make.log 2>&1 || { echo \"=== build errors (all of them) ===\"; grep -E \"error:\" ../make.log | sed \"s/^.*src\\///\" | sort -u | head -60; chmod -R a+rwX /src/third_party/ffmpeg/build-qnx /src/third_party/ffmpeg/*.log; exit 1; }
make install > /dev/null
chmod -R a+rwX /src/third_party/ffmpeg/build-qnx /src/third_party/ffmpeg/qnx-out
ls -la /src/third_party/ffmpeg/qnx-out/lib'"
