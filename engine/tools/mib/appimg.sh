#!/bin/ksh
# appimg.sh - dump the MMX app partition (/mnt/app, ~715 MB) to the SD card as
# mibcarplay/appimg/app.img, with progress, flush and read-back verification.
# Started from GEM: =>m.i.b.<= -> mibcarplay -> "Backup app.img".
# Reads the partition only; nothing on the unit is changed.

export PATH=/proc/boot:/bin:/usr/bin:/sbin:/usr/sbin:/mnt/app/armle/bin:/mnt/app/armle/usr/bin:/mnt/app/armle/sbin:/mnt/app/armle/usr/sbin

# The partition and the SD card are local to the MMX: re-run there if needed.
if [ ! -d /fs/sda0/mibcarplay ]; then
    exec on -f mmx /bin/ksh /net/mmx/fs/sda0/mibcarplay/appimg.sh
fi

D=/fs/sda0/mibcarplay
mount -uw /fs/sda0 2>/dev/null   # SD cards are mounted read-only by default
mkdir -p $D/appimg
chmod +x $D/imgdump 2>/dev/null

echo "app.img backup: about 5-10 minutes. Progress every 5 s."
echo "Do not press Back, remove the SD card or switch off until it says DONE."
# -s: partition size from the unit's M.I.B. backup (1466304 sectors), only
# used if the device does not report its size itself
if $D/imgdump -s 750747648 /dev/mnand0t177 $D/appimg/app.img; then
    echo "=== DONE: app.img backup OK - it is now safe to take the SD card out ==="
else
    echo "=== app.img backup FAILED - see the lines above; the SD card can be taken out ==="
fi
