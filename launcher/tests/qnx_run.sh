#!/bin/sh
# qnx_run.sh engine_card launcher_card out.txt - runs tests/qnx_launcher.sh on
# real QNX 6.5 in QEMU (the engine project's runner), with stand-ins for
# uname/df/mount/usbprobe and the fake unit + card mapped into the image.
set -e
ENGC=$1; LCH=$2; OUT=$3
HERE=$(cd "$(dirname "$0")" && pwd)
RUN=${QNXRUN:-$HERE/../../engine/tools/qemu/qnxrun.sh}
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
printf '#!/bin/sh\necho "QNX mmx 6.5.0 2013/02/11-16:51:51EST nVidia_Tegra2(T20)_Devlite_Boards armle"\n' > $T/uname
printf '#!/bin/sh\necho "Filesystem 1k-blocks Used Available Use%% Mounted"\necho "/dev/sda0t12 31000000 1000000 30000000 4%% /fs/sda0"\n' > $T/df
printf '#!/bin/sh\nexit 0\n' > $T/mount
# QEMU's /tmp is /dev/shmem: a flat name space where a file name may hold
# slashes, so files can be made under any "folder" but mkdir fails; on the
# unit folders are real. The stand-in mkdir lets the Install/Remove cycle run.
printf '#!/bin/sh\nexit 0\n' > $T/mkdir
# ... and it cannot rename: the stand-in mv copies and deletes (the unit renames)
printf '#!/bin/sh\ncp "$1" "$2" && rm -f "$1"\n' > $T/mv
printf '#!/bin/sh\necho "  bus 0 dev 1: 1314:1521 class ff/f0/00 cfg 1 iface 0   <== Carlinkit dongle"\n' > $T/usbprobe
printf 'Product = mmx\nOEM = VW\nRegion = EU\nHMI = H15.17.601\n' > $T/version_info.txt
echo lib > $T/lib
echo bin > $T/bin
M=""
add() { M="$M -m $1=$2"; }
add /app/version_info.txt $T/version_info.txt
for f in root/lib-target/libnvomx.so armle/usr/lib/libEGL.so.1 armle/usr/lib/libGLESv2.so.1 eso/bin/apps/DMRCClient \
         root/lib-target/libnvaudio.so armle/usr/sbin/io-media-nvidia; do add /app/$f $T/lib; done
# the unit's own start files (test inputs, never on the card)
HFW=${HOOKFW:-$ENGC/../../hookfw}
add /app/eso/hmi/lsd/lsd.sh $HFW/lsd.sh.orig
add /app/eso/hmi/lsd/config/target/bundles.properties $HFW/bundles.properties.orig
for f in $(cd $ENGC && ls hook/*.sh hook/mibcp.jar hook/hook.properties ride/* mibpatch); do
    add /sd/mibcarplay/$f $ENGC/$f
done
add /sd/mibcarplay/plan.txt $ENGC/plan.txt; add /sd/mibcarplay/plan_hook.txt $ENGC/plan_hook.txt
{ echo "mibcarplay: starting tests"
  echo "[########............]  42% step 18/40 01:44/25:00 s40_omx_query (max 45 s)"
  echo "[#########...........]  45% step 19/40 01:57/25:00 s41_omx_baseline (max 45 s)"
  echo "[#########...........]  47% step 19/40 02:01/25:00 s41_omx_baseline (max 45 s)"
  echo "[###########.........]  57% step 24/40 02:59/25:00 s32_dm_all_contexts (max 40 s)"
  echo "[####################] 100% all 40 steps done in 11:04"; } > $T/prog.txt
add /sd/mibcarplay/carplayd $T/bin; add /sd/mibcarplay/hookctl $T/bin; add /sd/mibcarplay/usbprobe $T/usbprobe
for f in $(cd $LCH && find MIB1_HIGH_CarPlay_AndroidAuto -type f); do add /sd/$f $LCH/$f; done
DOCKER="${DOCKER:-}" STEP_TIMEOUT=200 $RUN -s 260 -l cat -l rm -l grep -l tail -l sleep -l basename -l sync -l ls -l wc \
    -l cp -l chmod -l awk -l touch -l rmdir -l date -l dirname -l cmp \
    $M -c "ksh /proc/boot/qnx_launcher.sh" "$HERE/qnx_launcher.sh" $T/uname $T/df $T/mount $T/mkdir $T/mv $T/prog.txt > "$OUT" 2>&1 || true
