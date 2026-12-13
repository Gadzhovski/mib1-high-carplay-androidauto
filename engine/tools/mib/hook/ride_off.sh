#!/bin/ksh
# ride_off.sh - GEM "Ride: off": no more CarPlay at every start (the hook stays
# installed for GEM tests: Hook: enable / Hook: test). Removes mibcp/ride and
# the card's ride switch. Then restart the unit.
export PATH=${MCP_PATH:-/proc/boot:/bin:/usr/bin:/sbin:/usr/sbin:/mnt/app/armle/bin:/mnt/app/armle/usr/bin}
if [ -z "${MCP_HOOK:-}" ] && [ ! -d /fs/sda0/mibcarplay ]; then
    exec on -f mmx /bin/ksh /net/mmx/fs/sda0/mibcarplay/hook/ride_off.sh
fi
H=${MCP_HOOK:-/fs/sda0/mibcarplay/hook}
L=${MCP_LSD:-/mnt/app/eso/hmi/lsd}
APP=${MCP_APP:-/mnt/app}
mount -uw ${MCP_SD:-/fs/sda0} 2>/dev/null
echo "$(date 2>/dev/null) ride off started" >> $H/actions.log 2>/dev/null
rm -f $H/../ride/on
mount -uw $APP || { echo "=== FAILED: $APP not writable ==="; echo "(the card switch is off: the phone does not start)"; exit 1; }
rm -f $L/mibcp/ride $L/mibcp/ride_fails $L/mibcp/ride_ok.sh
sync
mount -ur $APP 2>/dev/null
if [ -f $L/mibcp/ride ]; then
    echo "=== PAUSE FAILED ==="; echo "(the card switch is off: the phone does not start)"
    echo "$(date 2>/dev/null) ride off FAILED" >> $H/actions.log 2>/dev/null
    exit 1
fi
echo "$(date 2>/dev/null) ride off done" >> $H/actions.log 2>/dev/null
echo "=== RIDE MODE OFF - restart the unit ==="
echo "Remove takes the hook out completely."
