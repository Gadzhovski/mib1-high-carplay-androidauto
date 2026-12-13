#!/bin/ksh
# status.sh - GEM entry "Hook: status": shows (and records in hook/actions.log)
# what is installed on the unit. Changes nothing on the unit.

export PATH=${MCP_PATH:-/proc/boot:/bin:/usr/bin:/sbin:/usr/sbin:/mnt/app/armle/bin:/mnt/app/armle/usr/bin}
if [ -z "${MCP_HOOK:-}" ] && [ ! -d /fs/sda0/mibcarplay ]; then
    exec on -f mmx /bin/ksh /net/mmx/fs/sda0/mibcarplay/hook/status.sh
fi
H=${MCP_HOOK:-/fs/sda0/mibcarplay/hook}
L=${MCP_LSD:-/mnt/app/eso/hmi/lsd}
BOOT=${MCP_BOOT:-/tmp/mibcp_boot}

same() { [ -f "$1" ] && [ -f "$2" ] && [ "$(cat "$1")" = "$(cat "$2")" ]; }
# record what ran on the card (GEM may show another script's output after an error)
act() { mount -uw ${MCP_SD:-/fs/sda0} 2>/dev/null; echo "$(date 2>/dev/null) $*" >> $H/actions.log 2>/dev/null; }

echo "phone hook: status"
MP=${MCP_MIBPATCH:-/tmp/mcp_mibpatch}
[ -n "${MCP_MIBPATCH:-}" ] || { cp $H/../mibpatch $MP 2>/dev/null && chmod 755 $MP; }
ID=$($MP id $L/lsd.sh lsd.sh 2>/dev/null)
case "$ID" in
    "original "*) lsd=original ;;
    "patched "*) lsd=patched ;;
    "older "*) lsd=older ;;
    *) lsd=unknown ;;
esac
files=no; armed=no; disabled=no; ride=no; fails=-; sw=no
[ -f $L/mibcp/mibcp.jar ] && files=yes
[ -f $L/mibcp/armed ] && armed=yes
[ -f $L/mibcp/disabled ] && disabled=yes
[ -f $L/mibcp/ride ] && ride=yes && fails=$(cat $L/mibcp/ride_fails 2>/dev/null)
[ -f $H/../ride/on ] && sw=yes
now=$(cat $BOOT 2>/dev/null)
echo "  lsd.sh:              $lsd${ID:+ (${ID#* })}"
echo "  hook files:          $files"
echo "  armed (next start):  $armed"
echo "  disabled:            $disabled"
echo "  ride mode:           $ride (failed starts: ${fails:-0}, card switch: $sw)"
[ -f /tmp/mibcp_ride.log ] && while IFS= read -r l; do echo "  $l"; done < /tmp/mibcp_ride.log   # (no sed on the unit)
echo "  this start:          ${now:-hook not used}"
if [ $lsd = original ] && [ $files = no ]; then
    state="ORIGINAL - hook not installed"
elif [ $lsd = patched ] && [ $ride = yes ] && [ $disabled = no ] && [ "${fails:-0}" -ge 2 ] 2>/dev/null; then
    state="RIDE MODE PAUSED - 2 failed starts; Install again"
elif [ $lsd = patched ] && [ $ride = yes ] && [ $disabled = no ]; then
    state="RIDE MODE - phone at every start (card switch: $sw)"
elif [ $lsd = patched ] && [ $armed = yes ] && [ $disabled = no ]; then
    state="INSTALLED - hook will run at the NEXT start only"
elif [ $lsd = patched ]; then
    state="INSTALLED - switched off (every start is stock)"
elif [ $lsd = older ]; then
    state="EARLIER hook version - Install updates it"
elif [ $lsd = unknown ]; then
    state="UNKNOWN lsd.sh - do not install"
else
    state="PARTLY installed - run Remove"
fi
echo "=== STATUS: $state ==="
act "status: $state (lsd=$lsd files=$files armed=$armed disabled=$disabled ride=$ride fails=${fails:-0} switch=$sw now=${now:-none})"
