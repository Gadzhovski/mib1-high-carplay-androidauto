#!/bin/ksh
# ride_ok.sh - on the unit (/eso/hmi/lsd/mibcp, copied by Ride: install),
# started by lsd.sh in the background at a ride-mode start:
#  1. starts the CarPlay supervisor from the SD card at once - only if the
#     card has the ride switch (mibcarplay/ride/on): no card, no CarPlay.
#  2. in parallel waits until the HMI has been up for a while (the hook writes
#     /tmp/mibcp_hmi_up 30 s after it started, with or without the SD card -
#     "up" - or earlier when the car puts the unit to standby/off: "switch-off",
#     a short power-on such as unlocking the car, also standby -> off - or 10 s
#     after a start woken in standby: "standby start") and then sets ride_fails back
#     to 0: this start was good. If that never happens (the HMI did not come
#     up, or crashed), the count stays and after 2 such starts lsd.sh is stock.
# "ride_ok.sh hold" (lsd.sh, ride mode paused - a stock start): only step 1;
# the supervisor sees the paused start and only keeps the dongle quiet
# (carplayd -Q), so the car shows no USB error every few seconds (drives
# 16-29: "USB error" while paused). Nothing in the HMI, no count change.
# Every step goes to /tmp/mibcp_ride.log (RAM; the supervisor keeps it).
D=${MIBCP_DIR:-/eso/hmi/lsd/mibcp}
SD=${MCP_SD:-/fs/sda0}
L=/tmp/mibcp_ride.log
log() { echo "t+${SECONDS}s ride: $*" >> $L; }   # seconds since this start

# 1. CarPlay at once: the supervisor from the SD card as soon as the card's
#    ride switch is there (it waits for the hook itself) - no card, no CarPlay.
S=$SD/mibcarplay/ride/supervisor.sh
( N=0
  while { [ ! -f $S ] || [ ! -f $SD/mibcarplay/ride/on ]; } && [ $N -lt ${RIDE_CARD_WAIT:-120} ]; do sleep 1; N=$((N + 1)); done
  if [ -f $S ] && [ -f $SD/mibcarplay/ride/on ]; then
      log "starting the supervisor from the SD card"
      exec ksh $S
  fi
  log "no SD card with the ride switch - CarPlay is not started" ) &

if [ "$1" = hold ]; then
    log "ride mode paused: only the dongle is kept quiet (no phone, no hook)"
    wait
    exit 0
fi

# 2. in parallel: this start counts as good once the HMI has been up for a
#    while (the hook writes /tmp/mibcp_hmi_up 30 s after it started); only
#    then ride_fails goes back to 0. Never -> after 2 such starts lsd.sh is stock.
N=0
while [ ! -f /tmp/mibcp_hmi_up ] && [ $N -lt ${RIDE_UP_WAIT:-300} ]; do sleep 1; N=$((N + 1)); done   # each second: a short wake has little time
if [ ! -f /tmp/mibcp_hmi_up ]; then
    log "the HMI was not confirmed up in ${RIDE_UP_WAIT:-300} s - this start stays counted"
    wait
    exit 0
fi
rm -f /tmp/mibcp_ok
( R=fail; mount -uw /mnt/app && echo 0 > $D/ride_fails && sync && R=ok; echo $R > /tmp/mibcp_ok; mount -ur /mnt/app ) &
N=0
while [ ! -s /tmp/mibcp_ok ] && [ $N -lt 20 ]; do sleep 1; N=$((N + 1)); done
log "start confirmed ($(cat /tmp/mibcp_hmi_up 2>/dev/null)), count reset: $(cat /tmp/mibcp_ok 2>/dev/null)"
wait
