#!/bin/ksh
# monitor.sh - health log for the car tests, written to the SD card every 2 s
# and synced, so it survives a crash or a forced restart (run 7: the blank
# screen left no log). Per line: seconds, servicemgr / HMI (j9) / carplayd
# alive, last display context the hook saw; every 10 s the HMI screenshot size
# (> 10 KB = a picture, ~3 KB = black). Synced every ~6 s, hook log copied every
# ~30 s (run 8: syncing and copying every 2 s slowed the whole unit down).
#
#   monitor.sh LOGDIR [SECONDS]      (plan_hook.txt starts it in the background)

L=${1:-/tmp}; T=${2:-900}
DMRC=${DMRC:-/eso/bin/apps/DMRCClient}
OUT=$L/monitor.txt
n=0
echo "# t servicemgr hmi carplayd context shot_bytes" >> $OUT
while [ $SECONDS -lt $T ]; do
    p=$(pidin arg 2>/dev/null)
    sm=0; j9=0; cp=0
    case "$p" in *servicemgrmibhigh*) sm=1 ;; esac
    case "$p" in */j9\ *) j9=1 ;; esac
    case "$p" in *carplayd*) cp=1 ;; esac
    ctx=$(grep "DM_ACTIVE_CONTEXT" /tmp/mibcp.log 2>/dev/null | tail -1 | awk '{print $3}')
    shot=-
    if [ $((n % 5)) -eq 0 ]; then
        rm -f /tmp/mon_shot.png
        $DMRC -ts /tmp/mon_shot.png >/dev/null 2>&1
        shot=$(ls -l /tmp/mon_shot.png 2>/dev/null | awk '{print $5}')
    fi
    echo "$SECONDS $sm $j9 $cp ${ctx:--} ${shot:--}" >> $OUT
    [ $((n % 15)) -eq 0 ] && cp /tmp/mibcp.log $L/hook_log_live.txt 2>/dev/null
    [ $((n % 3)) -eq 0 ] && sync
    n=$((n + 1))
    sleep 2
done
