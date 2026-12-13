#!/usr/bin/env python3
"""
make_hook_files.py - make the patched HMI start files for the mibcp hook from
the unit's original ones (S1054 app.img: /eso/hmi/lsd/lsd.sh and
/eso/hmi/lsd/config/target/bundles.properties).

    make_hook_files.py lsd.sh bundles.properties outdir

outdir gets:
  lsd.sh.orig          the original (install.sh only patches a byte-identical file)
  lsd.sh.patched       + mibcp block: for one start after mibcp/armed was set
                       (armed is deleted first), or at every start in ride
                       mode (mibcp/ride; 2 unconfirmed starts -> stock), in run mode normal only, the
                       jar goes on the HMI boot class path and the HMI uses
                       mibcp/bundles.properties; otherwise it starts exactly as
                       before (tools/mib/hook/lsdsh_qnx_test.sh checks this)
  bundles.properties   the original + bundle 97 (mibcp.Activator), late load
                       (runs 6/7 started it before the ASL for the MirrorLink
                       provider; with MirrorLink off it starts after the HMI again)
"""
import os
import sys

BUNDLES_LINE = 'VMOPTIONS="$VMOPTIONS -Dbundles.properties=$BASE_DIR/lsd/config/target/bundles.properties"\n'
BUNDLES_COMMENT = "# HMI: Tell the HMI where the bundles.properties file is located\n"
BCP_PREFIX = "BOOTCLASSPATH=-Xbootclasspath/a:/ifs/lsd.jxe:"
LATELOAD = "Bundle.Startup.Lateload = "
BUNDLES_NEW = 'VMOPTIONS="$VMOPTIONS -Dbundles.properties=$MIBCP_BUNDLES"\n'
BUNDLES_TAIL = ("\n# mibcarplay HMI hook (touch/keys/display/audio for CarPlay, see mibcarplay/java)\n"
                "Bundle.Name.97 = mibcp\nBundle.Activator.97 = mibcp.Activator\n")

BLOCK = """## mibcarplay HMI hook (mibcarplay/hook/install.sh; uninstall.sh restores the
## original lsd.sh). One start only: the hook is used when mibcp/armed exists
## (set by Hook: install / Hook: enable), and armed is deleted here before the
## HMI starts, so the next start (e.g. after a crash) is stock again. Only in
## run mode normal from /eso/hmi (never SWDL); on any error the HMI starts
## exactly as before. The delete runs in the background with a 6 s limit, so
## a hanging mount can never stop the HMI from starting.
MIBCP_DIR=$BASE_DIR/lsd/mibcp
MIBCP_BUNDLES=$BASE_DIR/lsd/config/target/bundles.properties
MIBCP_BCP=
if [ "$RUN_MODE" = normal ] && [ "$BASE_DIR" = /eso/hmi ] && [ -f $MIBCP_DIR/armed ] && [ ! -f $MIBCP_DIR/disabled ] &&
   [ -f $MIBCP_DIR/mibcp.jar ] && [ -f $MIBCP_DIR/bundles.properties ]; then
    rm -f /tmp/mibcp_del
    ( MIBCP_R=fail
      mount -uw /mnt/app && rm -f $MIBCP_DIR/armed && sync && [ ! -f $MIBCP_DIR/armed ] && MIBCP_R=ok
      echo $MIBCP_R > /tmp/mibcp_del
      mount -ur /mnt/app ) &
    MIBCP_N=$SECONDS   # the limit by the clock: a busy start cannot stretch it
    while [ ! -s /tmp/mibcp_del ] && [ $((SECONDS - MIBCP_N)) -lt 6 ]; do sleep 1; done
    MIBCP_R=
    [ -s /tmp/mibcp_del ] && read MIBCP_R < /tmp/mibcp_del
    if [ "$MIBCP_R" = ok ] && [ ! -f $MIBCP_DIR/armed ]; then
        MIBCP_BUNDLES=$MIBCP_DIR/bundles.properties
        MIBCP_BCP=:$MIBCP_DIR/mibcp.jar
        echo "mibcp: hook used for this start" > /tmp/mibcp_boot
    else
        echo "mibcp: hook not used (delete: ${MIBCP_R:-timeout})" > /tmp/mibcp_boot
    fi
## Ride mode (Ride: install): the hook at every start, but each start counts as
## unconfirmed until ride_ok.sh sees the HMI up (/tmp/mibcp_hmi_up from the
## hook) and sets ride_fails back to 0. Two unconfirmed starts in a row: stock
## starts until Ride: install again (ride_ok.sh hold only keeps the dongle
## quiet then: no USB errors). The count is written before the HMI starts (6 s
## limit); if it cannot be written the start is stock.
elif [ "$RUN_MODE" = normal ] && [ "$BASE_DIR" = /eso/hmi ] && [ -f $MIBCP_DIR/ride ] && [ ! -f $MIBCP_DIR/disabled ] &&
     [ -f $MIBCP_DIR/mibcp.jar ] && [ -f $MIBCP_DIR/bundles.properties ] && [ -f $MIBCP_DIR/ride_ok.sh ]; then
    MIBCP_F=0
    [ -s $MIBCP_DIR/ride_fails ] && read MIBCP_F < $MIBCP_DIR/ride_fails
    case "$MIBCP_F" in [0-9]) ;; *) MIBCP_F=9 ;; esac
    if [ $MIBCP_F -ge 2 ]; then
        echo "mibcp: ride mode paused ($MIBCP_F starts without the HMI up) - stock start" > /tmp/mibcp_boot
        ( ksh $MIBCP_DIR/ride_ok.sh hold > /dev/null 2>&1 & )
    else
        rm -f /tmp/mibcp_del
        ( MIBCP_R=fail
          mount -uw /mnt/app && echo $((MIBCP_F + 1)) > $MIBCP_DIR/ride_fails && sync && MIBCP_R=ok
          echo $MIBCP_R > /tmp/mibcp_del
          mount -ur /mnt/app ) &
        MIBCP_N=$SECONDS
        while [ ! -s /tmp/mibcp_del ] && [ $((SECONDS - MIBCP_N)) -lt 6 ]; do sleep 1; done
        MIBCP_R=
        [ -s /tmp/mibcp_del ] && read MIBCP_R < /tmp/mibcp_del
        if [ "$MIBCP_R" = ok ]; then
            MIBCP_BUNDLES=$MIBCP_DIR/bundles.properties
            MIBCP_BCP=:$MIBCP_DIR/mibcp.jar
            echo ride > /tmp/mibcp_ride
            echo "mibcp: ride mode, unconfirmed starts before this one: $MIBCP_F" > /tmp/mibcp_boot
            ( ksh $MIBCP_DIR/ride_ok.sh > /dev/null 2>&1 & )
        else
            echo "mibcp: ride mode not used (count: ${MIBCP_R:-timeout})" > /tmp/mibcp_boot
        fi
    fi
fi

"""


def patch_lsd(text):
    if "MIBCP_DIR" in text:
        raise SystemExit("lsd.sh is already patched")
    for needed in (BUNDLES_COMMENT, BUNDLES_LINE):
        if text.count(needed) != 1:
            raise SystemExit("lsd.sh: expected line not found exactly once: %r" % needed)
    text = text.replace(BUNDLES_COMMENT, BLOCK + BUNDLES_COMMENT)
    text = text.replace(BUNDLES_LINE, BUNDLES_NEW)
    lines = text.split("\n")
    hits = [i for i, l in enumerate(lines) if l.startswith(BCP_PREFIX)]
    if len(hits) != 1:
        raise SystemExit("lsd.sh: BOOTCLASSPATH line not found exactly once")
    lines[hits[0]] += "$MIBCP_BCP"
    return "\n".join(lines)


def patch_bundles(text):
    lines = text.split("\n")
    hits = [i for i, l in enumerate(lines) if l.startswith(LATELOAD)]
    if len(hits) != 1:
        raise SystemExit("bundles.properties: Lateload line not found exactly once")
    if "Bundle.Name.97" in text or "Bundle.Activator.97" in text:
        raise SystemExit("bundles.properties: bundle id 97 already used")
    ids = lines[hits[0]][len(LATELOAD):].strip()
    lines[hits[0]] = LATELOAD + ids + ",97"
    text = "\n".join(lines)
    if not text.endswith("\n"):
        text += "\n"
    return text + BUNDLES_TAIL


def main():
    lsd, bundles, out = sys.argv[1:4]
    os.makedirs(out, exist_ok=True)
    orig = open(lsd, newline="").read()
    open(os.path.join(out, "lsd.sh.orig"), "w", newline="").write(orig)
    open(os.path.join(out, "lsd.sh.patched"), "w", newline="").write(patch_lsd(orig))
    b = open(bundles, newline="").read()
    open(os.path.join(out, "bundles.properties.orig"), "w", newline="").write(b)
    open(os.path.join(out, "bundles.properties"), "w", newline="").write(patch_bundles(b))
    print("hook files written to", out)


if __name__ == "__main__":
    main()
