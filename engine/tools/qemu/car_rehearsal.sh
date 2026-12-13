#!/bin/sh
# Car rehearsal: the car test plan (tools/mib/plan_hook.txt), unchanged, run by
# steprun on real QNX 6.5 under QEMU with the SD card's own QNX binaries and
# scripts, before anyone drives to the car. Car-like on purpose:
#   /tmp -> /dev/shmem (no FIFOs, as on the MIB), QNX's thread stacks, no
#   terminal for tools, a GEM-sized screenshot, the same paths.
# Only what exists in the car alone is replaced (tools/qemu/car/): the HMI
# hook (hookctl), the display manager (/eso/bin/apps/DMRCClient),
# nvaudio_play, io-media (fake_iomedia: the graph devctls, opens inputs as
# fildes_streamer does, also below the root /proc/boot like QNET's alias),
# and libnvaudio / libnvomx / libKD / libEGL / libGLESv2 (QNX builds of the
# PC mocks; SSE_REC gives a 1 kHz "voice" on channel 0). step02 plays below
# another root, as the car's "on -f mmx" start does (run 13). The dongle:
# libusbdi.so.2 is tests/mockusbdi.c serving a real recorded session. fake_iomedia
# plays like io-media's NVIDIA WAV player (run 14: a short read is the end);
# its log is printed at the end (zz_fake_iomedia) and judged too.
# tests/rehearsal_check.py then judges the console output. QEMU stops when
# the plan has ended; real CarPlay (-t 300) runs 90 s here unless
# REHEARSAL_FULL=1.
#
#   tools/qemu/car_rehearsal.sh build_dir [plan]     (make car-rehearsal)
set -eu

B=$1
PLAN=${2:-tools/mib/plan_hook.txt}
SD=$B/sdcard_tools/mibcarplay
M=$B/rehearsal
QIMG=${QNX_IMG:-qnx65-armv7-toolchain:8.5}
rm -rf "$M" && mkdir -p "$M"

# QNX builds of the mocks (QNX_DIRECT=1: the compiler is here, inside Dockerfile.dev)
if [ -n "${QNX_DIRECT:-}" ]; then QSH="sh -c"; QPRE="cd $(pwd) && qnx"
else QSH=${DOCKER:-sh -c}; QPRE="docker run --rm -v $(pwd):/src -w /src $QIMG"; fi
$QSH "$QPRE sh -c '
CC=arm-unknown-nto-qnx6.5.0eabi-gcc
\$CC -std=gnu99 -O2 -fPIC -shared -o $M/libnvaudio.so tests/mocknvaudio.c -lm &&
\$CC -std=gnu99 -O2 -fPIC -shared -Ithird_party/omxil -o $M/libnvomx.so tests/mockomx.c &&
for l in libKD.so libEGL.so libGLESv2.so; do \$CC -std=gnu99 -O2 -fPIC -shared -o $M/\$l tests/mockgfx.c || exit 1; done &&
\$CC -std=gnu99 -O2 -Wall -Wextra -Werror -o $M/fake_iomedia tools/qemu/car/fake_iomedia.c &&
\$CC -std=gnu99 -O2 -Wall -fPIC -shared -Wl,-soname,libusbdi.so.2 -o $M/libusbdi.so.2 tests/mockusbdi.c'"

# test 3 (real CarPlay): a real session of the owner's dongle (music + Siri,
# recorded on the laptop, ../../private/dongle_tests - not in git), else carplayd-test's
# simulated one, served by the stand-in libusbdi at about its real rate
REAL=${REAL_SESSION:-../../private/dongle_tests/cap3/raw_in.bin}
[ -f "$REAL" ] || REAL=$B/carplayd_in.bin
cp "$REAL" "$M/real_session.bin"
REAL_BPS=${REAL_BPS:-245000}
echo "rehearsal: test 3 replays $REAL"

# the plan as the car runs it, from a card-like folder in /tmp
{
    echo '@cd /tmp/mcp'
    echo '@env MCP_LOG=/tmp/mcp/log'
    echo '@env MOCKNV_DIR=/tmp/mcp/log'
    echo '@env MIBCP_FAKE_HOOK=1'
    echo '@env MOCKUSB_STREAM=/proc/boot/real_session.bin'
    echo "@env MOCKUSB_BPS=$REAL_BPS"
    echo '@env MOCKUSB_KEYFRAME=1'
    echo '@env MOCKUSB_OUTLOG=/tmp/mcp/log/usb_out.txt'
    # real CarPlay runs 5 minutes in the car; the recorded session here is
    # ~1 minute, so 90 s cover it and the clean end (REHEARSAL_FULL=1: as is)
    if [ -n "${REHEARSAL_FULL:-}" ]; then cat "$PLAN"; else sed 's/carplayd -o 250 -w 1000 -t 600 /carplayd -o 250 -w 1000 -t 90 /' "$PLAN"; fi
    echo 'zz_fake_iomedia 15 !cat /tmp/fake_iomedia.log'
    echo 'zz_usb_out 15 !echo "keyframe requests: $(grep -c "command 12" /tmp/mcp/log/usb_out.txt)"; echo "mic packets: $(grep -c "type 0x07" /tmp/mcp/log/usb_out.txt)"'
    # ride mode dry run (rehearsal only, not in the car plan): the card's
    # supervisor.sh as ride_ok.sh starts it - drive folder, carplayd from RAM
    # (25 s each here), one restart allowed, logs on the "card"
    echo 'zz_ride 150 !R=/tmp/mcp/sdr/mibcarplay; mkdir -p $R/ride $R/hook; cp /proc/boot/supervisor.sh $R/ride/supervisor.sh; echo on > $R/ride/on; cp /tmp/mcp/carplayd $R/carplayd; cp /tmp/mcp/hookctl $R/hookctl; echo "keys.takeover=1" > $R/hook/hook.properties; echo "CARPLAYD_ARGS=\"-t 25\"" > $R/ride/ride.conf; echo "MAX_RESTARTS=1" >> $R/ride/ride.conf; echo "HOLD_ARGS=\"-t 12\"" >> $R/ride/ride.conf; echo phone > $R/ride/last_screen; echo "mibcp: ride mode, unconfirmed starts before this one: 0" > /tmp/mibcp_boot; MCP_SD=/tmp/mcp/sdr MCP_BIN=/tmp ksh $R/ride/supervisor.sh; echo "== ride.log"; cat $R/rides/ride_0001/ride.log; echo "== boot.txt"; cat $R/rides/ride_0001/boot.txt; echo "== carplayd.log"; grep -E "RESULT carplayd|RESULT zero-copy|RESULT hold|^hold: dongle open" $R/rides/ride_0001/carplayd.log; echo "== next $(cat $R/rides/next)"'
    echo 'zz_ride_car 60 !R=/tmp/mcp/sdr/mibcarplay; echo car > $R/ride/last_screen; echo "CARPLAYD_ARGS=\"-t 8\"" > $R/ride/ride.conf; echo "MAX_RESTARTS=0" >> $R/ride/ride.conf; echo "HOLD_ARGS=\"-t 4\"" >> $R/ride/ride.conf; echo "mibcp: ride mode, unconfirmed starts before this one: 0" > /tmp/mibcp_boot; MCP_SD=/tmp/mcp/sdr MCP_BIN=/tmp ksh $R/ride/supervisor.sh; echo "== ride.log"; cat $R/rides/ride_0002/ride.log; echo "== carplayd.log"; grep -E "^start:|^phones:|-sc 250" $R/rides/ride_0002/carplayd.log'
    echo 'zz_ride_stock 60 !R=/tmp/mcp/sdr/mibcarplay; echo "HOLD_ARGS=\"-t 6\"" > $R/ride/ride.conf; echo "mibcp: ride mode not used (count: timeout)" > /tmp/mibcp_boot; MCP_SD=/tmp/mcp/sdr MCP_BIN=/tmp ksh $R/ride/supervisor.sh; echo "== ride.log"; cat $R/rides/ride_0003/ride.log; echo "== carplayd.log"; grep -E "RESULT|^carplayd:" $R/rides/ride_0003/carplayd.log'
    # the picture delay test (launcher Phone_Diagnostics) as on the card: the
    # card's vtest.sh, omxdec and vtest.dat; the stand-in decoder holds one
    # picture as the car's does (MOCKOMX_HOLD=1)
    echo 'zz_vtest 300 !V=/tmp/mcp/sdv/mibcarplay; mkdir -p $V; cp /proc/boot/vtest.sh /proc/boot/omxdec /proc/boot/vtest.dat $V/; MOCKOMX_HOLD=1 MCP_SD=/tmp/mcp/sdv MCP_BIN=/tmp MCP_VTEST_FPS=10 MCP_VTEST_WAYS="skip aud" ksh $V/vtest.sh; echo "== vtest rc $?"; echo "== best $(cat $V/vtest/best)"; cat $V/vtest/result.txt; ls /tmp/mcp_bench 2>&1; true'
    # ride mode with the test result (VIDEO_RELEASE=auto -> -r skip) and the
    # test pausing the running carplayd: started again, not counted as a
    # restart (MAX_RESTARTS=0 would stop it otherwise)
    echo 'zz_ride_bench 150 !R=/tmp/mcp/sdr/mibcarplay; mkdir -p $R/vtest; echo skip > $R/vtest/best; echo "CARPLAYD_ARGS=\"-t 15\"" > $R/ride/ride.conf; echo "MAX_RESTARTS=0" >> $R/ride/ride.conf; echo "HOLD_ARGS=\"-t 4\"" >> $R/ride/ride.conf; echo phone > $R/ride/last_screen; echo "mibcp: ride mode, unconfirmed starts before this one: 0" > /tmp/mibcp_boot; MCP_SD=/tmp/mcp/sdr MCP_BIN=/tmp ksh $R/ride/supervisor.sh & sleep 12; sleep 8 & echo $! > /tmp/mcp_bench; kill $(cat /tmp/mcp_carplayd.pid); wait; echo "== ride.log"; cat $R/rides/ride_0004/ride.log; echo "== carplayd.log"; grep -E "held picture released|RESULT carplayd|RESULT release" $R/rides/ride_0004/carplayd.log; ls /tmp/mcp_bench 2>&1; true'
} > "$M/car_plan.txt"

SETUP='!slogger & servicemgrmibhigh & FAKE_IOM_OUT=/tmp/mcp_iom.raw fake_iomedia /proc/boot > /tmp/fake_iomedia.log 2>&1 & sleep 1; mkdir -p /tmp/mcp/audio /tmp/mcp/h264 /tmp/mcp/hook /tmp/mcp/log; cp /proc/boot/*.wav /tmp/mcp/audio/; cp /proc/boot/*.h264 /tmp/mcp/h264/; cp /proc/boot/audio_test.sh /tmp/mcp/hook/; for f in carplayd nvplay mictest iomplay hookctl usbprobe omxdec vidplay dm_guard.sh back_to_car.sh screen.sh; do cp /proc/boot/$f /tmp/mcp/; done; echo "mibcp: hook used for this start" > /tmp/mibcp_boot; ls -l /tmp/mcp'

TOOLS=""
for t in ls sleep pidin slogger sloginfo grep head tail cat cp mkdir rm awk sync dirname chmod date \
         libasound.so.2 libcpp.so.4; do
    TOOLS="$TOOLS -b $t"
done

# shellcheck disable=SC2086
DOCKER="${DOCKER:-sh -c}" STEP_TIMEOUT=60 tools/qemu/qnxrun.sh -s "${REHEARSAL_SECS:-1600}" $TOOLS \
    -m /eso/bin/apps/DMRCClient=tools/qemu/car/DMRCClient \
    -c "$SETUP" \
    -c "!cd /tmp/mcp && MOCKNV_DIR=/tmp/mcp/log MIBCP_TEST_CHROOT=/proc/boot ./nvplay -o \"iom:MIX_MP1_O|nv:ANN2\" -f audio/stereo_lr.wav; cat /tmp/fake_iomedia.log" \
    -P "$M/car_plan.txt" \
    "$SD/carplayd" "$SD/nvplay" "$SD/mictest" "$SD/iomplay" tools/qemu/car/hookctl tools/qemu/car/nvaudio_play tools/qemu/car/servicemgrmibhigh \
    "$SD/dm_guard.sh" "$SD/back_to_car.sh" "$SD/screen.sh" "$SD/hook/audio_test.sh" "$SD"/h264/carplayd_demo.h264 \
    "$SD"/h264/instr_t*.h264 "$SD"/h264/instr_done.h264 "$SD"/h264/real_carplay.h264 \
    "$SD"/h264/U10_carplaylike_high_L30.h264 "$SD/omxdec" "$SD/vidplay" \
    "$SD/audio/beeps_1.wav" "$SD/audio/beeps_2.wav" "$SD/audio/beeps_3.wav" "$SD/audio/beeps_4.wav" \
    "$SD/audio/beeps_5.wav" "$SD/audio/melody_30.wav" "$SD/audio/stereo_lr.wav" "$SD/audio/music_demo.wav" \
    "$M/libnvaudio.so" "$M/libnvomx.so" "$M/libKD.so" "$M/libEGL.so" "$M/libGLESv2.so" "$M/fake_iomedia" \
    "$M/libusbdi.so.2" "$M/real_session.bin" "$SD/usbprobe" "$SD/ride/supervisor.sh" "$SD/vtest.sh" "$SD/vtest.dat" \
    > "$M/console.txt" 2>&1 || true
python3 tests/rehearsal_check.py "$M/console.txt" "$PLAN"
