#!/bin/sh
# make_voice.sh - any recording (e.g. an iPhone voice memo .m4a saying
# "Hey Siri, what time is it?") -> 16 kHz mono 16-bit WAV for cpcapture -m.
#
#   tools/make_voice.sh memo.m4a voice16k.wav
set -eu
FF=${FFMPEG_BIN:-$("${FFMPEG_PY:-$(dirname "$0")/../.venv/bin/python}" -c "import imageio_ffmpeg; print(imageio_ffmpeg.get_ffmpeg_exe())" 2>/dev/null)}
[ -x "$FF" ] || FF=ffmpeg
"$FF" -hide_banner -v error -y -i "$1" -ac 1 -ar 16000 -sample_fmt s16 -map_metadata -1 -fflags +bitexact -f wav "$2"
echo "$2: $(($(wc -c < "$2") / 32000)) s of 16 kHz mono"
