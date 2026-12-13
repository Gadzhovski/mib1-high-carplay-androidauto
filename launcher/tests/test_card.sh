#!/bin/sh
# test_card.sh SDCARD ACT_SH ENGINE_TOOLS_MIB - the release card's engine
# folder is lean but complete: every engine script a launcher entry calls,
# every file the hook scripts and ride mode read, and no media files (the
# car's own media player plays WAV/MP3/video files it finds on the card).
S=$1/mibcarplay
ACT=$2
fails=0; n=0
check() { n=$((n + 1)); if [ "$1" = 0 ]; then echo "PASS $2"; else echo "FAIL $2"; fails=$((fails + 1)); fi; }
has() { [ -f "$S/$1" ]; echo $?; }

# 0. the license travels with the programs (GPL-3.0; the zip is this card)
check $([ -f "$1/LICENSE.txt" ] && grep -q "GNU GENERAL PUBLIC LICENSE" "$1/LICENSE.txt"; echo $?) "the license on the card: LICENSE.txt"

# 1. the launcher's entries: "engine X" (the developer test plans may be absent:
#    their entries say so)
for e in $(grep -o 'engine [a-z_/]*\.sh' "$ACT" | cut -d' ' -f2 | sort -u); do
    case $e in hook/test.sh|run_tests.sh) continue ;; esac
    check $(has $e) "launcher entry script on the card: $e"
done
for f in usbprobe carplayd hookctl mibpatch hook/install.sh hook/mibcp.jar ride/supervisor.sh \
         hook/hook.properties ride/ride.conf; do
    check $(has $f) "launcher check/settings file on the card: $f"
done
# no Volkswagen file on the card (Install makes them on the unit from its own)
for f in hook/lsd.sh.orig hook/lsd.sh.patched hook/bundles.properties; do
    check $([ ! -e $S/$f ]; echo $?) "not on the card (the unit's own file): $f"
done
check $(ls $S/hook/lsd.sh.patched.prev-* > /dev/null 2>&1; [ $? != 0 ]; echo $?) "no earlier start file of ours on the card (fingerprints in mibpatch)"
check $(file $S/mibpatch | grep -q "ARM"; echo $?) "mibpatch built for the unit (ARM)"

# 2. Install: the files it insists on, the scripts sourced by the hook scripts
for f in mibcp.jar ride_ok.sh; do
    check $(has hook/$f) "Install needs hook/$f"
done
for s in $S/hook/*.sh; do
    for d in $(grep -o '"$(dirname "$0")/[a-z_]*\.sh"' $s | cut -d/ -f2 | tr -d '"'); do
        check $(has hook/$d) "$(basename $s) uses hook/$d"
    done
done

# 3. ride mode: the programs the supervisor copies to RAM; the backup's reader
for f in carplayd hookctl; do
    check $(grep -q "\$R/$f" $S/ride/supervisor.sh; echo $?) "supervisor runs $f"
    check $(has $f) "ride mode program on the card: $f"
done
check $(has imgdump) "software backup reader on the card: imgdump"
check $(has omxdec) "picture delay test program on the card: omxdec"
check $([ "$(head -c 4 $S/vtest.dat 2>/dev/null | od -An -tx1 | tr -d ' ')" = 00000001 ]; echo $?) "picture delay test picture on the card: vtest.dat (raw H.264)"
check $([ "$(wc -c < $S/hook/tile_196x200.rgba 2>/dev/null)" = 156800 ]; echo $?) "MENU tile picture on the card (196x200 RGBA)"
check $(cmp -s "$3/ride/supervisor.sh" $S/ride/supervisor.sh; echo $?) "supervisor is the engine's current one"

# 4. nothing the car's media player would play, no developer test plans
m=$(find "$1" -type f \( -iname '*.wav' -o -iname '*.mp3' -o -iname '*.m4a' -o -iname '*.wma' -o -iname '*.aac' \
      -o -iname '*.flac' -o -iname '*.ogg' -o -iname '*.h264' -o -iname '*.mp4' -o -iname '*.avi' \) | wc -l)
check $([ "$m" -eq 0 ]; echo $?) "no audio or video files on the card ($m)"
check $([ ! -f $S/plan_hook.txt ] && [ ! -f $S/run_tests.sh ]; echo $?) "no developer test plans on the card"
echo "release card tests: $n checks, $fails failure(s)"
[ $fails = 0 ]
