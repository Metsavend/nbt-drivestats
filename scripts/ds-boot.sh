#!/bin/sh
# Start NBT-DriveStats background service from the active slot.
export PATH=/bin:/usr/bin:/sbin:/usr/sbin:/opt/sys/bin:$PATH
export LD_LIBRARY_PATH=/lib:/usr/lib:/lib/dll:/opt/sys/lib:/opt/hmi/lib:/opt/conn/lib:$LD_LIBRARY_PATH
P=/var/opt/hmi/data/rw/NbtDriveStatsRT
case $0 in */*) S=${0%/*} ;; *) S=. ;; esac
R=/fs/ram3/nbt-ds-svc
LOG=/fs/ram3/nbt-ds-boot.log
exec >> $LOG 2>&1
echo "=== ds-boot.sh `date` (from $S)"
if test -e $P/disabled; then echo "disabled"; exit 0; fi
if pidin -p nbt_drivestats_svc 2>/dev/null | grep -q nbt_drivestats_svc; then
  echo "nbt_drivestats_svc already running"
  exit 0
fi
mkdir -p $R
cp $S/nbt_drivestats_svc $R/nbt_drivestats_svc && chmod 755 $R/nbt_drivestats_svc
LD_LIBRARY_PATH=/lib:/usr/lib:/lib/dll:/opt/sys/lib:/opt/hmi/lib:/opt/conn/lib $R/nbt_drivestats_svc >/fs/ram3/nbt-ds-svc.log 2>&1 &
echo "started nbt_drivestats_svc"
