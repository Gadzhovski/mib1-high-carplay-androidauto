#!/bin/ksh
# mibcarplay on-car test run (MMX shell). Runs plan.txt with steprun: every
# step has a timeout, its output goes to results_N/<step>.txt, and
# results_N/summary.txt lists every step's result.
#
#   ksh /fs/sda0/mibcarplay/run_tests.sh [plan]      (on the MMX shell; default plan.txt)
#   on -f mmx ksh /fs/sda0/mibcarplay/run_tests.sh   (from the RCC shell)
#
# Pause any video in the media player first. The display test (step s60)
# switches the screen for ~15 s; press MENU/RADIO afterwards if it stays blank.

export PATH=/proc/boot:/bin:/usr/bin:/sbin:/usr/sbin:/mnt/app/armle/bin:/mnt/app/armle/usr/bin:/mnt/app/armle/sbin:/mnt/app/armle/usr/sbin

D=$(cd "$(dirname "$0")" && pwd)
# Started through QNET (e.g. from GEM via /net/mmx/...): use the local path.
case "$D" in
/net/mmx/*) [ -d "${D#/net/mmx}" ] && D=${D#/net/mmx} ;;
esac
SD=${D%/mibcarplay}
mount -uw "$SD" 2>/dev/null   # SD cards are mounted read-only by default

n=1
while [ -e "$D/results_$n" ]; do n=$((n + 1)); done
LOG=$D/results_$n
if ! mkdir -p "$LOG" 2>/dev/null; then
    LOG=/tmp/mibcarplay_results_$n
    mkdir -p "$LOG"
    echo "SD card not writable - logging to $LOG (copy it off before reboot!)"
fi
export MCP_LOG=$LOG
PLAN=${1:-plan.txt}

cd "$D" || exit 1
chmod +x steprun test_proto usbprobe omxdec disptest cpdongle swdec hookctl vidplay pcmtest nvplay carplayd mictest iomplay monitor.sh 2>/dev/null
echo "mibcarplay tests ($PLAN) -> $LOG"
echo "Takes 10-25 minutes (hard limit 25). Lines starting with >>> tell you what to do."
./steprun -v -b 1500 -o "$LOG" "$PLAN" > "$LOG/console.txt" 2>&1 &
pid=$!
# show progress while it runs (GEM shows this output): at once when a step
# starts (its >>> instructions), else again every 30 s
last=; t=0
while kill -0 $pid 2>/dev/null; do
    sleep 2; t=$((t + 2))
    cur=$(cat "$LOG/progress.txt" 2>/dev/null)
    if [ "$cur" != "$last" ] || [ $t -ge 30 ]; then
        echo "$cur"; last=$cur; t=0
    fi
done
# whatever happened, make sure the HMI is on screen again
ksh ./dm_restore.sh "$LOG" > "$LOG/final_restore.txt" 2>&1
tail -1 "$LOG/final_restore.txt"
sync 2>/dev/null
ok=$(grep -c ' exit 0 ' "$LOG/summary.txt" 2>/dev/null)
all=$(grep -c '@@DONE' "$LOG/summary.txt" 2>/dev/null)
cat "$LOG/progress.txt" 2>/dev/null
echo "=== finished: $ok of $all steps exited OK (failures are expected for some tests) ==="
echo "It is now safe to take the SD card out. Bring back: $LOG"
