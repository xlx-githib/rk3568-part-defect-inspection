#!/bin/sh
# Minimal, deterministic bring-up: wpa_supplicant + udhcpc (+ adbd if possible)
# Values are injected by the caller via env vars: SSID, PSK
set -x

SSID="${SSID:-changeme}"
PSK="${PSK:-changeme}"

echo "=== kill connman wifi so it does not fight us ==="
connmanctl disable wifi 2>/dev/null
killall connman 2>/dev/null
sleep 2

echo "=== rfkill ==="
rfkill unblock all 2>/dev/null

echo "=== write wpa config ==="
mkdir -p /etc/wpa_supplicant
cat > /etc/wpa_supplicant/pdi.conf <<EOF
ctrl_interface=/var/run/wpa_supplicant
update_config=1
country=CN
network={
    ssid="$SSID"
    psk="$PSK"
    key_mgmt=WPA-PSK
}
EOF
chmod 600 /etc/wpa_supplicant/pdi.conf

echo "=== start wpa_supplicant ==="
killall wpa_supplicant 2>/dev/null
sleep 1
ip link set wlan0 up
wpa_supplicant -B -i wlan0 -c /etc/wpa_supplicant/pdi.conf -D nl80211 2>&1
sleep 8

echo "=== status ==="
wpa_cli -i wlan0 status 2>&1

echo "=== dhcp ==="
udhcpc -i wlan0 -n -q -t 5 -T 3 2>&1
sleep 2
ip -4 addr show wlan0
ip route

echo "=== connectivity test ==="
ping -c 2 -W 2 223.5.5.5 2>&1

echo "=== try adbd ==="
ps | grep -i adbd | grep -v grep || /usr/bin/adbd &
sleep 2
ps | grep -i adbd | grep -v grep

echo "=== DONE ==="