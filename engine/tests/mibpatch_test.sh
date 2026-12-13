#!/bin/sh
# mibpatch_test.sh MIBPATCH - the start-file helper on the real firmware files
# (build/fwcheck/<firmware>/app: extracted locally by tools/fw/fwcheck.py from
# the firmware; never published). Per known firmware: its original is
# recognised; "make" gives exactly what make_hook_files.py gives (for S1054:
# the patched file the car runs today); "unmake" gives the original back; our
# earlier versions are recognised and undone; anything else is refused and
# nothing is written.
M=$1
F=${FW:-build/fwcheck}
T=$(mktemp -d)
trap 'rm -rf "$T"' EXIT
fails=0
check() { if eval "$2"; then echo "PASS $1"; else echo "FAIL $1"; fails=$((fails + 1)); fi; }

n=0
for d in "$F"/*/; do
    name=$(basename "$d")
    A=$d/app/eso/hmi/lsd
    [ -f "$A/lsd.sh" ] || continue
    $M firmware "$name" > /dev/null || continue   # only firmwares in known_firmwares.txt
    n=$((n + 1))
    python3 tools/mib/hook/make_hook_files.py "$A/lsd.sh" "$A/config/target/bundles.properties" "$T/py_$name" > /dev/null
    check "$name: its start file is recognised as the original" '[ "$($M id $A/lsd.sh lsd.sh)" = "original $name" ]'
    check "$name: make = make_hook_files.py, byte for byte" \
        '$M make lsd.sh $A/lsd.sh $T/$name.lsd > /dev/null && cmp -s $T/$name.lsd $T/py_$name/lsd.sh.patched'
    check "$name: the result is recognised as ours" '[ "$($M id $T/$name.lsd lsd.sh)" = "patched $name" ]'
    check "$name: unmake gives the original back" '$M unmake $T/$name.lsd $T/$name.orig > /dev/null && cmp -s $T/$name.orig $A/lsd.sh'
    check "$name: bundles.properties made = make_hook_files.py" \
        '$M make bundles.properties $A/config/target/bundles.properties $T/$name.bun > /dev/null && cmp -s $T/$name.bun $T/py_$name/bundles.properties'
    check "$name: make refuses our own (already patched) file, writes nothing" \
        '! $M make lsd.sh $T/$name.lsd $T/no 2> /dev/null && [ ! -e $T/no ]'
    cp "$A/lsd.sh" "$T/changed"; echo "# one more line" >> "$T/changed"
    check "$name: a changed start file is unknown: refused, nothing written" \
        '[ "$($M id $T/changed lsd.sh)" = unknown ] && ! $M make lsd.sh $T/changed $T/no 2> /dev/null && [ ! -e $T/no ]'
    check "$name: unmake refuses an original" '! $M unmake $A/lsd.sh $T/no 2> /dev/null && [ ! -e $T/no ]'
    if [ "$name" = S1054 ]; then
        # the patched start file the owner's car runs since 2026-11 (built from the
        # shipped lsd.sh.patched until 2026-12-09): must not change by a byte
        check "S1054: the same patched file as the car runs today" '[ "$(sha1sum < $T/S1054.lsd | cut -c1-40)" = 432ae8769742daf9041a48195aa2f88f08cfee20 ]'
        for p in tools/mib/hook/known/lsd.sh.patched.prev-*; do [ -f "$p" ] || continue   # (local only)
            check "S1054: our earlier $(basename $p) recognised and undone to the original" \
                '[ "$($M id $p lsd.sh)" = "older S1054" ] && $M unmake $p $T/o > /dev/null && cmp -s $T/o $A/lsd.sh'
        done
    fi
done
check "at least one firmware tested (found $n in $F)" '[ $n -ge 1 ]'
check "list: every known firmware" '[ $($M list | wc -l) -ge 1 ]'
check "sha1 = sha1sum" '[ "$($M sha1 tools/mib/hook/known_firmwares.txt)" = "$(sha1sum tools/mib/hook/known_firmwares.txt | cut -c1-40)" ]'
echo "mibpatch tests: $fails failure(s)"
[ $fails = 0 ]
