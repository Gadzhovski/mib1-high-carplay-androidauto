#!/bin/bash
# private_check.sh WHAT PRIVATE - are the inputs that are never published there?
#
#   hook     your unit's files for the hook tests (make check / dev-check)
#   release  everything the full release check reads (make release-check)
#
# Prints one line per missing input (what, where, how to get it) and exits 1
# if any is missing; prints nothing and exits 0 if all are there. The tests
# themselves stay unchanged: this only turns "fails deep inside a test" into
# a clear list before anything runs.
#
# The hook tests are built on the firmware that has been driven (S1054): they
# compare the patched start file with the one the car runs, byte for byte. A
# unit with another firmware gets "not the tested firmware" here, not a
# confusing test failure (CONTRIBUTING.md: Adding a new firmware).
set -u
WHAT=$1; U=$2
L=$(cd "$(dirname "$0")/../.." && pwd)
KNOWN=$L/engine/tools/mib/hook/known_firmwares.txt
miss=0
need() {  # need TEST-SAYS-WHAT HOW
    echo "  missing: $1"; echo "           $2"; miss=1
}

LSD=$U/unit_appimg/extract/eso/hmi/lsd
GET_APPIMG="your unit's software: launcher -> Phone_Advanced -> Back up unit software, then
           engine/tools/fw/qnx6x.py (CONTRIBUTING.md, Private inputs)"
[ -f "$U/unit_appimg/app.img" ] || need "$U/unit_appimg/app.img" "$GET_APPIMG"
if [ -f "$LSD/lsd.sh" ] && [ -f "$LSD/DSITracer.jar" ]; then
    ref=$(awk '$1 == "lsd.sh" && $2 == "original" && $3 == "S1054" { print $4 }' "$KNOWN")
    have=$(sha1sum < "$LSD/lsd.sh" | cut -c1-40)
    if [ "$have" != "$ref" ]; then
        name=$(awk -v s="$have" '$1 == "lsd.sh" && $4 == s { print $2 " " $3 }' "$KNOWN")
        need "the tested firmware (S1054) in $LSD" \
             "your unit's start file is ${name:-not a known firmware}; the hook tests compare with S1054's (Adding a new firmware)"
    fi
else
    need "$LSD/ (lsd.sh, DSITracer.jar)" "$GET_APPIMG"
fi
ls "$U"/unit_backup/*/*-lsd.jxe > /dev/null 2>&1 \
    || need "$U/unit_backup/<unit>/*-lsd.jxe" "your unit's backup (the same backup as above)"

if [ "$WHAT" = release ]; then
    ls "$U"/unit_backup/*/*-GEM.jar > /dev/null 2>&1 \
        || need "$U/unit_backup/<unit>/*-GEM.jar" "your unit's backup (the green-menu parser test)"
    [ -d "$U/unit_appimg/k1540_jre" ] \
        || need "$U/unit_appimg/k1540_jre/" "the J9 files from a firmware's IFS (engine/tools/fw/ifsx.py; hook-j9)"
    ls "$U"/dongle_tests/*/video.h264 > /dev/null 2>&1 \
        || need "$U/dongle_tests/<capture>/video.h264" "a real iPhone session: engine/build/cpcapture with the dongle on the PC (h264wp-test)"
    if [ -z "${QNX_DIRECT:-}" ]; then   # outside the dev container
        [ -f "${MIB:-$U/M.I.B._More-Incredible-Bash-3.7.1}/esd/Launcher-MHIG-sda0.esd" ] \
            || need "M.I.B. 3.7.1 in $U" "CONTRIBUTING.md, Without the container (or use make dev-release-check)"
        [ -d "${TOOLCHAIN:-$U/qnx65-armv7-toolchain}/tests/qemu" ] \
            || need "the QNX toolchain project in $U" "CONTRIBUTING.md, Without the container (or use make dev-release-check)"
    fi
fi
exit $miss
