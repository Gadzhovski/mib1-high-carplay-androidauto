#!/bin/ksh
# act.sh <action> - every entry of the MIB1 HIGH CarPlay / Android Auto launcher (green
# engineering menu) runs here. The menu (launcher.esd, made by menu.py) calls
# one small file per entry in actions/, which starts this script with the
# entry's action name.
#
# The unit is only changed by the phone engine's own install scripts
# (mibcarplay/hook/*.sh, called unchanged); everything else here reads the
# unit and writes to the SD card only.
#
# Test overrides (never set on the unit): MCP_SD (card root), MCP_APP
# (/mnt/app), MCP_LSD, MCP_SHELL, MCP_LOCK, MCP_PATH, MCP_HOMEDIR,
# MCP_FUNCS_ONLY (define the functions, run nothing), plus the engine's own
# MCP_* variables, passed through unchanged.

A=${1:-status}
export PATH=${MCP_PATH:-/proc/boot:/bin:/usr/bin:/sbin:/usr/sbin:/mnt/app/armle/bin:/mnt/app/armle/usr/bin:/mnt/app/armle/sbin:/mnt/app/armle/usr/sbin}
# the green menu may start us on the radio processor: run on the MMX, where
# the card is /fs/sda0
if [ -z "${MCP_SD:-}" ] && [ ! -d /fs/sda0/MIB1_HIGH_CarPlay_AndroidAuto ]; then
    exec on -f mmx /bin/ksh /net/mmx/fs/sda0/MIB1_HIGH_CarPlay_AndroidAuto/launcher/act.sh "$@"
fi
SD=${MCP_SD:-/fs/sda0}
APP=${MCP_APP:-/mnt/app}
LSD=${MCP_LSD:-$APP/eso/hmi/lsd}
SH=${MCP_SHELL:-/bin/ksh}
HOME_D=${MCP_HOMEDIR:-$SD/MIB1_HIGH_CarPlay_AndroidAuto}   # the launcher's folder on the card
ENG=$SD/mibcarplay                   # the phone engine (CarPlay + Android Auto) on the card
LOCK=${MCP_LOCK:-/tmp/mcp_launcher.lock}
VERSION=$(cat $HOME_D/VERSION 2>/dev/null)
MP=${MCP_MIBPATCH:-$ENG/mibpatch}     # the fingerprint helper: which unit software we know (known_firmwares.txt)
JXE=${MCP_JXE:-/ifs/lsd.jxe}           # the screen software's Java image

# ---- look -------------------------------------------------------------------
rule()  { echo "  ========================================================"; }
thin()  { echo "  ------------------------------------------------------------------------------------------------"; }   # the menu font draws - narrower than =
head_() { rule; echo "   $1"; echo "   MIB1 HIGH CarPlay / Android Auto${VERSION:+  v$VERSION}"; rule; }
sect()  { echo ""; echo "   $1"; thin; }
step()  { # n total title: "Step n of total - pct% | title"
    echo ""; echo "   Step $1 of $2  -  $(( $1 * 100 / $2 ))%   |   $3"; thin; }
ok()    { echo "   [  OK  ]  $*"; }
warn()  { echo "   [ WARN ]  $*"; }
bad()   { echo "   [ FAIL ]  $*"; }
note()  { echo "             $*"; }
say()   { echo "   $*"; }
done_() { echo ""; rule; echo "   $*"; rule; }

# ---- card log ---------------------------------------------------------------
log() { echo "[$A] $*" >> $HOME_D/launcher.log 2>/dev/null; }   # (the unit has no date command)
card_rw() { mount -uw $SD 2>/dev/null; }

# ---- one entry at a time -----------------------------------------------------
busy() {
    if [ -f $LOCK ]; then
        set -- $(cat $LOCK 2>/dev/null)
        if [ -n "$1" ] && kill -0 "$1" 2>/dev/null; then
            head_ "busy"
            say "\"$2\" is still running - wait until it says DONE,"
            say "then try again. (Do not press Back, do not pull the card.)"
            return 0
        fi
    fi
    return 1
}

# ---- helpers ------------------------------------------------------------------
same() { [ -f "$1" ] && [ -f "$2" ] && [ "$(cat "$1")" = "$(cat "$2")" ]; }
lsd_id() { $MP id $LSD/lsd.sh lsd.sh 2>/dev/null; }   # "original S1054" / "patched S1054" / "older S1054" / "unknown"
older_hook() { case "$(lsd_id)" in "older "*) return 0 ;; esac; return 1; }
have() { [ -f "$1" ]; }
value_of() { # file key -> the value of "key = value" / "key=value" (first match)
    while IFS= read -r l || [ -n "$l" ]; do
        case "$l" in
            "$2"*=*) l=${l#*=}; l=${l# }; echo "$l"; return 0 ;;
        esac
    done < "$1"
    return 1
}
# a line exactly as given (backslashes kept): the unit's ksh has print -r
# built in (printf is not on the unit); bash (PC tests) has printf
if [ "$(print -r -- 'a\nb' 2>/dev/null)" = 'a\nb' ]; then
    raw() { print -r -- "$1"; }
else
    raw() { printf '%s\n' "$1"; }
fi
tile_text() { # the MENU tile's name from the Phones setting and the tile.style (long, short, twolines)
    st=$(value_of $ENG/hook/hook.properties tile.style 2>/dev/null)
    ph=$(value_of $ENG/ride/ride.conf PHONES 2>/dev/null)
    case "$ph" in
        carplay) echo "CarPlay" ;;
        android) echo "Android Auto" ;;
        *) case "$st" in
               short) echo "CarPlay" ;;
               twolines) raw 'CarPlay\nAndroid Auto' ;;   # "\n" = a line break for the hook (Java properties)
               *) echo "CarPlay / Android Auto" ;;
           esac ;;
    esac
}
set_line() { # file key value: "key=value" (replaced or added); the old file kept as file.bak
    f=$1; k=$2; v=$3; t=$f.new; found=0
    [ -f "$f" ] || : > "$f"
    [ -f "$f.bak" ] || cat "$f" > "$f.bak"
    while IFS= read -r l || [ -n "$l" ]; do
        case "$l" in
            "$k="*|"$k "*=*) raw "$k=$v"; found=1 ;;
            *) raw "$l" ;;   # raw, not echo: ksh's echo turns "\n" into a line break
        esac
    done < "$f" > "$t"
    [ $found = 1 ] || raw "$k=$v" >> "$t"
    cat "$t" > "$f" && rm -f "$t"
}
engine() { # script under mibcarplay/: run it unchanged
    if [ ! -f $ENG/$1 ]; then
        bad "the phone engine is missing on the card ($1)"
        note "copy the whole card folder again"
        return 1
    fi
    $SH $ENG/$1
}

# ---- progress of long runs in plain words -----------------------------------------
# The test runner prints "[####....]  42% step 18/40 01:44/25:00 s45_omx_4slices
# (max 45 s)" every few seconds. pretty() shows it as a bar of even width (# and
# _ are equally wide in the menu font), "step 18 of 40", and what is tested,
# named after the test plan's section titles - only when a new step starts or
# the percentage moved on by 10, so the 8-line window is not filled with repeats.
PM=""
cap() { # first letter upper case (portable: no typeset -u)
    r=${1#?}
    case "${1%"$r"}" in
        a) echo "A$r" ;; b) echo "B$r" ;; c) echo "C$r" ;; d) echo "D$r" ;; e) echo "E$r" ;; f) echo "F$r" ;;
        g) echo "G$r" ;; h) echo "H$r" ;; i) echo "I$r" ;; j) echo "J$r" ;; k) echo "K$r" ;; l) echo "L$r" ;;
        m) echo "M$r" ;; n) echo "N$r" ;; o) echo "O$r" ;; p) echo "P$r" ;; q) echo "Q$r" ;; r) echo "R$r" ;;
        s) echo "S$r" ;; t) echo "T$r" ;; u) echo "U$r" ;; v) echo "V$r" ;; w) echo "W$r" ;; x) echo "X$r" ;;
        y) echo "Y$r" ;; z) echo "Z$r" ;; *) echo "$1" ;;
    esac
}
plan_map() { # PM = "|step=Section title|..." from the plans on the card
    PM="|"
    for f in $ENG/plan.txt $ENG/plan_hook.txt; do
        [ -f $f ] || continue
        sec=""
        while IFS= read -r l; do
            case "$l" in
                "# --- "*)
                    t=${l#"# --- "}; t=${t#*. }; t=${t%%"("*}; t=${t%%:*}; t=${t%%" - "*}; t=${t%%---*}
                    while :; do case "$t" in *" ") t=${t% } ;; *) break ;; esac; done
                    sec="$(cap "$t")" ;;
                [a-z]*)
                    set -- $l
                    case "$2" in [0-9]*) PM="$PM$1=$sec|" ;; esac ;;
            esac
        done < $f
    done
}
word() { # one part of a step name in plain words
    case "$1" in
        omx) echo "video decoder" ;;      dm) echo "display" ;;           disptest) echo "display test" ;;
        vidplay) echo "video playback" ;; hmi|lsd) echo "screen software" ;; slog) echo "system log" ;;
        usbprobe) echo "USB devices" ;;   usb) echo "USB" ;;              dsi) echo "car services" ;;
        rcc) echo "radio processor" ;;    mmx) echo "main processor" ;;   pidin) echo "processes" ;;
        meminfo|mem) echo "memory" ;;     hogs) echo "processor load" ;;  mounts) echo "drives" ;;
        uname) echo "system" ;;           selftest) echo "self-test" ;;   iomedia) echo "music player" ;;
        carplay) echo "CarPlay" ;;        cores) echo "crash reports" ;;  ping) echo "answers" ;;
        sw) echo "software" ;;            nowp) echo "no weighting" ;;    procs) echo "programs" ;;
        etc) echo "settings" ;;           libs) echo "libraries" ;;       info) echo "information" ;;
        *) echo "$1" ;;
    esac
}
words() { # s45_omx_4slices -> "video decoder 4slices"
    x=${1#*_}; o=""
    while :; do case "$x" in *_*) o="$o$(word ${x%%_*}) "; x=${x#*_} ;; *) break ;; esac; done
    echo "$o$(word $x)"
}
bar() { # pct -> 20 cells
    k=$(( $1 / 5 )); b=""; i=0
    while [ $i -lt 20 ]; do if [ $i -lt $k ]; then b="$b#"; else b="${b}_"; fi; i=$((i + 1)); done
    echo "$b"
}
pretty() {
    [ -n "$PM" ] || plan_map
    ls_=""; lp=-100
    while IFS= read -r l; do
        case "$l" in
            "["*"]"*"%"*)
                set -- $l
                p=${2%\%}
                case "$p" in *[!0-9]*|"") echo "$l"; continue ;; esac
                if [ "$3" = all ]; then
                    echo ""; echo "   100%   $(bar 100)   all $4 steps done in $8"
                elif [ "$3" = step ] && { [ "$4" != "$ls_" ] || [ $p -ge $((lp + 10)) ]; }; then
                    ls_=$4; lp=$p
                    d=${PM#*"|$6="}; if [ "$d" = "$PM" ]; then d=""; else d=${d%%"|"*}; fi
                    echo "   $p%   $(bar $p)   step ${4%/*} of ${4#*/}   ${5%/*} / ${5#*/}"
                    t="${d:+$d: }$(words $6)"
                    while [ ${#t} -gt 54 ]; do t=${t%?}; done   # one screen line
                    echo "            $t"
                fi ;;
            *) echo "$l" ;;
        esac
    done
}

# ---- compatibility check (read-only) -----------------------------------------
# sets CHK_FAIL / CHK_WARN; the report goes to the screen and to the card
check() {
    CHK_FAIL=0; CHK_WARN=0
    f() { bad "$@"; CHK_FAIL=$((CHK_FAIL + 1)); }
    w() { warn "$@"; CHK_WARN=$((CHK_WARN + 1)); }

    step 1 5 "Head unit"
    u=$(uname -a 2>/dev/null)
    case "$u" in
        *QNX*6.5*Tegra2*) ok "MIB1 High hardware (NVIDIA Tegra 2, QNX 6.5)" ;;
        *) f "not a MIB1 High unit: ${u:-unknown}" ;;
    esac
    vi=$APP/version_info.txt
    hmi=$(value_of $vi "HMI " 2>/dev/null); oem=$(value_of $vi "OEM " 2>/dev/null)
    reg=$(value_of $vi "Region " 2>/dev/null)
    kn=""; ks=""
    $MP list > /tmp/mcp_fw_$$.txt 2>/dev/null
    while read -r n t hv st; do [ "$hv" = "$hmi" ] && { kn="$n ($t)"; ks=$st; }; done < /tmp/mcp_fw_$$.txt
    rm -f /tmp/mcp_fw_$$.txt
    if [ -z "$hmi" ]; then
        f "software version unknown ($vi not readable)"
    elif [ "$ks" = driven ]; then
        ok "software $hmi = $kn - tested in a car"
    elif [ -n "$ks" ]; then
        w "software $hmi = $kn - checked, not yet tested in a car"
    else
        w "software $hmi - not known to this version of the tool"
    fi
    case "$($MP id $JXE lsd.jxe 2>/dev/null)" in
        "original "*) ok "screen software checked (fingerprint known)" ;;
        *) [ -f $JXE ] && w "screen software: fingerprint not known - the phone hook may not fit" ;;
    esac
    case "$oem" in
        VW) ok "brand VW${reg:+, region $reg}" ;;
        "") w "brand unknown" ;;
        *) w "brand $oem - only VW units are tested" ;;
    esac

    step 2 5 "Screen software start file"
    id=$(lsd_id)
    case "$id" in
        "original "*) ok "original of ${id#* } - can be installed" ;;
        "patched "*) ok "installed (hook in place, ${id#* })" ;;
        "older "*) ok "an earlier hook version - Install updates it" ;;
        *) if [ ! -x $MP ] && [ ! -f $MP ]; then f "mibcarplay/mibpatch missing on the card"
           elif [ -f $LSD/lsd.sh ]; then f "not a version this tool knows - install would refuse"; note "(nothing is changed on such a unit)"
           else f "not found ($LSD/lsd.sh)"; fi ;;
    esac

    step 3 5 "Picture and sound"
    for x in root/lib-target/libnvomx.so:"video decoder (NVIDIA)" \
             armle/usr/lib/libEGL.so.1:"graphics (EGL)" \
             armle/usr/lib/libGLESv2.so.1:"graphics (OpenGL ES 2)" \
             eso/bin/apps/DMRCClient:"screen switching" \
             root/lib-target/libnvaudio.so:"sound channels and microphone" \
             armle/usr/sbin/io-media-nvidia:"music path (stereo)"; do
        p=${x%%:*}; n=${x#*:}
        if have $APP/$p; then ok "$n"; else f "$n missing ($p)"; fi
    done

    step 4 5 "SD card"
    m=0
    for p in carplayd hookctl usbprobe mibpatch hook/install.sh hook/mibcp.jar ride/supervisor.sh; do
        have $ENG/$p || { f "file missing on the card: mibcarplay/$p"; m=1; }
    done
    [ $m = 0 ] && ok "all files on the card${VERSION:+ (v$VERSION)}"
    fr=$(df -k $SD 2>/dev/null | tail -1)
    set -- $fr
    if [ $# -ge 4 ] && [ "$4" -eq "$4" ] 2>/dev/null; then
        if [ "$4" -ge 204800 ]; then ok "free space $(( $4 / 1024 )) MB"
        else w "only $(( $4 / 1024 )) MB free - drive logs need room"; fi
    else
        w "free space unknown"
    fi

    step 5 5 "Dongle"
    if [ -f $ENG/usbprobe ]; then
        if $ENG/usbprobe -t 3 2>/dev/null | grep -q "1314:152[01]"; then
            ok "Carlinkit CPC200-CCPA connected"
        else
            w "not found - plug the dongle into the car's USB port"
        fi
    fi
}

verdict() {
    if [ $CHK_FAIL -gt 0 ]; then
        done_ "RESULT: NOT SUPPORTED - do not install ($CHK_FAIL problem(s))"
    elif [ $CHK_WARN -gt 0 ]; then
        done_ "RESULT: PROBABLY COMPATIBLE - $CHK_WARN warning(s), see above"
    else
        done_ "RESULT: COMPATIBLE - ready for CarPlay / Android Auto"
    fi
}

# ---- settings on the card -------------------------------------------------------
settings_now() {
    ph=$(value_of $ENG/ride/ride.conf PHONES 2>/dev/null)
    k=$(value_of $ENG/hook/hook.properties keys.takeover 2>/dev/null)
    a=$(value_of $ENG/ride/ride.conf CARPLAYD_ARGS 2>/dev/null)
    case "$ph" in carplay) say "phones:                  CarPlay only" ;;
                  android) say "phones:                  Android Auto only" ;;
                  *) say "phones:                  CarPlay + Android Auto" ;; esac
    case "$k" in 1) say "steering-wheel buttons:  phone (voice, PHONE, MEDIA)" ;;
                 *) say "steering-wheel buttons:  the car's own" ;; esac
    case "$a" in *siri=9*) say "voice / call volume:     louder" ;;
                 *) say "voice / call volume:     normal" ;; esac
    tl=$(value_of $ENG/hook/hook.properties tile.look 2>/dev/null)
    case "$tl" in 0) say "MENU tile:               the car's own (MirrorLink)" ;;
                  *) tn=$(value_of $ENG/hook/hook.properties tile.text 2>/dev/null)
                     case "$tn" in *'\n'*) tn="${tn%%\\n*} / ${tn#*\\n} (2 lines)" ;; esac
                     say "MENU tile:               ours, $tn" ;; esac
    so=$(value_of $ENG/ride/ride.conf START_ON 2>/dev/null)
    case "$so" in phone) say "start on:                the phone screen" ;;
                  car) say "start on:                the car's screen" ;;
                  *) say "start on:                the screen used last" ;; esac
    vr=$(value_of $ENG/ride/ride.conf VIDEO_RELEASE 2>/dev/null)
    vb=$(cat $ENG/vtest/best 2>/dev/null)
    case "$vr" in
        off) say "picture delay:           as before (always)" ;;
        aud|eoseq|eos|skip) say "picture delay:           faster ($vr)" ;;
        *) case "$vb" in
               aud|eoseq|eos|skip) say "picture delay:           faster (the delay test found: $vb)" ;;
               off) say "picture delay:           as before (the test found nothing faster)" ;;
               *) say "picture delay:           as before (the delay test was not run yet)" ;;
           esac ;;
    esac
    fr=$(value_of $ENG/ride/ride.conf VIDEO_FPS 2>/dev/null)
    case "$fr" in 2[0-9]|[3-5][0-9]|60) ;; *) fr=20 ;; esac
    say "pictures per second:     $fr at most"
}

# the last drive at a glance (supervisor's ride.log, alive, carplayd.log)
last_drive() {
    [ -f $ENG/rides/next ] || return 0
    r=$(( $(cat $ENG/rides/next) - 1 )); p=$r
    while [ ${#p} -lt 4 ]; do p=0$p; done
    D=$ENG/rides/ride_$p
    [ -f $D/ride.log ] || return 0
    sect "Last drive (ride_$p)"
    starts=0; stock=0; gave=0; nohook=0
    while IFS= read -r l; do
        case "$l" in
            *"carplayd start (restart"*) starts=$((starts + 1)) ;;
            *"paused for the picture delay test"*) starts=$((starts - 1)) ;;   # started again after it: not a restart
            *"this start is stock"*) stock=1 ;;
            *"dongle kept quiet"*) gave=1 ;;
            *"does not answer"*) nohook=1 ;;
        esac
    done < $D/ride.log
    a=$(cat $D/alive 2>/dev/null)
    case "$a" in [0-9]*) say "about $(( (a + 30) / 60 )) min" ;; *) say "length unknown (under a minute?)" ;; esac
    if [ $stock = 1 ]; then
        warn "a stock start (the hook was not used) - see Status above"
    elif [ $nohook = 1 ]; then
        bad "the car's screen software did not answer - phone program stopped"
    elif [ $gave = 1 ]; then
        bad "the phone program stopped $starts times and gave up"
    elif [ $starts = 0 ]; then
        warn "the phone program did not start (yet) - see the details"
    elif [ $starts -gt 1 ]; then
        warn "the phone program restarted $((starts - 1)) time(s)"
    else
        ok "the phone program ran the whole drive"
    fi
    if [ -f $D/carplayd.log ]; then
        kinds=""
        grep -q "phone connected: CarPlay" $D/carplayd.log && kinds="CarPlay"
        grep -q "phone connected: Android Auto" $D/carplayd.log && kinds="${kinds:+$kinds + }Android Auto"
        say "phones connected:  ${kinds:-none}"
        # the picture: the decoder refused to start (the program restarted
        # itself), or a phone connected but nothing was ever shown
        nd=$(grep -c "the decoder did not start" $D/carplayd.log)
        [ "$nd" -gt 0 ] 2>/dev/null && warn "the picture did not start $nd time(s) - the phone program restarted itself"
        v=$(grep "hook [01] .*video in " $D/carplayd.log | tail -1)
        if [ -n "$kinds" ] && [ -n "$v" ]; then
            vin=${v##*video in }; vin=${vin%% *}
            sh=${v##* shown }; sh=${sh%% *}
            if [ "$sh" -gt 0 ] 2>/dev/null; then
                ok "the phone's picture was shown"
            elif [ "$vin" -gt 0 ] 2>/dev/null; then
                bad "the phone's picture arrived but was never shown (black screen)"
            fi
        fi
        # picture quality: skips (the decoder fell behind, a jump in the
        # picture) and the most the processor was busy (stats every ~30 s)
        if [ -n "$kinds" ] && [ -n "$v" ]; then
            sk=$(grep -c "decoder behind" $D/carplayd.log)
            if [ "$sk" -eq 0 ] 2>/dev/null; then
                ok "picture smooth: no skips"
            elif [ "$sk" -le 3 ] 2>/dev/null; then
                say "picture skipped $sk time(s) (a short jump)"
            else
                warn "picture skipped $sk times - please bring the card"
            fi
            fr=$(grep "^stats: picture rate asked" $D/carplayd.log | tail -1)
            if [ -n "$fr" ]; then
                fa=${fr#*asked }; fa=${fa%%/s*}
                fz=${fr#*freezes }; fz=${fz%% *}
                fw=${fr#*avg }; fw=${fw%% ms*}
                say "pictures asked: $fa per second; the picture stood still $fz time(s) (about $fw ms each)"
            fi
            pmax=0; umax=0
            grep "stats: cpu: process " $D/carplayd.log > /tmp/mcp_cpu_$$.txt 2>/dev/null
            while IFS= read -r l; do
                pv=${l#*process }; pv=${pv%% *}
                uv=${l#*unit }; uv=${uv%% *}
                [ "$pv" -gt "$pmax" ] 2>/dev/null && pmax=$pv
                [ "$uv" -gt "$umax" ] 2>/dev/null && umax=$uv
            done < /tmp/mcp_cpu_$$.txt
            rm -f /tmp/mcp_cpu_$$.txt
            [ "$umax" -gt 0 ] && say "processor: unit up to $umax %, CarPlay up to $pmax % of 1 core"
            # the decoder's delay (stats every minute: average and most of that minute)
            dsum=0; dn=0; dmx=0
            grep "stats: picture delay avg " $D/carplayd.log > /tmp/mcp_dly_$$.txt 2>/dev/null
            while IFS= read -r l; do
                av=${l#*delay avg }; av=${av%% *}
                mx=${l#*ms, max }; mx=${mx%% *}
                [ "$av" -ge 0 ] 2>/dev/null || continue
                dsum=$((dsum + av)); dn=$((dn + 1))
                [ "$mx" -gt "$dmx" ] 2>/dev/null && dmx=$mx
            done < /tmp/mcp_dly_$$.txt
            rm -f /tmp/mcp_dly_$$.txt
            how=$(grep "^video: held picture released" $D/carplayd.log | tail -1)
            case "$how" in *" by "*) how="faster: ${how##* by }" ;; *) how="as before" ;; esac
            [ $dn -gt 0 ] && say "picture delay: about $((dsum / dn)) ms on average, most $dmx ms ($how)"
        fi
        nc=$(grep -c "cluster: call state" $D/carplayd.log)
        [ "$nc" -gt 0 ] 2>/dev/null && say "calls on the dashboard: $nc update(s)"
        t=$(grep "stats: dongle temperature" $D/carplayd.log | tail -1)
        [ -n "$t" ] && say "dongle temperature: highest ${t##*highest this drive }"
    fi
    note "details: Phone_Diagnostics -> Collect diagnostics"
}

# ---- the entries ------------------------------------------------------------------
run_action() {
case "$A" in
status)
    head_ "Status"
    sect "Installed on the unit"
    engine hook/status.sh
    sect "Settings (on the card)"
    settings_now
    last_drive
    done_ "DONE" ;;
install)
    head_ "Install"
    step 1 2 "Checking the unit"
    check > /dev/null 2>&1
    if [ $CHK_FAIL -gt 0 ]; then
        done_ "NOT INSTALLED - the check found $CHK_FAIL problem(s): run Check"
        return 0
    fi
    ok "the unit is compatible"
    step 2 2 "Installing"
    engine hook/ride_install.sh
    done_ "DONE - restart the unit (hold the power knob ~10 s)" ;;
off)
    head_ "Pause"
    engine hook/ride_off.sh
    done_ "DONE - from the next restart the car starts stock" ;;
uninstall)
    head_ "Remove"
    engine hook/uninstall.sh
    done_ "DONE - restart: the unit is exactly as before" ;;
keys_on|keys_off)
    head_ "Steering-wheel buttons"
    card_rw
    v=1; [ "$A" = keys_off ] && v=0
    set_line $ENG/hook/hook.properties keys.takeover $v
    settings_now
    done_ "SAVED - takes effect at the next start" ;;
phones_both|phones_carplay|phones_android)
    head_ "Phones"
    card_rw
    set_line $ENG/ride/ride.conf PHONES ${A#phones_}
    set_line $ENG/hook/hook.properties tile.text "$(tile_text)"   # the MENU tile's name follows
    settings_now
    note "the dongle is told at the next start; a phone of the other"
    note "kind then does not connect to it at all"
    done_ "SAVED - takes effect at the next start" ;;
tile_long|tile_short|tile_twolines)
    head_ "MENU tile name"
    card_rw
    set_line $ENG/hook/hook.properties tile.style ${A#tile_}
    set_line $ENG/hook/hook.properties tile.text "$(tile_text)"
    set_line $ENG/hook/hook.properties tile.look 1
    settings_now
    [ $A = tile_twolines ] && note "two lines: if the tile shows it in one line or cut, use short"
    done_ "SAVED - takes effect at the next start" ;;
tile_on|tile_off)
    head_ "MENU tile"
    card_rw
    v=1; [ "$A" = tile_off ] && v=0
    set_line $ENG/hook/hook.properties tile.look $v
    settings_now
    done_ "SAVED - takes effect at the next start" ;;
start_last|start_phone|start_car)
    head_ "Start on"
    card_rw
    set_line $ENG/ride/ride.conf START_ON ${A#start_}
    settings_now
    done_ "SAVED - takes effect at the next start" ;;
volume_normal|volume_louder)
    head_ "Voice assistant and call volume"
    card_rw
    v='""'; [ "$A" = volume_louder ] && v='"-g siri=9 -g call=4"'
    set_line $ENG/ride/ride.conf CARPLAYD_ARGS "$v"
    settings_now
    done_ "SAVED - takes effect at the next start" ;;
diagnostics)
    head_ "Collect diagnostics"
    card_rw
    mkdir -p $HOME_D/diagnostics 2>/dev/null
    n=1
    while [ -d $HOME_D/diagnostics/diag_$n ]; do n=$((n + 1)); done
    D=$HOME_D/diagnostics/diag_$n
    mkdir -p $D
    step 1 3 "Logs of this start"
    for f in /tmp/mibcp.log /tmp/mibcp_ride.log /tmp/mibcp_boot $APP/version_info.txt $ENG/hook/actions.log \
             $HOME_D/launcher.log $HOME_D/check_report.txt $ENG/vtest/result.txt; do
        [ -f $f ] && cat $f > $D/$(basename $f) 2>/dev/null
    done
    step 2 3 "Status and settings"
    engine hook/status.sh > $D/status.txt 2>&1
    settings_now > $D/settings.txt 2>&1
    step 3 3 "The last drive"
    if [ -f $ENG/rides/next ]; then
        r=$(( $(cat $ENG/rides/next) - 1 )); p=$r
        while [ ${#p} -lt 4 ]; do p=0$p; done
        [ -d $ENG/rides/ride_$p ] && for f in $ENG/rides/ride_$p/*; do cat $f > $D/last_drive_$(basename $f); done
    fi
    sync
    set -- $D/*
    say "$# files saved"
    done_ "DONE - send this folder from the card: diagnostics/diag_$n"
    note "(in MIB1_HIGH_CarPlay_AndroidAuto)" ;;
vtest)
    head_ "Picture delay test (read-only)"
    say "About 3 minutes. Nothing on the unit is changed. The phone"
    say "picture goes away during the test and comes back by itself."
    card_rw
    engine vtest.sh
    done_ "DONE" ;;
video_auto|video_off)
    head_ "Picture delay"
    card_rw
    v=auto; [ "$A" = video_off ] && v=off
    set_line $ENG/ride/ride.conf VIDEO_RELEASE $v
    settings_now
    done_ "SAVED - takes effect at the next start" ;;
fps_20|fps_25|fps_30)
    head_ "Pictures per second"
    card_rw
    set_line $ENG/ride/ride.conf VIDEO_FPS ${A#fps_}
    settings_now
    done_ "SAVED - takes effect at the next start" ;;
once)
    head_ "Hook for one start (test mode)"
    engine hook/install.sh
    done_ "DONE - restart the unit" ;;
enable)
    head_ "Hook: one more start"
    engine hook/enable.sh
    done_ "DONE - restart the unit" ;;
disable)
    head_ "Hook: switch off"
    engine hook/disable.sh
    done_ "DONE - restart the unit" ;;
car_test)
    head_ "Car test plan"
    if [ ! -f $ENG/plan_hook.txt ] || [ ! -f $ENG/hook/test.sh ]; then
        done_ "NOT ON THIS CARD - the developer test files are not included"
        return 0
    fi
    engine hook/test.sh 2>&1 | pretty
    done_ "DONE" ;;
unit_tests)
    head_ "Unit tests (read-only)"
    mode=$(cat /dev/ooc/startup 2>/dev/null)
    if [ ! -f $ENG/run_tests.sh ] || [ ! -f $ENG/plan.txt ]; then
        done_ "NOT ON THIS CARD - the developer test files are not included"
    elif [ "$mode" = swdl ]; then
        done_ "Software-update mode - not running tests now"
    else
        say "10-25 minutes. About halfway the screen shows colour bars"
        say "for ~15 s; if it stays black afterwards, press MENU or RADIO."
        engine run_tests.sh 2>&1 | pretty
        done_ "DONE - results in mibcarplay/results_N on the card"
    fi ;;
backup)
    head_ "Back up the unit software to the card"
    say "5-10 minutes, read-only, verified."
    engine appimg.sh
    done_ "DONE" ;;
*)
    head_ "?"
    bad "unknown entry: $A" ;;
esac
}

# a copy of the screen output into a card file (new: replace it, else append)
tee_card() { # file [new]
    card_rw
    [ "$2" = new ] && : > $HOME_D/$1 2>/dev/null
    while IFS= read -r l; do echo "$l"; echo "$l" >> $HOME_D/$1 2>/dev/null; done
}
# check runs in a subshell behind the pipe: its counts come back through a file
check_and_save() { check; echo "CHK_FAIL=$CHK_FAIL CHK_WARN=$CHK_WARN" > $HOME_D/.check_result; }

[ -n "${MCP_FUNCS_ONLY:-}" ] && return 0 2>/dev/null
if busy; then exit 0; fi
echo "$$ $A" > $LOCK 2>/dev/null
trap 'rm -f $LOCK' EXIT INT TERM
card_rw
log "start"
if [ "$A" = check ]; then
    { head_ "Compatibility check (read-only)"
      say "Nothing on the unit is changed. About 10 seconds."
      check_and_save; } | tee_card check_report.txt new
    CHK_FAIL=0; CHK_WARN=0
    . $HOME_D/.check_result 2>/dev/null; rm -f $HOME_D/.check_result
    verdict | tee_card check_report.txt
    note "report saved on the card: check_report.txt"
else
    run_action
fi
log "end"
rm -f $LOCK
trap - EXIT INT TERM
exit 0
