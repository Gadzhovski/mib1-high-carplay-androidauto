#!/bin/ksh
# audio_test.sh - one audio routing test through the hook (run from the
# mibcarplay folder by plan_hook.txt):
#
#   audio_test.sh LABEL DEVICE BEEPS [DEVICE BEEPS]...
#
# DEVICE ann1/ann2/mpl1 plays with NVIDIA's nvaudio_play; nv:SPEC (e.g.
# nv:MPL1:48000:2) plays with our nvplay, i.e. carplayd's own audio code.
#
# Asks the RCC audio manager for connection LABEL (org.dsi.ifc.audio
# Constants CL_*) exactly as the HMI's sound code does (requestConnection,
# then volume lock + fadeToConnection once it starts), plays beeps_BEEPS.wav
# on each nvaudio DEVICE, and releases the connection. The listener counts
# the beeps: the count tells which label/device combination is audible.

L=$1; shift
echo "== label $L: request"
./hookctl -w 4 -e "EV AM_START $L" "AM_REQ $L"
./hookctl -w 3 -e "EV AM_FADEDIN $L" "AM_FADE $L"
while [ $# -ge 2 ]; do
    echo "== label $L: $2 beep(s) on $1"
    case $1 in
    nv:*) ./nvplay -o $1 -f audio/beeps_$2.wav 2>&1 ;;
    *) nvaudio_play -d $1 -f audio/beeps_$2.wav 2>&1 | grep -v "^ *[0-9]*$" ;;
    esac
    shift 2
done
echo "== label $L: release"
./hookctl -w 2 "AM_REL $L"
