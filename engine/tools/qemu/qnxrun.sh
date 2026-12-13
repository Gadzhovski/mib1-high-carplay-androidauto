#!/bin/sh
# Run QNX 6.5 armle-v7 programs on real QNX under QEMU (cortex-a15 virt board),
# with arguments and data files. Based on qnx65-armv7-toolchain/tests/qemu-run.sh.
#
#   tools/qemu/qnxrun.sh [-s secs] [-l lib.so.N] [-b sdkprog] [-P plan.txt] [-c "cmd args"]... file...
# -b adds a program or library of the QNX SDK by name (ls, pidin, slogger, ...).
# -m /abs/path/in/image=hostfile places a file at that exact path.
#
# Every file is placed in /proc/boot (on PATH, cwd-independent: use plain names).
# Prints the programs' console output; exits non-zero if the script did not
# reach its end or a process died on a signal.
#
# Env: TOOLCHAIN (repo path), QNX_IMG (docker image), DOCKER ("sg docker -c" if needed),
#      QEMU_SMP (CPU cores, default 2 like the MIB's Tegra 2 - races show up),
#      QEMU_CNTFRQ (generic timer Hz, default 12000000: the BSP's startup-virt
#      programs the tick for a 12 MHz counter (qtime rate 83333333e-15 s);
#      QEMU's own 62.5 MHz made QNX time run ~5x fast and the timer interrupts
#      swamp the guest - 2026-11-10 every rehearsal step timed out, a 20 s
#      sleep took 4 s, a shell loop 10x slower. 12 MHz: QNX seconds = real)
set -eu

HERE=$(cd "$(dirname "$0")/../.." && pwd)
TC=${TOOLCHAIN:-$HERE/../../private/qnx65-armv7-toolchain}
Q=$TC/tests/qemu
IMG=${QNX_IMG:-qnx65-armv7-toolchain:8.5}
STEPRUN=${STEPRUN:-$HERE/build/qnx/steprun}
SECS=20
CMDS=""

LIBS=""
PLAN=""
MAPS=""
while getopts "s:c:l:P:b:m:" o; do
    case $o in
    s) SECS=$OPTARG ;;
    c) CMDS="$CMDS$OPTARG
" ;;
    l) LIBS="$LIBS$OPTARG
" ;;
    b) LIBS="$LIBS$OPTARG
" ;;
    m) MAPS="$MAPS$OPTARG
" ;;
    P) PLAN=$OPTARG ;;
    *) echo "usage: qnxrun.sh [-s secs] -c cmd ... file..." >&2; exit 2 ;;
    esac
done
shift $((OPTIND - 1))
[ -n "$CMDS$PLAN" ] || { echo "no -c command or -P plan" >&2; exit 2; }

WORK=$(mktemp -d); trap 'rm -rf "$WORK"' EXIT
# where the QNX tools see WORK: /w in the toolchain container, or WORK itself
# when they are here already (QNX_DIRECT=1, inside Dockerfile.dev)
if [ -n "${QNX_DIRECT:-}" ]; then
    IN=$WORK; QSH="sh -c"; QPRE="cd $WORK && qnx"
else
    IN=/w; QSH=${DOCKER:-sh -c}; QPRE="docker run --rm --platform=linux/amd64 -v $WORK:/w -w /w $IMG"
fi
cp "$Q/startup-virt" "$Q/libstartup.a" "$Q/devc-serdebug" "$WORK/"
FILES=""
for f in "$@"; do
    cp "$f" "$WORK/"
    FILES="$FILES$(basename "$f")
"
done
i=0
MAPLINES=""
while IFS= read -r m; do
    [ -n "$m" ] || continue
    i=$((i + 1))
    cp "${m#*=}" "$WORK/map$i"
    MAPLINES="$MAPLINES${m%%=*}=map$i
"
done <<EOM
$MAPS
EOM

{
echo '[linker="(40;1;)qcc -bootstrap -nostdlib -Wl,--no-keep-memory -Vgcc_ntoarmv7%(m!=3,%(m!=6,%(e==0, -EL%)%(e==1, -EB%)%)%)%(h!=0, -Wl,-Ttext -Wl,0x%t%)%(d!=0, -Wl,-Tdata -Wl,0x%d%) -o%o %i %[M -L%^i -Wl,-uinit_%n -lmod_%n%] '"$IN"'/libstartup.a -L/opt/qnx650/target/qnx6/armle-v7/lib -L/opt/qnx650/target/qnx6/armle-v7/usr/lib -llzo -lucl -ldrvr"]'
cat <<'EOF'
[linker="(40;2;)cp %i %o"]
[image=0x40200000]
[virtual=armle-v7,raw] .bootstrap = {
    startup-virt -v -S
    PATH=:/proc/boot LD_LIBRARY_PATH=:/proc/boot procnto-smp -vvv
}
[+script] .script = {
    procmgr_symlink ../../proc/boot/libc.so.3 /usr/lib/ldqnx.so.2
    devc-serdebug -e -F -S
    waitfor /dev/ser1 4
    reopen /dev/ser1
    pipe &
    waitfor /dev/pipe 4
    display_msg "@@QNXRUN-START@@"
EOF
printf '    steprun -v -o /dev/shmem /proc/boot/plan.txt\n'
cat <<'EOF'
    display_msg "@@QNXRUN-END@@"
}
[type=link] /usr/lib/ldqnx.so.2=/proc/boot/libc.so.3
[type=link] /tmp=/dev/shmem
[type=link] /bin/sh=/proc/boot/ksh
[data=copy perms=+r,+x]
libc.so.3
libm.so.2
libsocket.so.3
procnto-smp
devc-serdebug
EOF
printf 'steprun\nplan.txt\nksh\npipe\n'
printf '%s' "$LIBS"
printf '%s' "$FILES"
printf '%s' "$MAPLINES"
} > "$WORK/test.build"

# The test plan for steprun: default 120 s timeout per step.
{
    echo '@cd /proc/boot'
    echo '@env LD_LIBRARY_PATH=/proc/boot'
    echo '@env PATH=/proc/boot'
    i=0
    printf '%s' "$CMDS" | while IFS= read -r line; do
        [ -n "$line" ] || continue
        i=$((i + 1))
        printf 'step%02d %s %s\n' "$i" "${STEP_TIMEOUT:-120}" "$line"
    done
    echo '@env MCP_LOG=/dev/shmem'
    [ -n "$PLAN" ] && cat "$PLAN"
} > "$WORK/plan.txt"
cp "$STEPRUN" "$WORK/steprun"

$QSH "$QPRE sh -c '
T=/opt/qnx650/target/qnx6/armle-v7
cp \$T/lib/libc.so.3 \$T/lib/libm.so.2 \$T/boot/sys/procnto-smp $IN/
cp \$T/lib/libsocket.so.3 $IN/ 2>/dev/null || cp \$T/usr/lib/libsocket.so.3 $IN/
export MKIFS_PATH=$IN:\$T/boot/sys:\$T/bin:\$T/sbin:\$T/lib:\$T/usr/lib:\$T/usr/bin:\$T/usr/sbin
mkifs test.build ifs.bin'" > "$WORK/mkifs.log" 2>&1 || {
    echo "mkifs failed:" >&2; tail -8 "$WORK/mkifs.log" >&2; exit 1; }

mkdir -p "$WORK/fat"; mv "$WORK/ifs.bin" "$WORK/fat/"
LOG=$WORK/qemu.log
( printf '\n'; sleep 4
  printf 'virtio scan\n'; sleep 2
  printf 'fatload virtio 0:1 0x40200000 ifs.bin\n'; sleep 3
  printf 'go 0x40200000\n'
  # wait for the programs' end marker, not the whole -s time: QEMU is stopped
  # as soon as the image has printed @@QNXRUN-END@@ (2026-11-04: rehearsals
  # ran the full 27 min while the plan took 10); -s stays the upper limit
  i=0
  while [ $i -lt "$SECS" ] && ! grep -q '@@QNXRUN-END@@' "$LOG" 2>/dev/null; do sleep 2; i=$((i + 2)); done
  sleep 2
  pkill -f "fat:rw:$WORK/fat" 2>/dev/null ) | \
  timeout $((SECS + 60)) qemu-system-arm -M virt -m 512 -cpu "cortex-a15,cntfrq=${QEMU_CNTFRQ:-12000000}" -smp "${QEMU_SMP:-2}" \
    -bios "$Q/u-boot.bin" -drive file=fat:rw:"$WORK/fat",format=raw,media=disk \
    -display none -serial stdio > "$LOG" 2>&1 || true

[ -n "${QEMU_KEEP_LOG:-}" ] && cp "$LOG" "$QEMU_KEEP_LOG"
grep -q '@@QNXRUN-START@@' "$LOG" || { echo "boot did not reach the programs:" >&2; tail -15 "$LOG" >&2; exit 1; }
awk '
  /@@QNXRUN-START@@/ { sub(/.*@@QNXRUN-START@@/, ""); inside = 1 }
  /@@QNXRUN-END@@/   { sub(/@@QNXRUN-END@@.*/, ""); if (length($0)) print; exit }
  /@@STEP /          { sub(/.*@@STEP /, "$ "); print; next }
  /@@DONE /          { sub(/.*@@DONE /, "  => "); print; next }
  inside && length($0) { print }
' "$LOG"
grep -q '@@PLAN-END' "$LOG" || { echo "warning: did not reach the end (hang/crash or -s too short)" >&2; exit 1; }
if grep -qE 'terminated SIG' "$LOG"; then
    grep -oE 'Process [0-9]+ \([^)]*\) terminated SIG[A-Z]+' "$LOG" >&2
    exit 1
fi
grep -oE 'Process [0-9]+ \([^)]*\) exited status=[0-9]+' "$LOG" >&2 || true
