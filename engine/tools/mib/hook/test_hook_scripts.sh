#!/bin/sh
# PC test of install.sh / uninstall.sh / disable.sh / enable.sh in a sandbox
# (fake /mnt/app and SD card, stand-in mount/on). Usage: MCP_MIBPATCH=<host mibpatch>
# test_hook_scripts.sh workdir hookfw_dir (the unit's originals and our patched
# files: test inputs - the card only has our jar and scripts)
set -u
W=$1; F=$2
HERE=$(cd "$(dirname "$0")" && pwd)
SH=$(command -v ksh || command -v bash)
fails=0
check() { if eval "$2"; then echo "PASS $1"; else echo "FAIL $1"; fails=$((fails+1)); fi; }
setup() {
    rm -rf "$W"; mkdir -p "$W/bin" "$W/sd/mibcarplay/hook" "$W/app/eso/hmi/lsd"
    printf '#!/bin/sh\nexit 0\n' > "$W/bin/mount"; chmod +x "$W/bin/mount"
    mkdir -p "$W/app/eso/hmi/lsd/config/target"
    cp "$F/lsd.sh.orig" "$W/app/eso/hmi/lsd/lsd.sh"
    cp "$F/bundles.properties.orig" "$W/app/eso/hmi/lsd/config/target/bundles.properties"
    echo jar > "$W/sd/mibcarplay/hook/mibcp.jar"
    cp "$HERE/ride_ok.sh" "$W/sd/mibcarplay/hook/"
}
run() {  # script
    env MCP_PATH="$W/bin:$PATH" MCP_CORE="$W/core" MCP_SD="$W/sd" MCP_HOOK="$W/sd/mibcarplay/hook" MCP_LSD="$W/app/eso/hmi/lsd" MCP_APP="$W/app" MCP_BOOT="$W/boot" \
        $SH "$HERE/$1" > "$W/out.txt" 2>&1; echo $? > "$W/rc.txt"
}
L=; H=
setup; L=$W/app/eso/hmi/lsd; H=$W/sd/mibcarplay/hook

run install.sh
check "install exit 0" '[ "$(cat $W/rc.txt)" = 0 ]'
check "lsd.sh patched" 'cmp -s $L/lsd.sh $F/lsd.sh.patched'
check "original kept" 'cmp -s $L/lsd.sh.mibcp_orig $F/lsd.sh.orig'
check "jar + bundles installed" 'cmp -s $L/mibcp/mibcp.jar $H/mibcp.jar && cmp -s $L/mibcp/bundles.properties $F/bundles.properties'
check "car lsd.sh copied to SD" 'cmp -s $H/backup/lsd.sh.car $F/lsd.sh.orig'
check "message says restart" 'grep -q "INSTALLED" $W/out.txt'
check "install arms the next start only" '[ -f $L/mibcp/armed ]'
check "install recorded on the card" 'grep -q "install started" $H/actions.log && grep -q "install done: INSTALLED" $H/actions.log'
run status.sh
check "status: installed, next start" 'grep -q "STATUS: INSTALLED - hook will run at the NEXT start only" $W/out.txt'
echo "mibcp: hook used for this start" > $W/boot; rm -f $L/mibcp/armed
run status.sh
check "status: armed used up -> switched off, shows this start" 'grep -q "STATUS: INSTALLED - switched off" $W/out.txt && grep -q "this start: *mibcp: hook used" $W/out.txt'
rm -f $W/boot; touch $L/mibcp/armed

run install.sh
check "re-install exit 0" '[ "$(cat $W/rc.txt)" = 0 ] && grep -q "already patched" $W/out.txt'
check "still patched" 'cmp -s $L/lsd.sh $F/lsd.sh.patched'

run disable.sh
check "disable creates flag" '[ -f $L/mibcp/disabled ]'
check "disable disarms" '[ ! -f $L/mibcp/armed ]'
run enable.sh
check "enable removes flag" '[ ! -f $L/mibcp/disabled ]'
check "enable arms one start" '[ -f $L/mibcp/armed ] && grep -q ARMED $W/out.txt'

mkdir -p $W/core
echo dump1 > $W/core/carplayd.1.core.gz; echo dump2 > $W/core/carplayd.2.core.gz
echo other > $W/core/io-media-nvidia.1.core.gz; echo other > $W/core/notes.txt
run uninstall.sh
check "uninstall exit 0" '[ "$(cat $W/rc.txt)" = 0 ]'
check "uninstall: carplayd crash dumps on the card, identical" '[ "$(cat $H/cores/carplayd.1.core.gz)" = dump1 ] && [ "$(cat $H/cores/carplayd.2.core.gz)" = dump2 ] && [ ! -f $H/cores/io-media-nvidia.1.core.gz ]'
check "uninstall: carplayd dumps removed from the unit, others untouched" '[ ! -f $W/core/carplayd.1.core.gz ] && [ ! -f $W/core/carplayd.2.core.gz ] && [ -f $W/core/io-media-nvidia.1.core.gz ] && [ -f $W/core/notes.txt ]'
check "original lsd.sh restored" 'cmp -s $L/lsd.sh $F/lsd.sh.orig'
check "mibcp dir removed" '[ ! -d $L/mibcp ]'
check "backup removed" '[ ! -f $L/lsd.sh.mibcp_orig ]'
check "uninstall leaves only the original" '[ "$(ls $L | xargs)" = "config lsd.sh" ]'
check "uninstall recorded on the card" 'grep -q "uninstall done: original lsd.sh, mibcp removed" $H/actions.log'
run status.sh
check "status: original after uninstall" 'grep -q "STATUS: ORIGINAL - hook not installed" $W/out.txt && grep -q "status: ORIGINAL" $H/actions.log'
check "status changes nothing" 'cmp -s $L/lsd.sh $F/lsd.sh.orig && [ "$(ls $L | xargs)" = "config lsd.sh" ]'

# ride mode: install, status, a paused ride, off, install again, uninstall removes all
setup
run ride_install.sh
check "ride install exit 0" '[ "$(cat $W/rc.txt)" = 0 ] && grep -q "RIDE MODE INSTALLED" $W/out.txt'
check "ride: lsd.sh patched, original kept" 'cmp -s $L/lsd.sh $F/lsd.sh.patched && cmp -s $L/lsd.sh.mibcp_orig $F/lsd.sh.orig'
check "ride: marker, count 0, confirm script; not armed" '[ -f $L/mibcp/ride ] && [ "$(cat $L/mibcp/ride_fails)" = 0 ] && cmp -s $L/mibcp/ride_ok.sh $H/ride_ok.sh && [ ! -f $L/mibcp/armed ]'
check "ride: the card's switch made" '[ -f $W/sd/mibcarplay/ride/on ]'
run status.sh
check "status: ride mode" 'grep -q "STATUS: RIDE MODE - phone at every start" $W/out.txt'
echo 2 > $L/mibcp/ride_fails
run status.sh
check "status: ride paused after 2 unconfirmed starts" 'grep -q "STATUS: RIDE MODE PAUSED" $W/out.txt'
run ride_install.sh
check "ride install again: count back to 0" '[ "$(cat $L/mibcp/ride_fails)" = 0 ]'
run ride_off.sh
check "ride off: marker, count, script and card switch gone; hook still installed" '[ "$(cat $W/rc.txt)" = 0 ] && [ ! -f $L/mibcp/ride ] && [ ! -f $L/mibcp/ride_fails ] && [ ! -f $L/mibcp/ride_ok.sh ] && [ ! -f $W/sd/mibcarplay/ride/on ] && [ -f $L/mibcp/mibcp.jar ]'
run ride_install.sh
run uninstall.sh
check "uninstall after ride: original only, card switch gone" 'cmp -s $L/lsd.sh $F/lsd.sh.orig && [ "$(ls $L | xargs)" = "config lsd.sh" ] && [ ! -f $W/sd/mibcarplay/ride/on ]'

# unexpected lsd.sh: nothing may change
setup
echo "# changed by someone" >> $L/lsd.sh; cp $L/lsd.sh $W/before.sh
run install.sh
check "unknown lsd.sh refused" '[ "$(cat $W/rc.txt)" = 1 ] && grep -q "not the expected original" $W/out.txt'
check "unknown lsd.sh untouched" 'cmp -s $L/lsd.sh $W/before.sh && [ ! -d $L/mibcp ]'
check "refusal recorded on the card" 'grep -q "install FAILED" $H/actions.log'
run status.sh
check "status: unknown lsd.sh flagged" 'grep -q "STATUS: UNKNOWN lsd.sh" $W/out.txt'

# an earlier version of our patched lsd.sh on the unit (ride mode of 2026-11-04):
# Status names it, Install updates it, Remove gives back the original
# (only where earlier versions of ours exist: S1054)
if ls "$F"/lsd.sh.patched.prev-* > /dev/null 2>&1; then
setup
P=$(ls "$F"/lsd.sh.patched.prev-* | head -1)
cp $F/lsd.sh.orig $L/lsd.sh.mibcp_orig; cp "$P" $L/lsd.sh
mkdir -p $L/mibcp; echo oldjar > $L/mibcp/mibcp.jar; cp $F/bundles.properties $L/mibcp/; touch $L/mibcp/ride; echo 0 > $L/mibcp/ride_fails
run status.sh
check "earlier hook version: status names it" 'grep -q "STATUS: EARLIER hook version - Install updates it" $W/out.txt'
run ride_install.sh
check "earlier hook version: install updates it" '[ "$(cat $W/rc.txt)" = 0 ] && grep -q "earlier hook version: updating it" $W/out.txt && cmp -s $L/lsd.sh $F/lsd.sh.patched'
check "earlier hook version: the kept original untouched" 'cmp -s $L/lsd.sh.mibcp_orig $F/lsd.sh.orig'
check "earlier hook version: the new jar" 'cmp -s $L/mibcp/mibcp.jar $H/mibcp.jar && grep -q "updating the earlier hook version" $H/actions.log'
run uninstall.sh
check "earlier hook version: remove after the update -> the original" 'cmp -s $L/lsd.sh $F/lsd.sh.orig && [ "$(ls $L | xargs)" = "config lsd.sh" ]'
# ... also without the kept original: our earlier file undone, checked by fingerprint
setup; cp "$P" $L/lsd.sh
run ride_install.sh
check "earlier hook version without the kept original: the original recovered by fingerprint, then updated" '[ "$(cat $W/rc.txt)" = 0 ] && cmp -s $L/lsd.sh.mibcp_orig $F/lsd.sh.orig && cmp -s $L/lsd.sh $F/lsd.sh.patched'
run uninstall.sh
check "... and Remove gives back the original" 'cmp -s $L/lsd.sh $F/lsd.sh.orig && [ ! -d $L/mibcp ]'
fi
# Remove without the kept original: our patch undone (checked by fingerprint)
setup; run ride_install.sh; rm -f $L/lsd.sh.mibcp_orig
run uninstall.sh
check "Remove without the kept original: our patch undone, the original back" '[ "$(cat $W/rc.txt)" = 0 ] && cmp -s $L/lsd.sh $F/lsd.sh.orig && [ ! -d $L/mibcp ]'
# a damaged kept original is not used: our patch undone instead
setup; run ride_install.sh; echo "# damaged" >> $L/lsd.sh.mibcp_orig
run uninstall.sh
check "Remove with a damaged kept original: not used, our patch undone" 'cmp -s $L/lsd.sh $F/lsd.sh.orig'
# without the helper on the card nothing is changed
setup; MCP_MIBPATCH_SAVE=$MCP_MIBPATCH; export MCP_MIBPATCH=/nonexistent
run install.sh
check "install: helper missing -> refused, start file untouched" '[ "$(cat $W/rc.txt)" = 1 ] && cmp -s $L/lsd.sh $F/lsd.sh.orig'
export MCP_MIBPATCH=$MCP_MIBPATCH_SAVE

# missing file on SD
setup; rm $H/mibcp.jar
run install.sh
check "missing jar refused" '[ "$(cat $W/rc.txt)" = 1 ] && cmp -s $L/lsd.sh $F/lsd.sh.orig'

echo "hook script tests: $fails failure(s)"
[ $fails = 0 ]
