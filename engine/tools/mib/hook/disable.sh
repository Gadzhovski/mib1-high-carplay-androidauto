#!/bin/ksh
# enable.sh / disable.sh - without uninstalling: enable arms the installed hook
# for the next start only (mibcp/armed, deleted by lsd.sh at that start);
# disable removes armed and sets mibcp/disabled. Restart after.
export PATH=${MCP_PATH:-/proc/boot:/bin:/usr/bin:/sbin:/usr/sbin:/mnt/app/armle/bin:/mnt/app/armle/usr/bin}
if [ -z "${MCP_HOOK:-}" ] && [ ! -d /fs/sda0/mibcarplay ]; then
    exec on -f mmx /bin/ksh /net/mmx/fs/sda0/mibcarplay/hook/${0##*/}
fi
H=${MCP_HOOK:-/fs/sda0/mibcarplay/hook}
L=${MCP_LSD:-/mnt/app/eso/hmi/lsd}
APP=${MCP_APP:-/mnt/app}
# record what ran on the card (GEM may show another script's output after an error)
act() { mount -uw ${MCP_SD:-/fs/sda0} 2>/dev/null; echo "$(date 2>/dev/null) $*" >> $H/actions.log 2>/dev/null; }
[ -d $L/mibcp ] || { echo "hook is not installed"; act "${0##*/}: hook not installed"; exit 1; }
mount -uw $APP
case ${0##*/} in
enable.sh) rm -f $L/mibcp/disabled; touch $L/mibcp/armed
    [ -f $L/mibcp/armed ] && echo "=== hook ARMED for the next start only - restart the unit ===" || echo "=== enable FAILED ===" ;;
*) touch $L/mibcp/disabled; rm -f $L/mibcp/armed; echo "=== hook DISABLED - restart the unit ===" ;;
esac
sync
act "${0##*/} done: armed=$([ -f $L/mibcp/armed ] && echo yes || echo no) disabled=$([ -f $L/mibcp/disabled ] && echo yes || echo no)"
mount -ur $APP 2>/dev/null
