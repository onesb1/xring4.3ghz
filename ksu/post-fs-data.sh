#!/system/bin/sh
# CPU 频率解锁 v15 —— 开机自动加载
MODDIR=${0%/*}
KO="$MODDIR/freq_unlock.ko"
[ -f "$KO" ] || exit 0
lsmod | grep -q "^freq_unlock" && exit 0
insmod "$KO" 2>/dev/null && exit 0
[ -x /data/adb/ksu/bin/ksud ] && /data/adb/ksu/bin/ksud insmod "$KO" 2>/dev/null && exit 0
[ -x /data/adb/ksud/bin/ksud ] && /data/adb/ksud/bin/ksud insmod "$KO" 2>/dev/null && exit 0
exit 0
