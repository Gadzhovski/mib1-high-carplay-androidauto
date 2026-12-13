#!/bin/ksh
# test.sh - GEM entry "Hook test": runs plan_hook.txt (needs the hook
# installed and the unit restarted).
export PATH=/proc/boot:/bin:/usr/bin:/sbin:/usr/sbin:/mnt/app/armle/bin:/mnt/app/armle/usr/bin
exec on -f mmx /bin/ksh /net/mmx/fs/sda0/mibcarplay/run_tests.sh plan_hook.txt
