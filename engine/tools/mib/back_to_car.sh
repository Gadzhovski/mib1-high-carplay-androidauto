#!/bin/ksh
# back_to_car.sh - after a CarPlay/own-screen step: if the hook saw our context
# (250) as the last active one, switch back to the HMI's last context. Never
# switches when the car screen is already active (run 4 crash).
DMRC=${DMRC:-/eso/bin/apps/DMRCClient}
LOG=${MCP_HOOKLOG:-/tmp/mibcp.log}
last=$(grep "DM_ACTIVE_CONTEXT" $LOG 2>/dev/null | tail -1 | awk '{print $3}')
prev=$(grep "DM_ACTIVE_CONTEXT" $LOG 2>/dev/null | awk '$3 != 250 {c = $3} END {print c}')
if [ "$last" = 250 ]; then
    $DMRC -sc ${prev:-0} >/dev/null 2>&1
    echo "RESULT our screen was still active - switched back to context ${prev:-0}"
else
    echo "RESULT car screen active (context ${last:-unknown}) - nothing switched"
fi
