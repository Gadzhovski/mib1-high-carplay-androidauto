#!/bin/ksh
# ride_ok_qnx_test.sh - ride_ok.sh with the real QNX 6.5 ksh (Makefile hook-qnx):
# confirms a start only with the HMI up, starts the card's supervisor only
# with the ride switch. check_lsdsh.py judges the @@OK blocks.
B=/proc/boot
M=/eso/hmi/lsd/mibcp
ln -sP /dev/shmem $M 2>/dev/null
installed() { echo jar > $M/mibcp.jar; echo props > $M/bundles.properties; }
reset() { rm -f $M/mibcp.jar $M/bundles.properties $M/ride $M/ride_fails $M/ride_ok.sh; }
ride() { touch $M/ride; [ -n "$1" ] && echo "$1" > $M/ride_fails; }
# ride_ok.sh itself: confirms only with the HMI up, starts the card's supervisor only with the switch
okc() {  # name [arg]
    rm -f /tmp/mibcp_ride.log /tmp/sup_ran /tmp/mibcp_ok
    ( export MIBCP_DIR=$M MCP_SD=/tmp/sdt RIDE_UP_WAIT=4 RIDE_CARD_WAIT=5; ksh $B/ride_ok.sh $2 ) > /dev/null 2>&1
    echo "@@OK $1"
    echo "FAILS $(cat $M/ride_fails 2>/dev/null)"
    if [ -f /tmp/sup_ran ]; then echo "SUP yes"; else echo "SUP no"; fi
    echo "LOG $(cat /tmp/mibcp_ride.log 2>/dev/null | tr '\n' ';')"
    echo "@@END"
}
reset; installed; ride 1; rm -f /tmp/mibcp_hmi_up; rm -rf /tmp/sdt
                            okc ok_hmi_not_up
mkdir -p /tmp/sdt/mibcarplay/ride; echo 'echo ran > /tmp/sup_ran' > /tmp/sdt/mibcarplay/ride/supervisor.sh; echo on > /tmp/sdt/mibcarplay/ride/on
                            okc ok_fast_start
rm -rf /tmp/sdt; rm -f /tmp/sdt/mibcarplay/ride/supervisor.sh /tmp/sdt/mibcarplay/ride/on
echo up > /tmp/mibcp_hmi_up
                            okc ok_no_card
mkdir -p /tmp/sdt/mibcarplay/ride; echo 'echo ran > /tmp/sup_ran' > /tmp/sdt/mibcarplay/ride/supervisor.sh; echo 1 > $M/ride_fails
                            okc ok_card_no_switch
echo on > /tmp/sdt/mibcarplay/ride/on; echo 1 > $M/ride_fails
                            okc ok_card_switch
echo switch-off > /tmp/mibcp_hmi_up; echo 1 > $M/ride_fails
                            okc ok_switch_off
echo "standby start" > /tmp/mibcp_hmi_up; echo 1 > $M/ride_fails
                            okc ok_standby
echo up > /tmp/mibcp_hmi_up; echo 2 > $M/ride_fails
                            okc ok_hold hold
rm -rf /tmp/sdt /tmp/mibcp_hmi_up
reset
echo "@@OKDONE"
