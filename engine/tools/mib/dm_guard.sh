#!/bin/ksh
# dm_guard.sh - check the HMI is safe for the next display test.
#
# Run 4: switching to context 250 while it was already active was followed by a
# crash of servicemgrmibhigh; ~50 s later its watchdog reset the HMI (black
# screen until a reboot). Display tests run only while servicemgr is alive and
# the HMI is on screen (screenshot > 10 KB, see dm_restore.sh).
#
#   dm_guard.sh

DMRC=${DMRC:-/eso/bin/apps/DMRCClient}
SHOT=/tmp/shot_guard.png

case "$(pidin arg 2>/dev/null)" in
*servicemgrmibhigh*) ;;
*)  echo "RESULT servicemgr DEAD - skipping display test (restart the unit after the run)"
    exit 1 ;;
esac
rm -f "$SHOT"
$DMRC -ts "$SHOT" >/dev/null 2>&1
size=$(ls -l "$SHOT" 2>/dev/null | awk '{print $5}')
rm -f "$SHOT"
# black = ~2.6 KB (run 9); the green GEM menu = 4.9-8.4 KB (run 10: a 10 KB
# limit took GEM for black and skipped both demos)
if [ -z "$size" ] || [ "$size" -le 3500 ]; then
    echo "RESULT HMI not on screen (screenshot ${size:-missing} bytes) - skipping display test"
    exit 1
fi
echo "RESULT servicemgr alive, HMI on screen"
exit 0
