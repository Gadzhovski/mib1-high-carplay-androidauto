#!/bin/ksh
# lsdsh_qnx_test.sh - runs the unit's original lsd.sh and our patched one with
# the real QNX 6.5 ksh (under QEMU, see Makefile target hook-qnx) in every
# situation that matters, and prints what each would start; check_lsdsh.py
# compares the results. /eso/hmi/lsd/mibcp is a link to /dev/shmem, "on"
# (starts j9) and "mount" are stand-ins from qnxstub/.
B=/proc/boot
M=/eso/hmi/lsd/mibcp
ln -sP /dev/shmem $M || exit 1
# lsd.sh preloads two unit libraries; any harmless library stands in for them
ln -sP $B/libm.so.2 /lib/libecpp-ne.so.4; ln -sP $B/libm.so.2 /mnt/app/root/lib-target/libcgdrv.so
info() { :; }

reset() { rm -f $M/mibcp.jar $M/bundles.properties $M/armed $M/disabled /tmp/mount_fail /tmp/mount_hang \
           $M/ride $M/ride_fails $M/ride_ok.sh /tmp/mibcp_ride /tmp/ride_ok_ran; }
ride() { touch $M/ride; echo 'echo "ran $1" > /tmp/ride_ok_ran' > $M/ride_ok.sh; [ -n "$1" ] && echo "$1" > $M/ride_fails; }
installed() { echo jar > $M/mibcp.jar; echo props > $M/bundles.properties; }
runc() {  # name run_mode lsd_file
    rm -f /tmp/cmd.txt /tmp/mount.log /tmp/mibcp_boot
    T0=$SECONDS
    ( export RUN_MODE=$2; VMOPTIONS="-Dipl.config.dir=/etc/eso/production -Dipl.config.myProcName=hmi"
      . $3; wait $! ) > /tmp/out.txt 2>&1
    T1=$SECONDS
    echo "@@CASE $1"
    echo "SECS $((T1 - T0))"
    echo "CMD $(cat /tmp/cmd.txt 2>/dev/null)"
    if [ -f $M/armed ]; then echo "ARMED yes"; else echo "ARMED no"; fi
    echo "MOUNTS $(cat /tmp/mount.log 2>/dev/null | tr '\n' ';')"
    echo "BOOT $(cat /tmp/mibcp_boot 2>/dev/null)"
    sleep 1 # ride_ok.sh is started in the background
    echo "FAILS $(cat $M/ride_fails 2>/dev/null)"
    if [ -f /tmp/mibcp_ride ]; then echo "RIDE yes"; else echo "RIDE no"; fi
    if [ -f /tmp/ride_ok_ran ]; then echo "OKRAN yes"; else echo "OKRAN no"; fi
    echo "OKARG $(cat /tmp/ride_ok_ran 2>/dev/null)"
    rm -f /tmp/mibcp_ride /tmp/ride_ok_ran
    echo "@@END"
}

ksh -n $B/lsd.sh.patched && echo "@@SYNTAX patched ok"
ksh -n $B/lsd.sh.orig && echo "@@SYNTAX orig ok"
for m in normal swdl eso_screening hb_production ""; do reset; runc "orig_$m" "$m" $B/lsd.sh.orig; done

reset;                      runc none normal $B/lsd.sh.patched
reset; installed;           runc unarmed normal $B/lsd.sh.patched
reset; installed; touch $M/armed
                            runc armed normal $B/lsd.sh.patched
                            runc next_start normal $B/lsd.sh.patched
reset; installed; touch $M/armed $M/disabled
                            runc disabled normal $B/lsd.sh.patched
reset; installed; touch $M/armed /tmp/mount_fail
                            runc mount_fails normal $B/lsd.sh.patched
reset; installed; touch $M/armed /tmp/mount_hang
                            runc mount_hangs normal $B/lsd.sh.patched
rm -f /tmp/mount_hang; sleep 3
for m in swdl eso_screening hb_production ""; do
    reset; installed; touch $M/armed; runc "mode_$m" "$m" $B/lsd.sh.patched
done
reset; echo props > $M/bundles.properties; touch $M/armed
                            runc no_jar normal $B/lsd.sh.patched
reset; echo jar > $M/mibcp.jar; touch $M/armed
                            runc no_bundles normal $B/lsd.sh.patched
# ride mode: every start counted until confirmed; 2 -> stock; armed keeps priority
reset; installed; ride 0;   runc ride_first normal $B/lsd.sh.patched
                            runc ride_second normal $B/lsd.sh.patched
                            runc ride_paused normal $B/lsd.sh.patched
reset; installed; ride x;   runc ride_bad_count normal $B/lsd.sh.patched
reset; installed; ride;     runc ride_no_count normal $B/lsd.sh.patched
reset; installed; ride 0; touch /tmp/mount_fail
                            runc ride_mount_fails normal $B/lsd.sh.patched
reset; installed; ride 0; touch /tmp/mount_hang
                            runc ride_mount_hangs normal $B/lsd.sh.patched
rm -f /tmp/mount_hang; sleep 3
reset; installed; ride 0; touch $M/armed
                            runc ride_and_armed normal $B/lsd.sh.patched
reset; installed; ride 0; touch $M/disabled
                            runc ride_disabled normal $B/lsd.sh.patched
reset; installed; ride 0; rm -f $M/ride_ok.sh
                            runc ride_no_okscript normal $B/lsd.sh.patched
reset; installed; ride 0;   runc ride_swdl swdl $B/lsd.sh.patched

reset
echo "@@ALLDONE"
