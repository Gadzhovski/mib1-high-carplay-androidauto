#!/bin/sh
# mibcarplay launcher for M.I.B.'s "Run individual script" GEM entry
# (M.I.B. -> Advanced Settings -> Individual Script -> Run individual script).
# Copy this file to /mod/command.sh on the M.I.B. SD card (slot 1), with the
# mibcarplay folder in the SD card root next to it.
#
# M.I.B.'s installer (apps/launcher -all) *sources* mod/command.sh at the end of
# its SWDL install, so this file must never call exit and must not change the
# caller's environment: everything runs in a subshell, and in SWDL mode it does
# nothing.

MCP_MODE=$(cat /net/mmx/dev/ooc/startup 2>/dev/null || cat /dev/ooc/startup 2>/dev/null)
if [ "$MCP_MODE" = "swdl" ]; then
    echo "mibcarplay: software-update mode - not running tests now."
elif [ ! -f /net/mmx/fs/sda0/mibcarplay/run_tests.sh ]; then
    echo "mibcarplay folder not found on the SD card in slot 1"
else
    (
        export PATH=/proc/boot:/bin:/usr/bin:/sbin:/usr/sbin:/mnt/app/armle/bin:/mnt/app/armle/usr/bin:/mnt/app/armle/sbin:/mnt/app/armle/usr/sbin
        echo "mibcarplay: starting tests on the MMX (10-25 minutes, progress below)."
        echo "The screen switches to colour bars for ~15 s about halfway;"
        echo "if it stays black afterwards, press MENU or RADIO."
        # Run on the MMX whichever unit GEM executes this on.
        on -f mmx /bin/ksh /net/mmx/fs/sda0/mibcarplay/run_tests.sh
        echo "mibcarplay: finished - results are in mibcarplay/results_N on the SD card."
    )
fi
unset MCP_MODE
