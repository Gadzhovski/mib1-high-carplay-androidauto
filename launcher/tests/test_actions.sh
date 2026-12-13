#!/bin/sh
# test_actions.sh engine_card launcher_card workdir [shell]
#
# Every launcher entry in a sandbox: a fake unit (/mnt/app with the original
# lsd.sh, version file and libraries) and a fake SD card (the CarPlay engine's
# real card folder + the launcher). Stand-ins: mount, uname, df, date, on
# (must never be called), usbprobe.
#
# 1. parity: two identical sandboxes; in one the engine's script is run
#    directly (as the menu entries did until now), in the other the launcher
#    entry. After every step the unit and the engine folder must be identical.
# 2. the launcher's own entries: check, install gate, settings, diagnostics,
#    status, the one-at-a-time lock - and that read-only entries change
#    nothing on the unit.
set -u
ENGC=$1; LCH=$2; W=$3; SH=${4:-$(command -v ksh || command -v bash)}
# the unit's own start files (test inputs, never on the card) and the PC build
# of the fingerprint helper (the card has the QNX one)
HFW=${HOOKFW:-$ENGC/../../hookfw}
MPH=$(cd "$ENGC/../.." && pwd)/mibpatch_host
fails=0; n=0
check() { n=$((n + 1)); _c=$2; if ( eval "$_c" ); then echo "PASS $1"; else echo "FAIL $1"; fails=$((fails + 1)); fi; }

# a sandbox: $1 = its directory
box() {
    B=$1
    rm -rf "$B"; mkdir -p "$B/bin" "$B/sd/mibcarplay" "$B/app/eso/hmi/lsd" "$B/app/root/lib-target" \
        "$B/app/armle/usr/lib" "$B/app/armle/usr/sbin" "$B/app/eso/bin/apps"
    cp -R "$ENGC/hook" "$ENGC/ride" "$B/sd/mibcarplay/"
    for f in carplayd hookctl; do echo bin > "$B/sd/mibcarplay/$f"; done
    printf '#!/bin/sh\necho "== /dev/io-usb/io-usb"\n[ -f "${0%%/*}/../../no_dongle" ] || echo "  bus 0 dev 1: 1314:1521 class ff/f0/00 cfg 1 iface 0   <== Carlinkit dongle"\n' \
        > "$B/sd/mibcarplay/usbprobe"
    printf '#!/bin/sh\necho "ENGINE run_tests.sh ran"\necho "[####................]  20%% step 1/2 00:10/25:00 s01_uname (max 10 s)"\necho "[####################] 100%% all 2 steps done in 00:20"\n' > "$B/sd/mibcarplay/run_tests.sh"
    cp "$ENGC/plan.txt" "$ENGC/plan_hook.txt" "$B/sd/mibcarplay/"
    printf '#!/bin/sh\necho "ENGINE appimg.sh ran"\n' > "$B/sd/mibcarplay/appimg.sh"
    printf '#!/bin/sh\necho "ENGINE test.sh ran"\n' > "$B/sd/mibcarplay/hook/test.sh"
    chmod +x "$B/sd/mibcarplay/usbprobe" "$B/sd/mibcarplay/run_tests.sh" "$B/sd/mibcarplay/appimg.sh"
    cp -R "$LCH/MIB1_HIGH_CarPlay_AndroidAuto" "$B/sd/"
    mkdir -p "$B/app/eso/hmi/lsd/config/target"
    cp "$HFW/lsd.sh.orig" "$B/app/eso/hmi/lsd/lsd.sh"
    cp "$HFW/bundles.properties.orig" "$B/app/eso/hmi/lsd/config/target/bundles.properties"
    echo mibpatch > "$B/sd/mibcarplay/mibpatch"
    printf 'Product = mmx\nOEM = VW\nRegion = EU\nHMI = H15.17.601\n' > "$B/app/version_info.txt"
    for f in root/lib-target/libnvomx.so armle/usr/lib/libEGL.so.1 armle/usr/lib/libGLESv2.so.1 \
             eso/bin/apps/DMRCClient root/lib-target/libnvaudio.so armle/usr/sbin/io-media-nvidia; do
        echo lib > "$B/app/$f"
    done
    printf '#!/bin/sh\nexit 0\n' > "$B/bin/mount"
    printf '#!/bin/sh\ncat %s/uname 2>/dev/null || echo "QNX mmx 6.5.0 2013/02/11-16:51:51EST nVidia_Tegra2(T20)_Devlite_Boards armle"\n' "$B" > "$B/bin/uname"
    printf '#!/bin/sh\necho "Filesystem 1k-blocks Used Available Use%% Mounted"\necho "/dev/sda0t12 31000000 1000000 30000000 4%% /fs/sda0"\n' > "$B/bin/df"
    printf '#!/bin/sh\necho "Thu Nov  5 12:00:00 2026"\n' > "$B/bin/date"
    printf '#!/bin/sh\necho "ON CALLED: $*" >> %s/on_called\nexit 1\n' "$B" > "$B/bin/on"
    chmod +x "$B/bin/"*
}
env_for() { # sandbox -> the overrides
    echo "MCP_SD=$1/sd MCP_APP=$1/app MCP_LSD=$1/app/eso/hmi/lsd MCP_SHELL=$SH MCP_LOCK=$1/lock" \
         "MCP_LAUNCHER=$1/sd/MIB1_HIGH_CarPlay_AndroidAuto/launcher MCP_PATH=$1/bin:$PATH" \
         "MCP_HOOK=$1/sd/mibcarplay/hook MCP_CORE=$1/core MCP_BOOT=$1/boot MCP_MIBPATCH=$MPH MCP_JXE=$1/no_jxe"
}
old() { # sandbox engine-script: the way the menu called the engine until now
    env $(env_for "$1") $SH "$1/sd/mibcarplay/hook/$2" > "$1/out.txt" 2>&1; echo $? > "$1/rc.txt"
}
new() { # sandbox entry: the launcher's menu entry
    env $(env_for "$1") $SH "$1/sd/MIB1_HIGH_CarPlay_AndroidAuto/launcher/actions/$2.sh" > "$1/out.txt" 2>&1; echo $? > "$1/rc.txt"
}
state() { # what the unit and the engine folder look like (logs left out)
    ( cd "$1" && find app sd/mibcarplay -type f ! -name actions.log ! -name '*.log' | sort | while read -r f; do
        echo "$f $(cksum < "$f")"; done; find app sd/mibcarplay -type d | sort )
}
same_state() { state "$W/a" > "$W/sa"; state "$W/b" > "$W/sb"; cmp -s "$W/sa" "$W/sb"; }
unit() { ( cd "$1" && find app -type f | sort | while read -r f; do echo "$f $(cksum < "$f")"; done ) ; }

# ---- 1. parity --------------------------------------------------------------
rm -rf "$W/shots"
box "$W/a"; box "$W/b"
for step in "ride_install.sh install" "status.sh status" "ride_off.sh off" "ride_install.sh install" \
            "uninstall.sh uninstall" "install.sh once" "disable.sh disable" "enable.sh enable" \
            "status.sh status" "uninstall.sh uninstall" "uninstall.sh uninstall"; do
    set -- $step
    old "$W/a" $1; ra=$(cat "$W/a/rc.txt"); oa=$W/a/out.txt
    new "$W/b" $2; rb=$(cat "$W/b/rc.txt")
    check "parity: $2 leaves the unit exactly as $1 does" 'same_state'
    check "parity: $2 exits like $1 ($ra)" '[ "$ra" = "$rb" ]'
    # the engine's own messages are all shown by the launcher too
    grep -v '^ *$' "$oa" > "$W/oa"
    check "parity: $2 shows every message of $1" '[ "$(grep -vxFf "$W/b/out.txt" "$W/oa" | wc -l)" -eq 0 ]'
    check "parity: $2 ends with a DONE banner" 'grep -q "DONE" "$W/b/out.txt"'
    # what the screen shows, for the pictures in the docs (green_menu.py):
    # the first Install (on the original unit) and the first Remove
    mkdir -p "$W/shots"
    [ -f "$W/shots/$2.txt" ] || cp "$W/b/out.txt" "$W/shots/$2.txt"
done
check "parity: the hook really got installed and removed on the way" 'grep -q "RIDE MODE INSTALLED" "$W/b/sd/mibcarplay/hook/actions.log"'
check "on (radio processor jump) never used in the sandbox" '[ ! -f "$W/a/on_called" ] && [ ! -f "$W/b/on_called" ]'

# ---- 2. compatibility check -------------------------------------------------
box "$W/c"; unit "$W/c" > "$W/u0"
new "$W/c" check; cp "$W/c/out.txt" "$W/shots/check.txt"
check "check: compatible unit -> COMPATIBLE" 'grep -q "RESULT: COMPATIBLE - ready for CarPlay / Android Auto" "$W/c/out.txt"'
check "check: every step shown with its percentage" 'for s in "Step 1 of 5  -  20%   |   Head unit" "Step 2 of 5  -  40%   |   Screen software" "Step 3 of 5  -  60%   |   Picture and sound" "Step 4 of 5  -  80%   |   SD card" "Step 5 of 5  -  100%   |   Dongle"; do grep -qF "$s" "$W/c/out.txt" || exit 1; done'
check "check: tested software recognised" 'grep -q "software H15.17.601 = S1054 (MHIG_EU_VW_S1054) - tested in a car" "$W/c/out.txt" && grep -q "original of S1054 - can be installed" "$W/c/out.txt"'
check "check: dongle seen" 'grep -q "CPC200-CCPA connected" "$W/c/out.txt"'
check "check: report saved on the card, with the result" 'grep -q "RESULT: COMPATIBLE" "$W/c/sd/MIB1_HIGH_CarPlay_AndroidAuto/check_report.txt" && grep -q "Head unit" "$W/c/sd/MIB1_HIGH_CarPlay_AndroidAuto/check_report.txt"'
unit "$W/c" > "$W/u1"
check "check: nothing on the unit changed" 'cmp -s "$W/u0" "$W/u1"'
touch "$W/c/no_dongle"; new "$W/c" check
check "check: no dongle -> warning only" 'grep -q "WARN.*plug the dongle" "$W/c/out.txt" && grep -q "PROBABLY COMPATIBLE" "$W/c/out.txt"'
rm -f "$W/c/no_dongle"
sed 's/H15.17.601/H15.20.111/' "$W/c/app/version_info.txt" > "$W/t" && cat "$W/t" > "$W/c/app/version_info.txt"
new "$W/c" check
check "check: other software version -> untested warning" 'grep -q "not known to this version of the tool" "$W/c/out.txt" && grep -q "PROBABLY COMPATIBLE" "$W/c/out.txt"'
echo "# changed by someone" >> "$W/c/app/eso/hmi/lsd/lsd.sh"
new "$W/c" check
check "check: unknown start file -> NOT SUPPORTED" 'grep -q "not a version this tool knows" "$W/c/out.txt" && grep -q "RESULT: NOT SUPPORTED" "$W/c/out.txt"'
unit "$W/c" > "$W/u0"
new "$W/c" install
unit "$W/c" > "$W/u1"
check "install: refused when the check fails - unit untouched" 'grep -q "NOT INSTALLED" "$W/c/out.txt" && cmp -s "$W/u0" "$W/u1"'
box "$W/c"; echo "Linux pc 6.11 x86_64" > "$W/c/uname"; new "$W/c" check
check "check: not a MIB1 High -> NOT SUPPORTED" 'grep -q "not a MIB1 High unit" "$W/c/out.txt" && grep -q "NOT SUPPORTED" "$W/c/out.txt"'
box "$W/c"; rm "$W/c/app/root/lib-target/libnvomx.so"; new "$W/c" check
check "check: missing video decoder -> NOT SUPPORTED" 'grep -q "video decoder (NVIDIA) missing" "$W/c/out.txt" && grep -q "NOT SUPPORTED" "$W/c/out.txt"'
box "$W/c"; rm "$W/c/sd/mibcarplay/carplayd"; new "$W/c" check
check "check: incomplete card -> NOT SUPPORTED" 'grep -q "file missing on the card: mibcarplay/carplayd" "$W/c/out.txt"'

# another known firmware (K1540: checked by tools/fw/fwcheck.py, not driven) -
# only where its files are here (build/hookfw_K1540, the engine's make hook)
K=$HFW/../hookfw_K1540
if [ -f "$K/lsd.sh.orig" ]; then
    box "$W/k"; cp "$K/lsd.sh.orig" "$W/k/app/eso/hmi/lsd/lsd.sh"; cp "$K/bundles.properties.orig" "$W/k/app/eso/hmi/lsd/config/target/bundles.properties"
    printf 'Product = mmx\nOEM = VW\nRegion = EU\nHMI = H15.17.1519\n' > "$W/k/app/version_info.txt"
    new "$W/k" check
    check "K1540: checked software -> PROBABLY COMPATIBLE, can be installed" 'grep -q "H15.17.1519 = K1540 (MHIG_EU_VW_K1540) - checked, not yet tested in a car" "$W/k/out.txt" && grep -q "original of K1540 - can be installed" "$W/k/out.txt" && grep -q "PROBABLY COMPATIBLE" "$W/k/out.txt"'
    new "$W/k" install
    check "K1540: Install makes its patched start file on the unit" 'cmp -s "$W/k/app/eso/hmi/lsd/lsd.sh" "$K/lsd.sh.patched" && cmp -s "$W/k/app/eso/hmi/lsd/mibcp/bundles.properties" "$K/bundles.properties"'
    new "$W/k" uninstall
    check "K1540: Remove gives back its original" 'cmp -s "$W/k/app/eso/hmi/lsd/lsd.sh" "$K/lsd.sh.orig"'
fi

# an earlier version of our start file (a unit installed before this version;
# those files are kept locally only, never published: the test runs where they are)
box "$W/c"; P=$(ls "$HFW/"lsd.sh.patched.prev-* 2>/dev/null | head -1)
if [ -n "$P" ]; then
    cp "$W/c/app/eso/hmi/lsd/lsd.sh" "$W/c/app/eso/hmi/lsd/lsd.sh.mibcp_orig"; cp "$P" "$W/c/app/eso/hmi/lsd/lsd.sh"
    new "$W/c" check
    check "check: an earlier hook version -> OK, Install updates it" 'grep -q "an earlier hook version - Install updates it" "$W/c/out.txt" && grep -q "RESULT: COMPATIBLE" "$W/c/out.txt"'
    new "$W/c" install
    check "install: the earlier start file updated to the current one" 'cmp -s "$W/c/app/eso/hmi/lsd/lsd.sh" "$HFW/lsd.sh.patched" && grep -q "earlier hook version: updating it" "$W/c/out.txt"'
fi

# ---- 3. settings ------------------------------------------------------------
box "$W/s"; P=$W/s/sd/mibcarplay/hook/hook.properties; R=$W/s/sd/mibcarplay/ride/ride.conf
cp "$P" "$W/p0"; cp "$R" "$W/r0"
new "$W/s" keys_off
check "keys off: keys.takeover=0, nothing else changed" 'grep -q "^keys.takeover=0$" "$P" && [ "$(diff "$W/p0" "$P" | grep -c "^[<>]")" -eq 2 ]'
check "keys off: the old settings kept as .bak" 'cmp -s "$W/p0" "$P.bak"'
new "$W/s" keys_on
check "keys on: what the drive start reads (supervisor grep) says on" 'grep -q "^keys.takeover *= *1" "$P" && grep -q "buttons:  phone (voice, PHONE, MEDIA)" "$W/s/out.txt"'
new "$W/s" volume_louder
check "volume louder: ride.conf still valid shell, carplayd gets -g siri=9 -g call=4" '[ "$(. "$R"; echo "$CARPLAYD_ARGS")" = "-g siri=9 -g call=4" ]'
check "volume louder: the other ride settings untouched" '[ "$(grep -v "^CARPLAYD_ARGS=" "$R")" = "$(grep -v "^CARPLAYD_ARGS=" "$W/r0")" ]'
new "$W/s" phones_android
check "phones android: ride.conf PHONES=android (what the drive start passes to -y)" '[ "$(. "$R"; echo "$PHONES")" = android ] && grep -q "phones:                  Android Auto only" "$W/s/out.txt"'
check "phones android: the MENU tile's name follows (tile.text=Android Auto)" 'grep -q "^tile.text=Android Auto$" "$P" && grep -q "MENU tile:               ours, Android Auto$" "$W/s/out.txt"'
new "$W/s" phones_carplay
check "phones carplay: PHONES=carplay" '[ "$(. "$R"; echo "$PHONES")" = carplay ] && grep -q "CarPlay only" "$W/s/out.txt"'
new "$W/s" phones_both
check "phones both: the tile name is both again, one line only" '[ "$(grep -c "^tile.text=" "$P")" = 1 ] && grep -q "^tile.text=CarPlay / Android Auto$" "$P"'
new "$W/s" tile_off
check "MENU tile off: tile.look=0 (the hook leaves MirrorLink's picture and name)" 'grep -q "^tile.look=0$" "$P" && grep -q "the car.s own (MirrorLink)" "$W/s/out.txt"'
new "$W/s" tile_on
check "MENU tile on: tile.look=1" 'grep -q "^tile.look=1$" "$P" && grep -q "MENU tile:               ours, CarPlay / Android Auto$" "$W/s/out.txt"'
new "$W/s" tile_short
check "MENU tile name short: tile.text=CarPlay, style saved" 'grep -q "^tile.text=CarPlay$" "$P" && grep -q "^tile.style=short$" "$P" && grep -q "MENU tile:               ours, CarPlay$" "$W/s/out.txt"'
new "$W/s" tile_twolines
check "MENU tile name two lines: one file line with a literal \\n (Java properties: a line break)" '[ "$(grep -c "^tile.text=" "$P")" = 1 ] && grep -q "^tile.text=CarPlay\\\\nAndroid Auto$" "$P" && grep -q "ours, CarPlay / Android Auto (2 lines)" "$W/s/out.txt"'
new "$W/s" phones_carplay
check "MENU tile name: CarPlay only -> CarPlay whatever the style" 'grep -q "^tile.text=CarPlay$" "$P"'
new "$W/s" phones_both
check "MENU tile name: both again -> the two-line style kept" 'grep -q "^tile.text=CarPlay\\\\nAndroid Auto$" "$P"'
new "$W/s" tile_long
check "MENU tile name long: back to CarPlay / Android Auto" 'grep -q "^tile.text=CarPlay / Android Auto$" "$P" && grep -q "^tile.style=long$" "$P"'
check "phones both: PHONES=both, the other ride settings untouched" '[ "$(. "$R"; echo "$PHONES")" = both ] && [ "$(grep -v "^PHONES=" "$R" | grep -v "^CARPLAYD_ARGS=")" = "$(grep -v "^PHONES=" "$W/r0" | grep -v "^CARPLAYD_ARGS=")" ]'
new "$W/s" start_car
check "start on car: START_ON=car" '[ "$(. "$R"; echo "$START_ON")" = car ] && grep -q "start on:                the car.s screen" "$W/s/out.txt"'
new "$W/s" start_last
check "start on last: START_ON=last" '[ "$(. "$R"; echo "$START_ON")" = last ] && grep -q "the screen used last" "$W/s/out.txt"'
new "$W/s" volume_normal
check "volume normal: no extra carplayd options" '[ -z "$(. "$R"; echo "$CARPLAYD_ARGS")" ] && grep -q "call volume:     normal" "$W/s/out.txt"'
new "$W/s" video_off
check "picture delay always as before: VIDEO_RELEASE=off" '[ "$(. "$R"; echo "$VIDEO_RELEASE")" = off ] && grep -q "picture delay:           as before (always)" "$W/s/out.txt"'
new "$W/s" video_auto
check "picture delay as the test found, no test yet: VIDEO_RELEASE=auto, says so" '[ "$(. "$R"; echo "$VIDEO_RELEASE")" = auto ] && [ "$(grep -c "^VIDEO_RELEASE=" "$R")" = 1 ] && grep -q "the delay test was not run yet" "$W/s/out.txt"'
check "pictures per second: 20 shown when ride.conf has none" 'grep -q "pictures per second:     20 at most" "$W/s/out.txt"'
new "$W/s" fps_30
check "pictures per second 30: VIDEO_FPS=30, once, the rest untouched" '[ "$(. "$R"; echo "$VIDEO_FPS")" = 30 ] && [ "$(grep -c "^VIDEO_FPS=" "$R")" = 1 ] && grep -q "pictures per second:     30 at most" "$W/s/out.txt"'
new "$W/s" fps_20
check "pictures per second 20: VIDEO_FPS=20" '[ "$(. "$R"; echo "$VIDEO_FPS")" = 20 ] && [ "$(grep -c "^VIDEO_FPS=" "$R")" = 1 ]'
mkdir -p "$W/s/sd/mibcarplay/vtest"; echo skip > "$W/s/sd/mibcarplay/vtest/best"
new "$W/s" status
check "picture delay: the test's result shown" 'grep -q "picture delay:           faster (the delay test found: skip)" "$W/s/out.txt"'

# ---- 4. diagnostics, status, lock, unknown entry ----------------------------
box "$W/d"; echo "hook log" > "$W/d/hooklog"
mkdir -p "$W/d/sd/mibcarplay/rides/ride_0003"; echo 4 > "$W/d/sd/mibcarplay/rides/next"
printf 't+0s drive 3: supervisor started\nt+1s carplayd start (restart 0 of 5)\nt+2s hook answers\n' > "$W/d/sd/mibcarplay/rides/ride_0003/ride.log"
printf 'phone connected: CarPlay (type 3)\nstats: dongle temperature 51 C (highest this drive 58 C)\nstats: dongle temperature 49 C (highest this drive 58 C)\n' > "$W/d/sd/mibcarplay/rides/ride_0003/carplayd.log"
echo 1385 > "$W/d/sd/mibcarplay/rides/ride_0003/alive"
unit "$W/d" > "$W/u0"
new "$W/d" diagnostics; new "$W/d" diagnostics
DG=$W/d/sd/MIB1_HIGH_CarPlay_AndroidAuto/diagnostics
check "diagnostics: a new folder each time" '[ -d "$DG/diag_1" ] && [ -d "$DG/diag_2" ]'
check "diagnostics: the message names the folder just made (diag_2)" 'grep -q "send this folder from the card: diagnostics/diag_2\$" "$W/d/out.txt"'
check "diagnostics: status, settings, version and the last drive inside" '[ -s "$DG/diag_2/status.txt" ] && [ -s "$DG/diag_2/settings.txt" ] && [ -s "$DG/diag_2/version_info.txt" ] && [ -s "$DG/diag_2/last_drive_carplayd.log" ]'
new "$W/d" status
check "status: the last drive at a glance" 'grep -q "Last drive (ride_0003)" "$W/d/out.txt" && grep -q "about 23 min" "$W/d/out.txt" && grep -q "the phone program ran the whole drive" "$W/d/out.txt" && grep -q "phones connected:  CarPlay$" "$W/d/out.txt" && grep -q "dongle temperature: highest 58 C)" "$W/d/out.txt"'
unit "$W/d" > "$W/u1"
check "diagnostics + status: nothing on the unit changed" 'cmp -s "$W/u0" "$W/u1"'
RL=$W/d/sd/mibcarplay/rides/ride_0003/ride.log
printf 't+0s drive 3: supervisor started\nt+1s carplayd start (restart 0 of 5)\nt+90s carplayd start (restart 1 of 5)\n' > "$RL"
new "$W/d" status
check "status: a restart shown as a warning" 'grep -q "WARN.*restarted 1 time(s)" "$W/d/out.txt"'
printf 't+0s carplayd start (restart 0 of 1)\nt+30s carplayd start (restart 1 of 1)\nt+60s ended 2 times - not restarted this drive\nt+60s dongle kept quiet (hold) for the rest of the drive\n' > "$RL"
new "$W/d" status
check "status: gave up shown as a failure" 'grep -q "FAIL.*stopped 2 times and gave up" "$W/d/out.txt"'
printf 't+0s drive 3: supervisor started\nt+0s this start is stock (mibcp: ride mode not used (count: timeout)) - no phone program\n' > "$RL"
new "$W/d" status
check "status: a stock start shown" 'grep -q "a stock start" "$W/d/out.txt"'
printf 't+0s carplayd start (restart 0 of 5)\nt+180s the HMI hook does not answer - phone program stopped\n' > "$RL"
new "$W/d" status
check "status: the HMI hook not answering shown" 'grep -q "did not answer - phone program stopped" "$W/d/out.txt"'
CL=$W/d/sd/mibcarplay/rides/ride_0003/carplayd.log
printf 't+0s carplayd start (restart 0 of 5)\n' > "$RL"
printf 'phone connected: CarPlay (type 3)\nstats: phone 1 visible 1 ctx 250 hook 1 | video in 426 fed 423 queue-drops 384 shown 0 | touches 0\n' > "$CL"
new "$W/d" status
check "status: drives 4-7 - picture arrived, never shown" 'grep -q "FAIL.*arrived but was never shown (black screen)" "$W/d/out.txt"'
printf 'phone connected: CarPlay (type 3)\nvideo: the decoder did not start - carplayd ends (exit 4) to be started again\nstats: phone 1 visible 1 ctx 250 hook 1 | video in 900 fed 880 queue-drops 0 shown 870 | touches 3\n' > "$CL"
new "$W/d" status
check "status: decoder restart warned, then the picture shown" 'grep -q "WARN.*picture did not start 1 time(s)" "$W/d/out.txt" && grep -q "picture was shown" "$W/d/out.txt" && ! grep -q "never shown" "$W/d/out.txt"'
check "status: no skips -> smooth" 'grep -q "picture smooth: no skips" "$W/d/out.txt"'
{ printf 'phone connected: CarPlay (type 3)\n'
  printf 'stats: cpu: process 36 %% of one core, unit 77 %% of 2 cores busy | tid 19 (prio 10) 17 %%\n'
  printf 'video: decoder behind - 96 frames (900 KB) dropped, it took none for 3.4 s, picture waits for a keyframe  @49.81\n'
  printf 'stats: cpu: process 88 %% of one core, unit 67 %% of 2 cores busy | tid 19 (prio 10) 42 %%\n'
  printf 'cluster: call state 1 "Robin" +155501001234\ncluster: call state 2 "Robin" +155501001234\n'
  printf 'stats: phone 1 visible 1 ctx 250 hook 1 | video in 900 fed 880 queue-drops 96 shown 870 | touches 3\n'; } > "$CL"
new "$W/d" status
check "status: one skip, the highest processor load, calls on the dashboard" 'grep -q "picture skipped 1 time(s)" "$W/d/out.txt" && grep -q "processor: unit up to 77 %, CarPlay up to 88 % of 1 core" "$W/d/out.txt" && grep -q "calls on the dashboard: 2 update(s)" "$W/d/out.txt"'
{ printf 'video: held picture released after a pause, by skip\n'
  printf 'stats: picture delay avg 40 ms, max 130 ms (900 pictures), in the decoder now 0 | release skip: 12 sent, 12 back, 0 not possible\n'
  printf 'stats: picture delay avg 60 ms, max 310 ms (500 pictures), in the decoder now 1 | release skip: 30 sent, 30 back, 0 not possible\n'; } >> "$CL"
new "$W/d" status
check "status: the picture delay of the drive (average of the minutes, the most) and the way" 'grep -q "picture delay: about 50 ms on average, most 310 ms (faster: skip)" "$W/d/out.txt"'
printf 'stats: picture rate asked 20/s | freezes 3 (the picture waited for a keyframe: avg 180 ms, max 400 ms)\n' >> "$CL"
new "$W/d" status
check "status: the picture rate asked and how often the picture stood still" 'grep -q "pictures asked: 20 per second; the picture stood still 3 time(s) (about 180 ms each)" "$W/d/out.txt"'
printf 't+0s carplayd start (restart 0 of 5, picture release: off)\nt+300s carplayd ended, exit code 0\nt+301s paused for the picture delay test\nt+480s picture delay test over after 179 s - phone program started again\nt+480s carplayd start (restart 0 of 5, picture release: skip)\n' > "$RL"
new "$W/d" status
check "status: the start after the delay test is not a restart" 'grep -q "the phone program ran the whole drive" "$W/d/out.txt"'
printf 't+0s carplayd start (restart 0 of 5)\n' > "$RL"
for i in 1 2 3 4; do echo "video: decoder behind - 96 frames" >> "$CL"; done
new "$W/d" status
check "status: many skips -> warned" 'grep -q "WARN.*picture skipped 5 times" "$W/d/out.txt"'
check "status: no temporary file left" '! ls /tmp/mcp_cpu_* > /dev/null 2>&1'
printf 't+0s drive 3: supervisor started\n' > "$RL"; rm -f "$W/d/sd/mibcarplay/rides/ride_0003/alive"
new "$W/d" status
check "status: not started yet / no length" 'grep -q "did not start (yet)" "$W/d/out.txt" && grep -q "length unknown" "$W/d/out.txt"'
sleep 30 & SP=$!
echo "$SP install" > "$W/d/lock"; unit "$W/d" > "$W/u0"
new "$W/d" uninstall
check "lock: a second entry while one runs does nothing" 'grep -q "\"install\" is still running" "$W/d/out.txt" && unit "$W/d" > "$W/u1" && cmp -s "$W/u0" "$W/u1"'
kill $SP 2>/dev/null; wait $SP 2>/dev/null
echo "999999 install" > "$W/d/lock"
new "$W/d" status
check "lock: a stale lock (entry ended without cleaning up) is ignored" 'grep -q "Last drive" "$W/d/out.txt" && [ ! -f "$W/d/lock" ]'
env $(env_for "$W/d") $SH "$W/d/sd/MIB1_HIGH_CarPlay_AndroidAuto/launcher/act.sh" bogus > "$W/d/out.txt" 2>&1
check "unknown entry: says so, exits 0" 'grep -q "unknown entry: bogus" "$W/d/out.txt"'
for e in car_test unit_tests backup; do
    new "$W/d" $e
    case $e in car_test) w="ENGINE test.sh ran";; unit_tests) w="ENGINE run_tests.sh ran";; backup) w="ENGINE appimg.sh ran";; esac
    check "$e: runs the engine's own script" 'grep -q "$w" "$W/d/out.txt" && grep -q "DONE" "$W/d/out.txt"'
done
mv "$W/d/sd/mibcarplay/plan_hook.txt" "$W/d/plan_hook.away"; mv "$W/d/sd/mibcarplay/run_tests.sh" "$W/d/run_tests.away"
for e in car_test unit_tests; do
    new "$W/d" $e
    check "$e on the release card (no test files): says so, runs nothing" 'grep -q "NOT ON THIS CARD" "$W/d/out.txt" && ! grep -q "ENGINE .* ran" "$W/d/out.txt"'
done
mv "$W/d/plan_hook.away" "$W/d/sd/mibcarplay/plan_hook.txt"; mv "$W/d/run_tests.away" "$W/d/sd/mibcarplay/run_tests.sh"
check "launcher log on the card records every entry" '[ "$(grep -c "\] start" "$W/d/sd/MIB1_HIGH_CarPlay_AndroidAuto/launcher.log")" -ge 6 ]'

# ---- 4b. the picture delay test (the engine's vtest.sh with a stand-in decoder
# test program: off 160 ms, skip 45 ms, aud 150 ms (not clearly faster), eoseq
# fails, eos 44 ms but other pictures -> skip) ----------------------------------
box "$W/v"; V=$W/v/sd/mibcarplay
cp "$ENGC/vtest.sh" "$V/"; printf '\000\000\000\001' > "$V/vtest.dat"
cat > "$V/omxdec" <<'OE'
#!/bin/sh
how=off; while [ $# -gt 1 ]; do [ "$1" = -R ] && how=$2; shift; done
a=0; case $how in off) d=160 ;; skip) d=45 ;; aud) d=150 ;; eos) d=44; a=1 ;; *) echo "RESULT verdict: PARTIAL"; exit 3 ;; esac
echo "RESULT x: fed 3 frames (9 bytes), decoded 3 frames, 0 empty, 0 errors"
for i in 0 1 2; do echo "FRAME $i ts $i len 9 adler32 0000000$a"; done
echo "RESULT latency feed->output: avg $d.4 ms, max 2$d.0 ms over 3 frames"
echo "RESULT verdict: DECODED_OK"
OE
chmod +x "$V/omxdec"
sleep 60 & CP=$!; echo $CP > "$W/v/cppid"
VENV="MCP_BIN=$W/v/bin MCP_BENCH=$W/v/bench MCP_CPPID=$W/v/cppid"
unit "$W/v" > "$W/u0"
env $VENV $(env_for "$W/v") $SH "$W/v/sd/MIB1_HIGH_CarPlay_AndroidAuto/launcher/actions/vtest.sh" > "$W/v/out.txt" 2>&1
check "delay test: the running phone program paused (stopped; the supervisor restarts it)" '! kill -0 $CP 2>/dev/null && grep -q "phone program is paused for the test" "$W/v/out.txt"'
wait $CP 2>/dev/null
check "delay test: every way measured, the plain run first" 'grep -q "as now: 160 ms on average (most 2160 ms)" "$W/v/out.txt" && grep -q "run 5 of 5" "$W/v/out.txt"'
check "delay test: not exact / failed / not clearly faster ways not used, skip chosen" 'grep -q "eos: pictures not exact - not used" "$W/v/out.txt" && grep -q "eoseq: the decoder did not play it right" "$W/v/out.txt" && [ "$(cat "$V/vtest/best")" = skip ] && grep -q "RESULT: \"skip\" is faster: 160 ms -> 45 ms" "$W/v/out.txt"'
check "delay test: the supervisor's wait file removed, the result file on the card" '[ ! -f "$W/v/bench" ] && grep -q "^result: skip" "$V/vtest/result.txt" && grep -q DONE "$W/v/out.txt"'
unit "$W/v" > "$W/u1"
check "delay test: nothing on the unit changed" 'cmp -s "$W/u0" "$W/u1"'
sed -i 's/skip) d=45/skip) d=150/' "$V/omxdec"
env $VENV $(env_for "$W/v") $SH "$W/v/sd/MIB1_HIGH_CarPlay_AndroidAuto/launcher/actions/vtest.sh" > "$W/v/out.txt" 2>&1
check "delay test: nothing clearly faster -> off, said so" '[ "$(cat "$V/vtest/best")" = off ] && grep -q "no way was clearly faster" "$W/v/out.txt"'
printf '#!/bin/sh\necho "RESULT verdict: NO_OUTPUT"\nexit 3\n' > "$V/omxdec"
env $VENV $(env_for "$W/v") $SH "$W/v/sd/MIB1_HIGH_CarPlay_AndroidAuto/launcher/actions/vtest.sh" > "$W/v/out.txt" 2>&1
check "delay test: the decoder not playing at all -> off, nothing else tried" '[ "$(cat "$V/vtest/best")" = off ] && grep -q "did not play the test picture" "$W/v/out.txt" && ! grep -q "run 2 of" "$W/v/out.txt"'
rm -f "$V/vtest.dat"
env $VENV $(env_for "$W/v") $SH "$W/v/sd/MIB1_HIGH_CarPlay_AndroidAuto/launcher/actions/vtest.sh" > "$W/v/out.txt" 2>&1
check "delay test: test files missing -> says so" 'grep -q "test files missing on the card" "$W/v/out.txt"'

# ---- 5. progress in plain words ---------------------------------------------
new "$W/d" unit_tests
check "unit tests: the runner's progress shown with bar, step and plain words" 'grep -qF "   20%   ####________________   step 1 of 2   00:10 / 25:00" "$W/d/out.txt" && grep -q "Quick system information: system" "$W/d/out.txt" && grep -qF "   100%   ####################   all 2 steps done in 00:20" "$W/d/out.txt"'
cat > "$W/prog.txt" <<'PE'
mibcarplay: starting tests
[########............]  42% step 18/40 01:44/25:00 s40_omx_query (max 45 s)
[#########...........]  45% step 19/40 01:57/25:00 s41_omx_baseline (max 45 s)
[#########...........]  45% step 19/40 01:57/25:00 s41_omx_baseline (max 45 s)
[#########...........]  47% step 19/40 02:01/25:00 s41_omx_baseline (max 45 s)
[##########..........]  55% step 19/40 02:30/25:00 s41_omx_baseline (max 45 s)
[###########.........]  57% step 24/40 02:59/25:00 s32_dm_all_contexts (max 40 s)
[############........]  60% step 25/40 03:10/25:00 x99_unknown_step (max 40 s)
[####################] 100% all 40 steps done in 11:04
PE
env $(env_for "$W/d") MCP_FUNCS_ONLY=1 $SH -c ". $W/d/sd/MIB1_HIGH_CarPlay_AndroidAuto/launcher/act.sh; pretty < $W/prog.txt" > "$W/pretty.txt" 2>&1
check "progress: other lines pass unchanged" 'grep -qx "mibcarplay: starting tests" "$W/pretty.txt"'
check "progress: percentage, even bar, step n of total" 'grep -qx "   42%   ########____________   step 18 of 40   01:44 / 25:00" "$W/pretty.txt"'
check "progress: the step in plain words, with its plan section" 'grep -qx "            Hardware H.264 decoder: video decoder query" "$W/pretty.txt"'
check "progress: repeats left out (step 19 once more only after +10%)" '[ "$(grep -c "step 19 of 40" "$W/pretty.txt")" -eq 2 ] && grep -q "^   55%" "$W/pretty.txt" && ! grep -q "^   47%" "$W/pretty.txt"'
check "progress: plain words for parts (dm -> display)" 'grep -q "Display manager map: display all contexts" "$W/pretty.txt"'
check "progress: unknown step still shown, without a section" 'grep -qx "            unknown step" "$W/pretty.txt" && grep -q "step 25 of 40   03:10 / 25:00" "$W/pretty.txt"'
check "progress: the final line" 'grep -qx "   100%   ####################   all 40 steps done in 11:04" "$W/pretty.txt"'
box "$W/i"; new "$W/i" install
check "install: two steps with percentages" 'grep -qF "Step 1 of 2  -  50%   |   Checking the unit" "$W/i/out.txt" && grep -qF "Step 2 of 2  -  100%   |   Installing" "$W/i/out.txt"'
new "$W/i" diagnostics
check "diagnostics: three steps with percentages" 'grep -qF "Step 3 of 3  -  100%   |   The last drive" "$W/i/out.txt"'

# ---- 6. every line the launcher prints fits the screen (the engine's own lines
# start at column 0; rules are drawn with narrow characters) ----------------
for o in $(find "$W" -name out.txt); do
    grep -E "^  " "$o" | grep -vE "^  (=+|-+)$" | while IFS= read -r l; do [ ${#l} -le 66 ] || echo "$o: $l"; done
done > "$W/wide.txt"
check "every launcher line fits the screen (<= 66 characters)" '[ ! -s "$W/wide.txt" ] || { head -3 "$W/wide.txt"; false; }'

echo "launcher action tests: $n checks, $fails failure(s)"
[ $fails -eq 0 ]
