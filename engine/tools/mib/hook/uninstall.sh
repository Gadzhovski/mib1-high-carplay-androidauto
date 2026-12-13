#!/bin/ksh
# uninstall.sh - remove the mibcp HMI hook: restores the original lsd.sh and
# deletes /mnt/app/eso/hmi/lsd/mibcp. Then restart the unit.

export PATH=${MCP_PATH:-/proc/boot:/bin:/usr/bin:/sbin:/usr/sbin:/mnt/app/armle/bin:/mnt/app/armle/usr/bin}
if [ -z "${MCP_HOOK:-}" ] && [ ! -d /fs/sda0/mibcarplay ]; then
    exec on -f mmx /bin/ksh /net/mmx/fs/sda0/mibcarplay/hook/uninstall.sh
fi
H=${MCP_HOOK:-/fs/sda0/mibcarplay/hook}
L=${MCP_LSD:-/mnt/app/eso/hmi/lsd}
APP=${MCP_APP:-/mnt/app}
# the unit's own crash reporter (dumper) keeps crash dumps of programs here
CORE=${MCP_CORE:-/mnt/ota/system/core}

same() { [ -f "$1" ] && [ -f "$2" ] && [ "$(cat "$1")" = "$(cat "$2")" ]; }
# record what ran on the card (GEM may show another script's output after an error)
act() { mount -uw ${MCP_SD:-/fs/sda0} 2>/dev/null; echo "$(date 2>/dev/null) $*" >> $H/actions.log 2>/dev/null; }

echo "phone hook: remove"
act "uninstall started"
# the fingerprint helper (mibcarplay/mibpatch), from RAM
MP=${MCP_MIBPATCH:-/tmp/mcp_mibpatch}
if [ -z "${MCP_MIBPATCH:-}" ]; then
    cp $H/../mibpatch $MP 2>/dev/null && chmod 755 $MP || { echo "=== mibcarplay/mibpatch missing on the SD card ==="; act "uninstall FAILED: no mibpatch"; exit 1; }
fi
mount -uw $APP || { echo "=== cannot make $APP writable ==="; act "uninstall FAILED: $APP not writable"; exit 1; }
ID=$($MP id $L/lsd.sh lsd.sh 2>/dev/null)
FW=${ID#* }
restored() { [ "$($MP id $L/lsd.sh lsd.sh 2>/dev/null)" = "original $FW" ]; }
case "$ID" in
    "original "*) echo "lsd.sh is already the original" ;;
    "patched "*|"older "*)
        rm -f $L/lsd.sh.mibcp_new
        if [ "$($MP id $L/lsd.sh.mibcp_orig lsd.sh 2>/dev/null)" = "original $FW" ]; then
            cp $L/lsd.sh.mibcp_orig $L/lsd.sh.mibcp_new; how="the kept original"
        else   # no (good) kept copy: our patch undone, checked by fingerprint
            $MP unmake $L/lsd.sh $L/lsd.sh.mibcp_new > /dev/null; how="our patch undone"
        fi
        [ "$($MP id $L/lsd.sh.mibcp_new lsd.sh 2>/dev/null)" = "original $FW" ] &&
            chmod 755 $L/lsd.sh.mibcp_new && mv $L/lsd.sh.mibcp_new $L/lsd.sh && restored ||
            { echo "=== restoring lsd.sh FAILED (mibcp/disabled set instead) ==="; rm -f $L/lsd.sh.mibcp_new; touch $L/mibcp/disabled; sync; act "uninstall FAILED: lsd.sh not restored, hook disabled"; exit 1; }
        rm -f $L/lsd.sh.mibcp_orig
        echo "original lsd.sh restored ($how)" ;;
    *) echo "lsd.sh is not one we know - left as it is" ;;
esac
rm -f $L/lsd.sh.mibcp_new   # a left-over of an interrupted install
rm -f $L/mibcp/mibcp.jar $L/mibcp/bundles.properties $L/mibcp/disabled $L/mibcp/armed \
      $L/mibcp/ride $L/mibcp/ride_fails $L/mibcp/ride_ok.sh
mount -uw ${MCP_SD:-/fs/sda0} 2>/dev/null; rm -f $H/../ride/on   # the card's ride switch
rmdir $L/mibcp 2>/dev/null || { [ -n "$L" ] && rm -r "$L/mibcp" 2>/dev/null; }
sync
mount -ur $APP 2>/dev/null
# crash dumps of OUR program only (carplayd.*.core.gz, written by the unit's
# dumper when carplayd crashed): kept on the card, deleted from the unit only
# when the card copy is identical; nothing else in that folder is touched
identical() {
    if command -v cmp > /dev/null 2>&1; then cmp -s "$1" "$2"; return; fi
    a=$(ls -ln "$1" 2>/dev/null | awk '{print $5}'); b=$(ls -ln "$2" 2>/dev/null | awk '{print $5}')
    [ -n "$a" ] && [ "$a" = "$b" ]
}
for c in $CORE/carplayd.core $CORE/carplayd.core.gz $CORE/carplayd.[0-9]*.core $CORE/carplayd.[0-9]*.core.gz; do
    [ -f "$c" ] || continue
    mkdir -p $H/cores 2>/dev/null
    n=${c##*/}
    if cp "$c" "$H/cores/$n" 2>/dev/null && identical "$c" "$H/cores/$n"; then
        rm -f "$c" && echo "crash dump $n kept on the card, removed from the unit" && act "crash dump $n saved to card, removed"
    else
        echo "crash dump $n: card copy failed - left on the unit"
        act "crash dump $n NOT removed (copy failed)"
    fi
done
sync
if case "$($MP id $L/lsd.sh lsd.sh 2>/dev/null)" in "original "*) true ;; *) false ;; esac && [ ! -d $L/mibcp ]; then act "uninstall done: original lsd.sh, mibcp removed"; else act "uninstall INCOMPLETE"; fi
echo "=== UNINSTALLED - restart: power knob ~10 s ==="
