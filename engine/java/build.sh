#!/bin/sh
# Build mibcp.jar (the HMI hook) for the unit's J9 and test it on the PC.
#
#   java/build.sh [tracer_jar] [api_file]
#
# 1. javac (JDK 17+) against compile-only stubs of the HMI's org.osgi/org.dsi
#    classes and the unit's DSITracer.jar (none of them go into the jar),
# 2. j14check.py: no Java 5+ library/bytecode use, class version -> 46,
# 3. j9api.py: every java/org.osgi/org.dsi member used exists in the unit's
#    own lsd.jxe (api file made by "j9api.py dump"),
# 4. jar, then the PC test (HookTest) on the normal JDK.
set -eu
abs() { (cd "$(dirname "$1")" && echo "$(pwd)/$(basename "$1")"); }
HERE=$(cd "$(dirname "$0")" && pwd)
TRACER=$(abs "${1:-$HERE/../../../private/unit_appimg/extract/eso/hmi/lsd/DSITracer.jar}")
API=$(abs "${2:-$HERE/j9api_s1054.txt}")
cd "$HERE"
B=build
rm -rf $B && mkdir -p $B/stubs $B/classes $B/smoke $B/test
JC="javac -nowarn -source 8 -target 8 -encoding UTF-8"
$JC -d $B/stubs $(find stubs -name '*.java') 2>&1 | grep -v "_JAVA_OPTIONS\|^warning\|^Note\|^1 warning" || true
$JC -cp $B/stubs:$TRACER -d $B/classes $(find src -name '*.java') 2>&1 | grep -v "_JAVA_OPTIONS\|^warning\|^Note\|^1 warning" || true
$JC -cp $B/stubs:$B/classes:$TRACER -d $B/smoke test/mibcp/J9Smoke.java 2>&1 | grep -v "_JAVA_OPTIONS\|^warning\|^Note\|^1 warning" || true
if grep -n '\.class\b' src/mibcp/*.java test/mibcp/J9Smoke.java; then
    echo "class literals need class version 49: use Class.forName" >&2; exit 1
fi
python3 j14check.py $B/classes
python3 j14check.py $B/smoke
python3 j9api.py check $API $B/classes
python3 j9api.py check $API $B/smoke
(cd $B/classes && jar cf ../mibcp.jar mibcp) 2>&1 | grep -v _JAVA_OPTIONS || true
(cd $B/smoke && jar cf ../j9smoke.jar mibcp) 2>&1 | grep -v _JAVA_OPTIONS || true
$JC -cp $B/stubs:$B/classes:$TRACER -d $B/test test/mibcp/HookTest.java 2>&1 | grep -v "_JAVA_OPTIONS\|^warning\|^Note\|^1 warning" || true
java -cp $B/stubs:$B/classes:$B/test:$TRACER mibcp.HookTest 2>&1 | grep -E "^(PASS|FAIL|ALL|[0-9]+ FAIL)" | tee $B/hooktest.txt
grep -q "ALL TESTS PASSED" $B/hooktest.txt
ls -la $B/mibcp.jar $B/j9smoke.jar
