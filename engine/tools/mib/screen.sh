#!/bin/ksh
# screen.sh - instruction screens for the person at the car (run 13 on): the
# GEM screen does not come back once left, so the plan shows its own screens.
# A screen is carplayd's demo mode on our own display context (250) with a
# still instruction video (tools/make_instruction_videos.py): no sound, no
# mic, no dongle. "off" (or the next "show") ends it; carplayd switches the
# display back to the car screen when it ends.
#
#   screen.sh show h264/instr_t2_wait.h264 [max_secs]
#   screen.sh off
# If the HMI is not safe to switch (dm_guard.sh), no screen is shown: the cue
# beeps and the printed list still guide the person.

P=/tmp/mcp_screen.pid

off() {
    [ -f $P ] || return 0
    pid=$(cat $P)
    kill $pid 2>/dev/null
    i=0
    while kill -0 $pid 2>/dev/null && [ $i -lt 10 ]; do
        sleep 1
        i=$((i + 1))
    done
    kill -9 $pid 2>/dev/null
    rm -f $P
}

case "$1" in
show)
    off
    if ! ksh ./dm_guard.sh > /tmp/mcp_screen_guard.txt 2>&1; then
        echo "screen: not shown ($(tail -1 /tmp/mcp_screen_guard.txt))"
        exit 0
    fi
    # -V 0: drawn as in runs 13/14 (proven); the tests try the new display thread
    ./carplayd -o 250 -D "$2" -b 0 -t ${3:-600} -s 0 -m none -A media=none -V 0 > /tmp/mcp_screen.log 2>&1 &
    echo $! > $P
    sleep 4
    echo "screen: $2"
    ;;
off)
    off
    ksh ./back_to_car.sh > /dev/null 2>&1
    echo "screen: off"
    ;;
*)
    echo "usage: screen.sh show video.h264 [secs] | off"
    exit 2
    ;;
esac
exit 0
