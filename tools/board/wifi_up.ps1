# Bring the board online over WiFi so that plain `ssh root@<board-ip>` works.
#
# Why this script exists:
#   * pair_wifi.ps1 goes through connman and passes the SSID as a normal string.
#     Chinese SSIDs get mangled ("??") on the way through the console codepage,
#     so connman never matches the AP.
#   * Here the SSID is sent as a UTF-8 hex string (`ssid=3138...`), which
#     wpa_supplicant understands and which survives any encoding hop.
#
# Usage:
#   .\wifi_up.ps1
#   .\wifi_up.ps1 -Ssid "MyHotspot"
#   .\wifi_up.ps1 -Ssid "MyHotspot" -Psk "secret"      # skip netsh lookup
#
# Output: the last lines contain the board IPv4 + a ready-to-use ssh command.
param(
    [string]$Ssid = "",
    [string]$Psk = "",
    [string]$Port = "COM5",
    [int]$Baud = 1500000,
    [int]$TimeoutMs = 90000,
    [string]$IpFile = ""
)

$ErrorActionPreference = "Stop"

# netsh reports non-ASCII SSIDs in the console code page; force UTF-8 first.
$prevEnc = [Console]::OutputEncoding
[Console]::OutputEncoding = [System.Text.Encoding]::UTF8
try {
    if ([string]::IsNullOrEmpty($Ssid)) {
        $wlan = & "$env:SystemRoot\System32\netsh.exe" wlan show interfaces
        $m = [regex]::Match(($wlan -join "`n"), "(?m)^\s*SSID\s*:\s*(.+?)\s*$")
        if (-not $m.Success) { throw "PC is not connected to any WiFi; pass -Ssid manually" }
        $Ssid = $m.Groups[1].Value
    }
    if ([string]::IsNullOrEmpty($Psk)) {
        $profile = & "$env:SystemRoot\System32\netsh.exe" wlan show profile name="$Ssid" key=clear
        $m = [regex]::Match(($profile -join "`n"), "(?m)Key Content\s*:\s*(.+?)\s*$")
        if (-not $m.Success) { throw "Cannot read saved password for '$Ssid'; pass -Psk manually" }
        $Psk = $m.Groups[1].Value
    }
}
finally {
    [Console]::OutputEncoding = $prevEnc
}

$ssidHex = ([System.Text.Encoding]::UTF8.GetBytes($Ssid) | ForEach-Object { $_.ToString("x2") }) -join ""
$pskEsc = $Psk -replace "'", "'\''"
$nameEsc = $Ssid -replace "'", "'\''"
$hostName = "ATK-DLRK3568"

Write-Host "SSID       : $Ssid"
Write-Host "SSID (hex) : $ssidHex"
Write-Host "PSK length : $($Psk.Length)"

# Only ASCII below, so no encoding can break it on the way down the wire.
$boardScript = @"
set -x
SSID_HEX=$ssidHex
SSID_NAME='$nameEsc'
PSK='$pskEsc'

# connman must let go of wlan0, otherwise it re-configures the interface.
connmanctl disable wifi 2>/dev/null
killall connman 2>/dev/null
sleep 2
rfkill unblock all 2>/dev/null

mkdir -p /etc/wpa_supplicant
cat > /etc/wpa_supplicant/pdi.conf <<EOF
ctrl_interface=/var/run/wpa_supplicant
update_config=1
country=CN
network={
    ssid=`$SSID_HEX
    psk="`$PSK"
    key_mgmt=WPA-PSK
}
EOF
chmod 600 /etc/wpa_supplicant/pdi.conf

killall wpa_supplicant 2>/dev/null
sleep 1
ip link set wlan0 up
wpa_supplicant -B -i wlan0 -c /etc/wpa_supplicant/pdi.conf -D nl80211
sleep 10

echo ===WPA===
wpa_cli -i wlan0 status 2>/dev/null
echo ===DHCP===
udhcpc -i wlan0 -n -q -t 8 -T 3 2>/dev/null
sleep 2
echo ===IP===
ip -4 addr show wlan0
ip route
echo ===PING===
ping -c 2 -W 2 223.5.5.5 2>&1 | tail -3
echo ===SSHD===
netstat -lnt 2>/dev/null | grep ':22 '
echo ===DONE===
"@

$flat = ($boardScript -replace "`r`n", "`n")
$payload = [System.Convert]::ToBase64String([System.Text.Encoding]::UTF8.GetBytes($flat))
$remote = "/tmp/pdi_wifi_up.sh"

$serial = New-Object System.IO.Ports.SerialPort($Port, $Baud, "None", 8, "One")
$serial.ReadTimeout = 500
$serial.WriteTimeout = 5000
try {
    $serial.Open()
    Start-Sleep -Milliseconds 300
    $serial.DiscardInBuffer()

    $serial.Write("rm -f $remote`r")
    Start-Sleep -Milliseconds 400

    # Long single lines get dropped by the console, so feed it in chunks.
    $chunkSize = 120
    for ($offset = 0; $offset -lt $payload.Length; $offset += $chunkSize) {
        $len = [Math]::Min($chunkSize, $payload.Length - $offset)
        $piece = $payload.Substring($offset, $len)
        $serial.Write("printf '%s' '$piece' >> $remote`r")
        Start-Sleep -Milliseconds 220
    }

    $serial.Write("base64 -d $remote > $remote.sh && sh $remote.sh`r")

    $buffer = ""
    $elapsed = 0
    while ($elapsed -lt $TimeoutMs) {
        $chunk = $serial.ReadExisting()
        if ($chunk) { $buffer += $chunk }
        Start-Sleep -Milliseconds 150
        $elapsed += 150
    }
}
finally {
    if ($serial.IsOpen) { $serial.Close() }
    $serial.Dispose()
}

# Show everything except the credentials.
$buffer -split "`n" | Where-Object { $_ -notmatch "psk=|PSK=" } | ForEach-Object { Write-Host $_ }

$ipMatch = [regex]::Match($buffer, "inet\s+(\d+\.\d+\.\d+\.\d+)/\d+\s+.*?wlan0")
if (-not $ipMatch.Success) {
    $ipMatch = [regex]::Match($buffer, "inet\s+(\d+\.\d+\.\d+\.\d+)")
}
if ($ipMatch.Success) {
    $ip = $ipMatch.Groups[1].Value
    Write-Host ""
    Write-Host "BOARD_IP=$ip"
    Write-Host "ssh root@$ip"
    if (-not [string]::IsNullOrEmpty($IpFile)) {
        Set-Content -LiteralPath $IpFile -Value $ip -Encoding ASCII
    }
}
else {
    Write-Warning "Could not detect a board IP; check the ===WPA=== block above."
}