#!/bin/ksh
# vtest.sh - picture delay test (launcher: Phone_Diagnostics -> Picture delay
# test). The car's video decoder hands a picture out only when the next one
# arrives (docs/NVDEC_RESEARCH.md). This plays a real iPhone recording
# (vtest.dat: raw H.264, not named .h264 - the car's media player lists
# video files) at 10 pictures a second, once without help and once per way of
# releasing the held picture, and measures the delay from feeding a picture to
# getting it back. A way counts only if every picture comes back bit-identical
# (Adler-32 of each decoded picture) and the delay is clearly lower. The best
# one goes to mibcarplay/vtest/best; ride mode uses it (ride.conf
# VIDEO_RELEASE=auto) from the next start of the phone program on.
#
# Reads the card and the unit's decoder only; nothing on the unit is changed.
# Ride mode's phone program is paused for the test (/tmp/mcp_bench: the
# supervisor waits and starts it again afterwards).
#
# Test overrides: MCP_SD, MCP_BIN (RAM folder), MCP_OMXLIB (decoder library),
# MCP_VTEST_WAYS, MCP_VTEST_FPS, MCP_BENCH, MCP_CPPID (the supervisor's files).
export PATH=/proc/boot:/bin:/usr/bin:/sbin:/usr/sbin:/mnt/app/armle/bin:/mnt/app/armle/usr/bin:/mnt/app/armle/sbin:/mnt/app/armle/usr/sbin
export LD_LIBRARY_PATH=${MCP_LIBPATH:-/mnt/app/root/lib-target:/proc/boot:/lib:/usr/lib:/lib/dll:/mnt/app/armle/lib:/mnt/app/armle/usr/lib}
export NV_ENV_AVP_FILEPATH=/var/avp
SD=${MCP_SD:-/fs/sda0}
R=$SD/mibcarplay
BIN=${MCP_BIN:-/tmp}
OUT=$R/vtest
# in the order preferred when about equally fast: skip and aud are plain
# H.264 anywhere; end of sequence / end of stream are meant before a keyframe
WAYS=${MCP_VTEST_WAYS:-"skip aud eoseq eos"}
FPS=${MCP_VTEST_FPS:-10}
CLIP=$R/vtest.dat
BENCH=${MCP_BENCH:-/tmp/mcp_bench}       # supervisor.sh waits while it exists
PIDF=${MCP_CPPID:-/tmp/mcp_carplayd.pid} # the running carplayd (supervisor.sh)
LIBOPT=""; [ -n "${MCP_OMXLIB:-}" ] && LIBOPT="-l $MCP_OMXLIB"

say() { echo "   $*"; }
mount -uw $SD 2>/dev/null
if [ ! -f $R/omxdec ] || [ ! -f $CLIP ]; then
    say "[ FAIL ]  test files missing on the card (omxdec, vtest.dat)"
    exit 1
fi
mkdir -p $OUT 2>/dev/null
cp $R/omxdec $BIN/mcp_omxdec && chmod 755 $BIN/mcp_omxdec || { say "[ FAIL ]  cannot copy the test program to RAM"; exit 1; }

# the decoder: ride mode's phone program gives it up for the test
echo $$ > $BENCH
trap 'rm -f $BENCH' EXIT INT TERM
pid=$(cat $PIDF 2>/dev/null)
if [ -n "$pid" ] && kill -0 "$pid" 2>/dev/null; then
    say "the phone program is paused for the test (it starts again by itself)"
    kill "$pid" 2>/dev/null
    n=0
    while kill -0 "$pid" 2>/dev/null && [ $n -lt 20 ]; do sleep 1; n=$((n + 1)); done
    sleep 2
fi

# one run: way -> $OUT/run_<way>.txt; sets AVG MAX OK (1 = decoded, no errors)
run() {
    f=$OUT/run_$1.txt
    $BIN/mcp_omxdec $LIBOPT -z -p -f $FPS -R $1 -k 1000 -T 120 $CLIP > $f 2>&1
    l=$(grep "^RESULT latency" $f)
    AVG=${l#*avg }; AVG=${AVG%% *}; AVG=${AVG%%.*}
    MAX=${l#*max }; MAX=${MAX%% *}; MAX=${MAX%%.*}
    case "$AVG" in ""|*[!0-9]*) AVG=-1 ;; esac
    case "$MAX" in ""|*[!0-9]*) MAX=-1 ;; esac
    OK=0; grep -q "^RESULT verdict: DECODED_OK" $f && OK=1
    PICS=$(grep "^RESULT .*decoded" $f); PICS=${PICS#*decoded }; PICS=${PICS%% *}
}

n_all=1; for w in $WAYS; do n_all=$((n_all + 1)); done
i=1
say "run $i of $n_all: as now (no help) - about 30 s"
run off
A0=$AVG; P0=$PICS; F0=$(grep "^FRAME" $OUT/run_off.txt)
{ echo "picture delay test, $FPS pictures/s, $(grep -c '^FRAME' $OUT/run_off.txt) pictures"
  echo "off: avg $AVG ms, max $MAX ms, pictures $PICS, decoded ok $OK"; } > $OUT/result.txt
if [ $OK != 1 ] || [ $A0 -le 0 ] || [ -z "$F0" ]; then
    say "[ FAIL ]  the decoder did not play the test picture - nothing changed"
    say "          (details: mibcarplay/vtest/run_off.txt)"
    echo "result: the plain run failed - nothing chosen" >> $OUT/result.txt
    echo off > $OUT/best
    exit 1
fi
say "[  OK  ]  as now: $A0 ms on average (most $MAX ms)"

GOOD=""; FAST=-1
for w in $WAYS; do
    i=$((i + 1))
    say "run $i of $n_all: release by \"$w\""
    run $w
    F=$(grep "^FRAME" $OUT/run_$w.txt)
    same=0; [ "$F" = "$F0" ] && [ "$PICS" = "$P0" ] && same=1
    echo "$w: avg $AVG ms, max $MAX ms, pictures $PICS, decoded ok $OK, pictures identical $same" >> $OUT/result.txt
    if [ $OK = 1 ] && [ $same = 1 ] && [ $AVG -ge 0 ]; then
        say "[  OK  ]  $w: $AVG ms on average (most $MAX ms), pictures exact"
        # clearly faster than the plain run (below 70 %)
        if [ $((AVG * 10)) -lt $((A0 * 7)) ]; then
            GOOD="$GOOD $w:$AVG"
            [ $FAST -lt 0 ] || [ $AVG -lt $FAST ] && FAST=$AVG
        fi
    elif [ $OK = 1 ]; then
        say "[ WARN ]  $w: pictures not exact - not used"
    else
        say "[ WARN ]  $w: the decoder did not play it right - not used"
    fi
done
# the first (preferred) way within 5 ms or 10 % of the fastest one
BEST=off; BA=$A0
SLACK=$((FAST / 10)); [ $SLACK -lt 5 ] && SLACK=5
for g in $GOOD; do
    if [ ${g#*:} -le $((FAST + SLACK)) ]; then BEST=${g%%:*}; BA=${g#*:}; break; fi
done
echo $BEST > $OUT/best
echo "result: $BEST" >> $OUT/result.txt
sync
echo ""
if [ $BEST = off ]; then
    say "RESULT: no way was clearly faster - the picture stays as it is"
else
    say "RESULT: \"$BEST\" is faster: $A0 ms -> $BA ms on average"
    say "        used when the phone program starts again (in ride mode: now)"
fi
say "(details on the card: mibcarplay/vtest/result.txt)"
exit 0
