#!/bin/sh
# Bring up USB adb gadget endpoint so that `adb shell` works from the PC.
set -x

echo "=== current state ==="
ps | grep -i adbd | grep -v grep
cat /sys/class/udc/*/state 2>/dev/null
ls -l /dev/usb-ffs/adb/

echo "=== try adbd directly ==="
/usr/bin/adbd &
sleep 2
ps | grep -i adbd | grep -v grep

echo "=== usb gadget function list ==="
ls /sys/kernel/config/usb_gadget/rockchip/functions/ 2>/dev/null
readlink /sys/kernel/config/usb_gadget/rockchip/configs/c.1/ 2>/dev/null
ls /sys/kernel/config/usb_gadget/rockchip/configs/c.1/ 2>/dev/null