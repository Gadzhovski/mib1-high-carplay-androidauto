#!/bin/ksh
# dm_restore.sh - bring the HMI back on screen after a display test.
#
# disptest switches the display manager to its own context (250). When it
# exits, that context stays active and the screen is black; the HMI does not
# switch back by itself (DMRCClient cannot read the active context either).
# This switches to the HMI's contexts one by one (all contain displayable 16,
# the HMI) and checks each with a screenshot: a black screen gives a ~3 KB PNG,
# the HMI ~70 KB.
#
#   dm_restore.sh [logdir]

DMRC=${DMRC:-/eso/bin/apps/DMRCClient}
LOG=${1:-/tmp}
SHOT=$LOG/shot_restore.png

# HMI already on screen: do not touch the display manager at all (run 4:
# needless context switches were followed by a servicemgr crash)
rm -f "$SHOT"
$DMRC -ts "$SHOT" >/dev/null 2>&1
size=$(ls -l "$SHOT" 2>/dev/null | awk '{print $5}')
if [ -n "$size" ] && [ "$size" -gt 10000 ]; then
    echo "RESULT HMI already on screen ($size bytes) - nothing switched"
    exit 0
fi

for c in 0 1 2 3 9; do
    $DMRC -sc $c >/dev/null 2>&1
    sleep 1
    rm -f "$SHOT"
    $DMRC -ts "$SHOT" >/dev/null 2>&1
    size=$(ls -l "$SHOT" 2>/dev/null | awk '{print $5}')
    echo "context $c: screenshot ${size:-missing} bytes"
    if [ -n "$size" ] && [ "$size" -gt 10000 ]; then
        echo "RESULT HMI restored with context $c"
        exit 0
    fi
done
echo "RESULT HMI not restored - press MENU/RADIO or restart the unit (hold power 10 s)"
exit 1
