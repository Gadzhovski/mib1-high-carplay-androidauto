#!/bin/bash
# release_check.sh ENGINE BUILD - everything before a card goes to the car,
# as fast as it can be done safely (make release-check; FORCE=1 runs all):
#
#  0. build once: the hook (+ its PC tests, script tests, tile check), the
#     QNX programs, the h264wp test, the card folder - each only once
#     (before 2026-11-10 the steps rebuilt each other: carplayd-test ran
#     twice, the QNX compile 3x, the hook 5x - 40 min)
#  1. two lanes at the same time, each on its own files:
#       PC lane:       test ctl-test nv-test carplayd-test replay-real stack-check
#       emulator lane: launcher tests, hook-qnx, hook-j9, pcmfs-qemu,
#                      gem3-check, car-rehearsal (one QEMU at a time)
#  2. a group is skipped only if every file it can read is byte-identical
#     to a run that PASSED (sha1 of the files; the build folders left out).
#     Change anything a test uses and it runs again.
#
# The result (the hash of all inputs) goes to BUILD/release/PASSED; make card
# copies only a card whose inputs are exactly the ones that passed.
set -u
MODE=check; [ "${1:-}" = --hash ] && { MODE=hash; shift; }
E=$(cd "$1" && pwd); B=$2; R=$B/release
L=$(cd "$(dirname "$0")/../.." && pwd)
DOCKER=${DOCKER:-}
FORCE=${FORCE:-0}
M="make --no-print-directory"

# sha1 over the contents of every file under the given paths (build output,
# git data, Python caches left out), and their names
hash_of() {
    for p in "$@"; do [ -e "$p" ] && find "$p" -type f ! -path '*/build/*' ! -path '*/.git/*' \
        ! -path '*/__pycache__/*' ! -name '*.pyc' ! -path '*/.venv/*' ! -path '*/docs/*' ! -name '*.md'; done \
        | LC_ALL=C sort | xargs -d '\n' sha1sum 2>/dev/null | sha1sum | cut -c1-40
}
U=${PRIVATE:-$L/../private}
# the inputs that are never published: a clear list before anything runs
# (not in --hash mode: make card only compares the stamp)
if [ $MODE = check ] && ! miss=$(bash "$L/launcher/tests/private_check.sh" release "$U"); then
    echo "== RELEASE CHECK NOT STARTED: it needs inputs that are never published"
    echo "   (CONTRIBUTING.md, Private inputs; PRIVATE=$U):"
    echo "$miss"
    echo "   make dev-check (or make check) runs every test that does not need them."
    exit 1
fi
# the tools' identity is part of every group's hash: other tools = run again
if [ -n "${QNX_DIRECT:-}" ]; then   # inside Dockerfile.dev: the compiler is here
    TOOLS="dev-container $(qnx arm-unknown-nto-qnx6.5.0eabi-gcc --version | head -1) $(sha1sum /usr/local/bin/qnx | cut -c1-40) $(qemu-system-arm --version | head -1)"
else
    TOOLS="$(sg docker -c 'docker image inspect qnx65-armv7-toolchain:8.5 --format {{.Id}}' 2>/dev/null) $(qemu-system-arm --version | head -1)"
fi
# what each group can read (conservative: whole folders)
H_PC=$( { echo "$TOOLS"; hash_of $E/Makefile $E/src $E/target $E/tests $E/third_party $E/tools/qemu \
          $(ls $E/tools/*.py $E/tools/*.c 2>/dev/null) $U/dongle_tests; } | sha1sum | cut -c1-40)
H_HOOK=$( { echo "$TOOLS"; hash_of $E/Makefile $E/java $E/tools/mib/hook $E/tools/qemu $E/tools/fw $E/target/steprun.c \
          $U/unit_appimg/extract/eso/hmi/lsd $U/unit_appimg/k1540_jre $(ls $U/unit_backup/*/*-lsd.jxe 2>/dev/null); } | sha1sum | cut -c1-40)
H_ALL=$( { echo "$TOOLS"; hash_of $E $U/dongle_tests $U/unit_appimg/extract/eso/hmi/lsd $U/unit_appimg/k1540_jre \
          $(ls $U/unit_backup/*/*-lsd.jxe $U/unit_backup/*/*-GEM.jar 2>/dev/null); } | sha1sum | cut -c1-40)
H_LAUNCHER=$( { echo "$H_ALL"; hash_of $L/launcher $L/Makefile; } | sha1sum | cut -c1-40)
if [ $MODE = hash ]; then echo "$H_LAUNCHER"; exit 0; fi
mkdir -p "$R/pass"
# this run's logs and result only (the folder BUILD/release of this project)
for f in "$R"/engine_*.log "$R"/launcher.log "$R"/lane_*.txt "$R"/PASSED; do [ -f "$f" ] && rm -f -- "$f"; done

T0=$(date +%s)
el() { echo "$(( ($(date +%s) - T0) / 60 )):$(printf %02d $(( ($(date +%s) - T0) % 60 )))"; }
ok=1
run() { # name log command... : one step, its result line
    local n=$1 lg=$2; shift 2
    if "$@" > "$lg" 2>&1; then echo "  ok    $n  ($(el))"; return 0; fi
    echo "  FAIL  $n (see $lg)"; return 1
}
cached() { # group hash: passed before with exactly these inputs?
    [ "$FORCE" != 1 ] && [ -f "$R/pass/$1" ] && [ "$(cat "$R/pass/$1")" = "$2" ]
}
group() { # group hash steps...: runs the steps unless cached; remembers a pass
    local g=$1 h=$2; shift 2
    if cached "$g" "$h"; then echo "  skip  $g: unchanged since it passed ($*)"; return 0; fi
    local gok=0 t
    for t in "$@"; do
        run "engine $t" "$R/engine_$t.log" $M -C "$E" $t DOCKER="$DOCKER" NO_PREREQ=1 || { gok=1; break; }
    done
    [ $gok = 0 ] && echo "$h" > "$R/pass/$g" || rm -f "$R/pass/$g"
    return $gok
}

echo "== 0. build once (QNX programs, hook + its PC tests, card folder)"
# the QNX programs first: the hook's firmware tests compare carplayd with
# each firmware's libraries
run "engine qnx" "$R/engine_qnx.log" $M -C "$E" qnx DOCKER="$DOCKER" || ok=0
run "engine hook" "$R/engine_hook.log" $M -C "$E" hook DOCKER="$DOCKER" || ok=0
run "engine h264wp-test" "$R/engine_h264wp-test.log" $M -C "$E" h264wp-test || ok=0
run "engine sdcard-tools" "$R/engine_sdcard-tools.log" $M -C "$E" sdcard-tools NO_PREREQ=1 || ok=0
if [ $ok = 0 ]; then echo "== RELEASE CHECK FAILED (the build)"; exit 1; fi

echo "== 1. PC lane and emulator lane at the same time"
( group pc "$H_PC" test ctl-test nv-test carplayd-test replay-real stack-check ) > "$R/lane_pc.txt" 2>&1 &
PC=$!
(
  run "launcher tests" "$R/launcher.log" $M -C "$L" test DOCKER="$DOCKER" || exit 1
  group hookqemu "$H_HOOK" hook-qnx hook-j9 || exit 1
  group pcmfs "$H_PC" pcmfs-qemu || exit 1
  run "engine gem3-check" "$R/engine_gem3-check.log" $M -C "$E" gem3-check || exit 1
  group rehearsal "$H_ALL" car-rehearsal || exit 1
) > "$R/lane_emu.txt" 2>&1
EMU=$?
wait $PC; PCR=$?
cat "$R/lane_pc.txt" "$R/lane_emu.txt"
[ $PCR = 0 ] && [ $EMU = 0 ] || ok=0
grep -hE "failure\(s\)|checks, " "$R"/*.log 2>/dev/null | sort | uniq -c
if [ $ok = 1 ]; then
    echo "$H_LAUNCHER" > "$R/PASSED"
    echo "== RELEASE CHECK PASSED in $(el) min"
else
    echo "== RELEASE CHECK FAILED"; exit 1
fi
