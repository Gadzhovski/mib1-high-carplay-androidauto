#!/bin/ksh
# install.sh - install the mibcp HMI hook (CarPlay screen/touch/audio via the
# HMI's MirrorLink app). Started from GEM: =>m.i.b.<= -> mibcarplay ->
# "Hook: install". Takes a few seconds; then restart the unit.
#
# Changes on the unit (all in /mnt/app/eso/hmi/lsd, undone by uninstall.sh):
#   lsd.sh            gets the mibcp block (only if it is byte-identical to
#                     the S1054 original we know; else nothing is changed)
#   lsd.sh.mibcp_orig copy of the original lsd.sh
#   mibcp/            mibcp.jar + bundles.properties (original + bundle 97)
#   mibcp/armed       the hook is used for the NEXT START ONLY: lsd.sh deletes
#                     armed before the HMI starts, so every later start (also
#                     after a crash or watchdog reset) is stock. Hook: enable
#                     arms it again for one more start.
# Ride mode (ride_install.sh -> MCP_RIDE=1): instead of armed,
#   mibcp/ride        the hook at every start while the SD card has
#                     mibcarplay/ride/on (Ride: off / uninstall remove it)
#   mibcp/ride_ok.sh  confirms each start (HMI up) and starts CarPlay from the card
#   mibcp/ride_fails  unconfirmed starts in a row (2 -> stock starts)
# The start file is recognised by its fingerprint (mibcarplay/mibpatch, built
# from mibcarplay/tools/mib/hook/known_firmwares.txt): only a known original is
# patched, the patched file is made on the unit from the unit's own original and
# must have exactly the expected fingerprint; no Volkswagen file is on the card.

export PATH=${MCP_PATH:-/proc/boot:/bin:/usr/bin:/sbin:/usr/sbin:/mnt/app/armle/bin:/mnt/app/armle/usr/bin}
if [ -z "${MCP_HOOK:-}" ] && [ ! -d /fs/sda0/mibcarplay ]; then
    exec on -f mmx /bin/ksh /net/mmx/fs/sda0/mibcarplay/hook/install.sh
fi
H=${MCP_HOOK:-/fs/sda0/mibcarplay/hook}
L=${MCP_LSD:-/mnt/app/eso/hmi/lsd}
APP=${MCP_APP:-/mnt/app}

same() { [ -f "$1" ] && [ -f "$2" ] && [ "$(cat "$1")" = "$(cat "$2")" ]; }
# record what ran on the card (GEM may show another script's output after an error)
act() { mount -uw ${MCP_SD:-/fs/sda0} 2>/dev/null; echo "$(date 2>/dev/null) $*" >> $H/actions.log 2>/dev/null; }
fail() { echo "=== INSTALL FAILED: $* ==="; echo "Nothing else was changed. The unit is safe to use."; act "install FAILED: $*"; exit 1; }

echo "phone hook: install"
act "install started"
RIDE=${MCP_RIDE:-0}
for f in mibcp.jar ride_ok.sh; do
    [ -f $H/$f ] || fail "$H/$f missing on the SD card"
done
# the fingerprint helper, run from RAM (pulling the card cannot stop it halfway)
MP=${MCP_MIBPATCH:-/tmp/mcp_mibpatch}
if [ -z "${MCP_MIBPATCH:-}" ]; then
    cp $H/../mibpatch $MP 2>/dev/null && chmod 755 $MP || fail "mibcarplay/mibpatch missing on the SD card"
fi
mount -uw /fs/sda0 2>/dev/null
mkdir -p $H/backup
cp $L/lsd.sh $H/backup/lsd.sh.car 2>/dev/null     # for analysis on the PC (stays on this card)

# what the unit's start file is: an original we know, ours (current or earlier), or unknown
ID=$($MP id $L/lsd.sh lsd.sh 2>/dev/null)
FW=${ID#* }
case "$ID" in
    "original "*) echo "lsd.sh is the known original of $FW: OK" ;;
    "patched "*)  echo "lsd.sh is already patched (updating the jar only)" ;;
    "older "*)    echo "lsd.sh has an earlier hook version: updating it"
                  act "install: updating the earlier hook version ($FW)" ;;
    *) fail "lsd.sh on the unit is not the expected original - this software version is not supported yet (copied to hook/backup/lsd.sh.car for checking)" ;;
esac
set -- $($MP firmware $FW 2>/dev/null)
case "$3" in
    driven) echo "software $FW ($1, $2): tested in a car" ;;
    *) echo "software $FW ($1, $2): checked against this tool, not yet tested in a car" ;;
esac

mount -uw $APP || fail "cannot make $APP writable"
mkdir -p $L/mibcp || fail "mkdir $L/mibcp"
cp $H/mibcp.jar $L/mibcp/mibcp.jar || fail "copy to $L/mibcp"
# our bundles.properties: the unit's own + bundle 97, checked by fingerprint
$MP make bundles.properties $L/config/target/bundles.properties $L/mibcp/bundles.properties > /dev/null ||
    fail "bundles.properties of this unit not known - not changed"
case "$($MP id $L/mibcp/bundles.properties bundles.properties 2>/dev/null)" in "patched "*) ;; *) fail "verify bundles.properties" ;; esac
[ "$(ls -l $H/mibcp.jar | awk '{print $5}')" = "$(ls -l $L/mibcp/mibcp.jar | awk '{print $5}')" ] || fail "verify mibcp.jar size"
rm -f $L/mibcp/disabled
if [ "$RIDE" = 1 ]; then
    cp $H/ride_ok.sh $L/mibcp/ride_ok.sh && same $H/ride_ok.sh $L/mibcp/ride_ok.sh || fail "copy ride_ok.sh"
    echo 0 > $L/mibcp/ride_fails && touch $L/mibcp/ride && [ -f $L/mibcp/ride ] || fail "set ride mode"
    rm -f $L/mibcp/armed
    echo "hook files copied and verified"
    echo "ride mode: the hook at every start while the card is in"
else
    touch $L/mibcp/armed && [ -f $L/mibcp/armed ] || fail "arm the hook"
    echo "hook files copied and verified, armed for the next start only"
fi

case "$ID" in
    "original "*) # keep the unit's own original (again: a newer software has a new one)
        cp $L/lsd.sh $L/lsd.sh.mibcp_orig || fail "backup lsd.sh" ;;
    "older "*) # the kept original, or our earlier file undone (both checked by fingerprint)
        [ "$($MP id $L/lsd.sh.mibcp_orig lsd.sh 2>/dev/null)" = "original $FW" ] ||
            $MP unmake $L/lsd.sh $L/lsd.sh.mibcp_orig > /dev/null || fail "the original lsd.sh cannot be recovered - nothing changed" ;;
esac
if [ "${ID%% *}" != patched ]; then
    [ "$($MP id $L/lsd.sh.mibcp_orig lsd.sh 2>/dev/null)" = "original $FW" ] || fail "verify lsd.sh backup"
    rm -f $L/lsd.sh.mibcp_new
    $MP make lsd.sh $L/lsd.sh.mibcp_orig $L/lsd.sh.mibcp_new > /dev/null || fail "make the patched lsd.sh"
    [ "$($MP id $L/lsd.sh.mibcp_new lsd.sh 2>/dev/null)" = "patched $FW" ] || { rm -f $L/lsd.sh.mibcp_new; fail "verify patched lsd.sh"; }
    chmod 755 $L/lsd.sh.mibcp_new
    mv $L/lsd.sh.mibcp_new $L/lsd.sh || { rm -f $L/lsd.sh.mibcp_new; fail "replace lsd.sh"; }
    [ "$($MP id $L/lsd.sh lsd.sh 2>/dev/null)" = "patched $FW" ] || fail "verify lsd.sh after replace"
    echo "lsd.sh patched (original kept as lsd.sh.mibcp_orig)"
fi
sync
mount -ur $APP 2>/dev/null
if [ "$RIDE" = 1 ]; then
    mount -uw ${MCP_SD:-/fs/sda0} 2>/dev/null
    mkdir -p $H/../ride && echo "ride mode switch (Install)" > $H/../ride/on || fail "write the card's ride switch"
    act "ride install done: RIDE MODE INSTALLED"
    echo "=== RIDE MODE INSTALLED - restart: power knob ~10 s ==="
    echo "From now on the phone starts with the car while the card is in."
    echo "Card out = stock car. Undo: Pause, or Remove."
else
    act "install done: INSTALLED, armed for the next start"
    echo "=== INSTALLED - restart: power knob ~10 s ==="
    echo "The hook runs for that one start only; the start after it is stock again."
    echo "To undo completely: Remove."
fi
