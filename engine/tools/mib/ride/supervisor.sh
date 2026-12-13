#!/bin/ksh
# supervisor.sh - ride mode: runs CarPlay (carplayd) for this drive. Started
# by the unit's ride_ok.sh once the HMI is up, only when this card has the
# switch mibcarplay/ride/on. Everything for the drive goes to
# mibcarplay/rides/ride_NNNN/ (the last KEEP_RIDES drives are kept):
#   ride.log      what the supervisor did (start, restarts, exit codes)
#   carplayd.log  carplayd's own log (stats every 60 s)
#   hook.log      the HMI hook's log (copied from RAM each minute)
#   boot.txt      how lsd.sh started (/tmp/mibcp_boot, /tmp/mibcp_ride.log)
# carplayd runs from RAM (a copy), so pulling the card cannot crash it; it is
# started again at most MAX_RESTARTS times per drive. Switches: ride.conf
# (carplayd options) and hook/hook.properties (keys.takeover -> -k 1).
SD=${MCP_SD:-/fs/sda0}
R=$SD/mibcarplay
export PATH=/proc/boot:/bin:/usr/bin:/sbin:/usr/sbin:/mnt/app/armle/bin:/mnt/app/armle/usr/bin:/mnt/app/armle/sbin:/mnt/app/armle/usr/sbin
export LD_LIBRARY_PATH=/mnt/app/root/lib-target:/proc/boot:/lib:/usr/lib:/lib/dll:/mnt/app/armle/lib:/mnt/app/armle/usr/lib:/eso/lib
export NV_ENV_AVP_FILEPATH=/var/avp
KEEP_RIDES=30
MAX_RESTARTS=5
CARPLAYD_ARGS=
HOLD_ARGS=
PHONES=both
START_ON=last
VIDEO_RELEASE=auto
VIDEO_FPS=20
VIDEO_REFRESH_S=10
MENU_WAIT_MS=500
HMI_SETTLE_MS=5000
BIN=${MCP_BIN:-/tmp}
[ -f $R/ride/ride.conf ] && . $R/ride/ride.conf

mount -uw $SD 2>/dev/null
mkdir -p $R/rides 2>/dev/null   # (folders: the card's FAT; RAM test folders may not have them)
n=$(cat $R/rides/next 2>/dev/null)
case "$n" in [1-9]|[1-9][0-9]|[1-9][0-9][0-9]|[1-9][0-9][0-9][0-9]) ;; *) n=1 ;; esac
echo $((n + 1)) > $R/rides/next
p=$n
while [ ${#p} -lt 4 ]; do p=0$p; done
D=$R/rides/ride_$p
mkdir -p $D 2>/dev/null
log() { echo "t+${SECONDS}s $*" >> $D/ride.log; }   # seconds since the supervisor started (no date on the unit)
echo "" >> $D/ride.log 2>/dev/null || exit 1   # nowhere to write the drive's log: do not run
log "drive $n: supervisor started"
{ cat /tmp/mibcp_boot; cat /tmp/mibcp_ride.log; } > $D/boot.txt 2>/dev/null

# only the last KEEP_RIDES drives (names sort by number)
all=$(ls -d $R/rides/ride_[0-9]* 2>/dev/null)
cnt=0; for d in $all; do cnt=$((cnt + 1)); done
for d in $all; do
    [ $cnt -le $KEEP_RIDES ] && break
    rm -rf "$d" && log "old drive log $d removed"
    cnt=$((cnt - 1))
done

# carplayd and hookctl from RAM
cp $R/carplayd $BIN/mcp_carplayd && cp $R/hookctl $BIN/mcp_hookctl && chmod 755 $BIN/mcp_carplayd $BIN/mcp_hookctl ||
    { log "cannot copy carplayd/hookctl to RAM - CarPlay not started"; exit 1; }

# this start must use the hook (lsd.sh wrote this before the HMI started)
BOOTMSG=$(cat /tmp/mibcp_boot 2>/dev/null)
case "$BOOTMSG" in
    *"not used"*|*paused*|"") START=stock ;;
    *"hook used for this start"*|*"ride mode, unconfirmed starts"*) START=hook ;;
    *) START=stock ;;
esac
if [ $START = stock ]; then
    log "this start is stock (${BOOTMSG:-no start marker}) - no phone program, the dongle kept quiet"
    $BIN/mcp_carplayd -Q $HOLD_ARGS >> $D/carplayd.log 2>&1
    log "hold ended, exit code $?"
    sync
    exit 0
fi

# faster start: the phone program starts now, before the HMI is up - the
# dongle and the phone connect meanwhile; carplayd shows the phone screen once
# the hook answers + HMI_SETTLE_MS. If the hook never answers, the phone
# program is stopped and the dongle kept quiet (no phone without a screen).
rm -f /tmp/mcp_nohook
( N=0
  until $BIN/mcp_hookctl PING > /dev/null 2>&1; do
      N=$((N + 1))
      if [ $N -ge ${RIDE_HOOK_WAIT:-180} ]; then
          log "the HMI hook does not answer - phone program stopped"
          echo 1 > /tmp/mcp_nohook
          kill $(cat /tmp/mcp_carplayd.pid 2>/dev/null) 2>/dev/null
          exit 0
      fi
      sleep 1
  done
  log "hook answers" ) &

K=0
grep -q "^keys.takeover *= *1" $R/hook/hook.properties 2>/dev/null && K=1
case "$PHONES" in both|carplay|android) ;; *) log "PHONES=$PHONES unknown - both used"; PHONES=both ;; esac
# start on: the screen chosen last (ride/last_screen, written by carplayd),
# always the phone's, or always the car's
LAST=$(cat $R/ride/last_screen 2>/dev/null)
case "$START_ON" in
    car) J=0 ;;
    phone) J=1 ;;
    *) J=1; [ "$LAST" = car ] && J=0 ;;
esac
case "$MENU_WAIT_MS" in [1-9][0-9]|[1-9][0-9][0-9]|[1-9][0-9][0-9][0-9]) ;; *) MENU_WAIT_MS=500 ;; esac
case "$HMI_SETTLE_MS" in [0-9]|[0-9][0-9]|[0-9][0-9][0-9]|[0-9][0-9][0-9][0-9]|[0-9][0-9][0-9][0-9][0-9]) ;; *) HMI_SETTLE_MS=5000 ;; esac
# pictures per second asked from the phone (drives 17-29: at 30 the decoder fell
# behind with a moving map - freezes, the "previous song" picture); 20-60
case "$VIDEO_FPS" in 2[0-9]|[3-5][0-9]|60) ;; *) log "VIDEO_FPS=$VIDEO_FPS unknown - 20 used"; VIDEO_FPS=20 ;; esac
# a fresh keyframe every VIDEO_REFRESH_S s while CarPlay is shown (drives 30-59:
# parts of an earlier screen stayed); 0 = off
case "$VIDEO_REFRESH_S" in 0|[2-9]|[1-9][0-9]) ;; *) log "VIDEO_REFRESH_S=$VIDEO_REFRESH_S unknown - 10 used"; VIDEO_REFRESH_S=10 ;; esac
OPTS="-o 250 -w $MENU_WAIT_MS -s 60 -k $K -y $PHONES -e $HMI_SETTLE_MS -j $J -J $R/ride/last_screen -F $VIDEO_FPS -I $VIDEO_REFRESH_S"
log "options: $OPTS $CARPLAYD_ARGS (start on: $START_ON${LAST:+, last: $LAST})"

# the hook's RAM log to the card each minute (only when it grew), until the drive
# ends; in the first minute every 15 s (drives 18/19/22/26/27: starts shorter
# than a minute left no hook log at all)
( last=0; n=0
  while true; do
      n=$((n + 1))
      if [ $n -le 4 ]; then sleep 15; else sleep 60; fi
      s=$(ls -l /tmp/mibcp.log 2>/dev/null | awk '{print $5}')
      if [ -n "$s" ] && [ "$s" != "$last" ]; then cp /tmp/mibcp.log $D/hook.log 2>/dev/null; last=$s; fi
      cp /tmp/mibcp_ride.log $D/ride_ok.log 2>/dev/null
      echo $SECONDS > $D/alive   # how long this drive ran (the unit is switched off, not stopped)
      sync
  done ) &
COPIER=$!

# the held picture (ride.conf VIDEO_RELEASE): auto = the picture delay test's
# result, read at every start of carplayd (the test runs during a drive)
release_opt() {
    v=$VIDEO_RELEASE
    [ "$v" = auto ] && v=$(cat $R/vtest/best 2>/dev/null)
    case "$v" in aud|eoseq|eos|skip) echo "-r $v" ;; *) echo "-r off" ;; esac
}
# the launcher's picture delay test needs the decoder: it writes its process
# id to /tmp/mcp_bench and stops carplayd; we wait while it runs (at most 10
# minutes), then start carplayd again (not counted as a restart)
bench_wait() {
    b=$(cat /tmp/mcp_bench 2>/dev/null)
    [ -n "$b" ] && kill -0 "$b" 2>/dev/null || return 1
    log "paused for the picture delay test"
    w=0
    while [ -f /tmp/mcp_bench ] && kill -0 "$b" 2>/dev/null && [ $w -lt 600 ]; do sleep 1; w=$((w + 1)); done
    rm -f /tmp/mcp_bench
    log "picture delay test over after ${w} s - phone program started again"
    return 0
}

tries=0
while true; do
    REL=$(release_opt)
    log "carplayd start (restart $tries of $MAX_RESTARTS, picture release: ${REL#-r })"
    $BIN/mcp_carplayd $OPTS $REL $CARPLAYD_ARGS >> $D/carplayd.log 2>&1 &
    echo $! > /tmp/mcp_carplayd.pid
    wait $!
    rc=$?
    log "carplayd ended, exit code $rc"
    sync
    [ -f /tmp/mcp_nohook ] && { GAVEUP=1; break; }
    bench_wait && continue
    [ -f $R/ride/on ] || { log "ride switch gone (card out or Pause) - not restarted"; break; }
    tries=$((tries + 1))
    [ $tries -gt $MAX_RESTARTS ] && { log "ended $tries times - not restarted this drive"; GAVEUP=1; break; }
    sleep 5
done
kill $COPIER 2>/dev/null
cp /tmp/mibcp.log $D/hook.log 2>/dev/null
sync
# CarPlay gave up: keep the dongle quiet for the rest of the drive (heartbeats
# only, no CarPlay; the phone stays on the car's Bluetooth) - without a host it
# restarts every ~10 s and the car shows a USB error each time
if [ -n "$GAVEUP" ]; then
    log "dongle kept quiet (hold) for the rest of the drive"
    $BIN/mcp_carplayd -Q $HOLD_ARGS >> $D/carplayd.log 2>&1
    log "hold ended, exit code $?"
    sync
fi
