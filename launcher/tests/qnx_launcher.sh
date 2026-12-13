#!/bin/ksh
# qnx_launcher.sh - the launcher on the unit's real QNX 6.5 ksh (in QEMU, see
# tests/qnx_run.sh). The fake unit and card are mapped read-only into the
# image (/app, /sd); the launcher's own outputs go to the flat /tmp.
export MCP_SD=/sd MCP_APP=/app MCP_LSD=/app/eso/hmi/lsd MCP_SHELL=/proc/boot/ksh MCP_LOCK=/tmp/l.lock \
       MCP_HOMEDIR=/tmp MCP_LAUNCHER=/sd/MIB1_HIGH_CarPlay_AndroidAuto/launcher MCP_PATH=/proc/boot \
       MCP_HOOK=/sd/mibcarplay/hook MCP_BOOT=/tmp/boot
L=/sd/MIB1_HIGH_CarPlay_AndroidAuto/launcher
ksh -n $L/act.sh && echo "@@ syntax act.sh ok"
for f in $L/actions/*.sh; do ksh -n $f || echo "@@ syntax FAIL $f"; done; echo "@@ syntax starters checked"
ksh $L/actions/check.sh > /tmp/o.txt 2>&1; cat /tmp/o.txt; echo "@@ check rc $?"
ksh $L/actions/status.sh > /tmp/o.txt 2>&1; cat /tmp/o.txt; echo "@@ status done"
sleep 20 & echo "$! install" > /tmp/l.lock
ksh $L/actions/uninstall.sh > /tmp/o.txt 2>&1; cat /tmp/o.txt; echo "@@ lock done"
kill $! 2>/dev/null
echo "999999 install" > /tmp/l.lock
ksh $L/actions/status.sh > /dev/null 2>&1; [ -f /tmp/l.lock ] && echo "@@ stale lock kept" || echo "@@ stale lock cleared"
# the setting editor on a flat file, functions only
{ echo "a=1"; echo "keys.takeover=1"; echo "# c"; echo "log.touch=0"; } > /tmp/hp
( MCP_FUNCS_ONLY=1; . $L/act.sh; set_line /tmp/hp keys.takeover 0; set_line /tmp/hp new.key 5
  echo "@@ value $(value_of /tmp/hp keys.takeover)"; )
echo "@@ hp:"; cat /tmp/hp; echo "@@ bak:"; cat /tmp/hp.bak; echo ""
# the MENU tile's two-line name: one file line with a literal backslash-n (ksh's echo would break it)
{ print -r -- 'tile.text=x'; print -r -- 'tile.style=twolines'; print -r -- 'other=a\tb'; } > /tmp/te_hp
( MCP_FUNCS_ONLY=1; . $L/act.sh; ENG=/tmp/te_none; value_of() { case "$2" in tile.style) echo twolines ;; PHONES) echo both ;; esac; }
  set_line /tmp/te_hp tile.text "$(tile_text)" )
echo "@@ tile2:"; cat /tmp/te_hp; echo "@@ tile2 end"
( MCP_FUNCS_ONLY=1; . $L/act.sh; echo "@@ pretty:"; pretty < /proc/boot/prog.txt; echo "@@ pretty end" )
echo "@@ launcher.log:"; cat /tmp/launcher.log
echo "@@ report lines $(grep -c . /tmp/check_report.txt)"
# Install -> Status -> Remove on QNX ksh with the QNX mibpatch, on a writable
# copy of the unit's start files (RAM): the patched start file is made on the
# unit from its own, and Remove gives the original back
W=/tmp/w
mkdir -p $W/app/eso/hmi/lsd/config/target $W/sd/mibcarplay/hook
cp /app/eso/hmi/lsd/lsd.sh $W/app/eso/hmi/lsd/lsd.sh
cp /app/eso/hmi/lsd/config/target/bundles.properties $W/app/eso/hmi/lsd/config/target/bundles.properties
cp /sd/mibcarplay/hook/* $W/sd/mibcarplay/hook/; cp /sd/mibcarplay/mibpatch $W/sd/mibcarplay/mibpatch
echo "@@ q orig $(/sd/mibcarplay/mibpatch id $W/app/eso/hmi/lsd/lsd.sh lsd.sh)"
( export MCP_SD=$W/sd MCP_APP=$W/app MCP_LSD=$W/app/eso/hmi/lsd MCP_HOOK=$W/sd/mibcarplay/hook
  unset MCP_MIBPATCH
  ksh $W/sd/mibcarplay/hook/ride_install.sh > /tmp/q.txt 2>&1; echo "@@ q install rc $?"; cat /tmp/q.txt
  echo "@@ q after install $(/sd/mibcarplay/mibpatch id $W/app/eso/hmi/lsd/lsd.sh lsd.sh) / $(/sd/mibcarplay/mibpatch id $W/app/eso/hmi/lsd/mibcp/bundles.properties bundles.properties) / kept $(/sd/mibcarplay/mibpatch id $W/app/eso/hmi/lsd/lsd.sh.mibcp_orig lsd.sh)"
  ksh $W/sd/mibcarplay/hook/status.sh 2>&1 | grep -e STATUS -e "lsd.sh:"
  ksh $W/sd/mibcarplay/hook/uninstall.sh > /tmp/q.txt 2>&1; echo "@@ q remove rc $?"; cat /tmp/q.txt
  echo "@@ q after remove $(/sd/mibcarplay/mibpatch id $W/app/eso/hmi/lsd/lsd.sh lsd.sh) $(cmp /app/eso/hmi/lsd/lsd.sh $W/app/eso/hmi/lsd/lsd.sh && echo identical) $(ls $W/app/eso/hmi/lsd)" )
echo "@@END"
