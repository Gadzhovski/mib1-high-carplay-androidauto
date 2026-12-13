#!/bin/ksh
# ride_install.sh - GEM "Ride: install": the HMI hook in ride mode (install.sh
# with MCP_RIDE=1): CarPlay starts with the car at every start while the SD
# card with mibcarplay/ride/on is in. Safety: 2 starts in a row without the
# HMI coming up -> stock starts (Ride: install again re-enables);
# Ride: off / Hook: uninstall undo it. Then restart the unit.
export PATH=${MCP_PATH:-/proc/boot:/bin:/usr/bin:/sbin:/usr/sbin:/mnt/app/armle/bin:/mnt/app/armle/usr/bin}
if [ -z "${MCP_HOOK:-}" ] && [ ! -d /fs/sda0/mibcarplay ]; then
    exec on -f mmx /bin/ksh /net/mmx/fs/sda0/mibcarplay/hook/ride_install.sh
fi
H=${MCP_HOOK:-/fs/sda0/mibcarplay/hook}
export MCP_RIDE=1
. "$(dirname "$0")/install.sh"
