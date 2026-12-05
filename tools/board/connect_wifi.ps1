# Connect the board to WiFi over the serial console using connman's agent.
# Sends a base64-encoded shell script to the board and runs it.
# Usage:
#   .\connect_wifi.ps1 -Ssid "MyHotspot"
#   .\connect_wifi.ps1 -Ssid "MyHotspot" -Psk "mypassword"
param(
    [Parameter(Mandatory = $true)][string]$Ssid,
    [string]$Psk = "",
    [string]$SsidMatch = "",
    [string]$Port = "COM5",
    [int]$Baud = 1500000,
    [int]$Timeout = 60000
)

$ErrorActionPreference = "Stop"

if ([string]::IsNullOrEmpty($Psk)) {
    $profile = & "$env:SystemRoot\System32\netsh.exe" wlan show profile name="$Ssid" key=clear | Out-String
    $match = [regex]::Match($profile, "Key Content\s*:\s*(.+)")
    if (-not $match.Success) { throw "Cannot read saved WiFi password, pass -Psk manually" }
    $Psk = $match.Groups[1].Value.Trim()
}

# Pattern used to pick the scanned service line (default: ascii prefix of SSID)
if ([string]::IsNullOrEmpty($SsidMatch)) {
    $SsidMatch = ($Ssid -replace '[^0-9A-Za-z]', '')
    if ($SsidMatch.Length -gt 6) { $SsidMatch = $SsidMatch.Substring(0, 6) }
}

$pskEsc = $Psk -replace "'", "'\''"

$boardScript = @'
set -x
rfkill unblock all
rm -rf /var/lib/connman/pdi_manual
connmanctl enable wifi
sleep 3
connmanctl scan wifi
sleep 6

ID=$(connmanctl services | grep -i '__SSIDMATCH__' | awk '{print $NF}' | head -1)
echo "SELECTED_ID=$ID"
if [ -z "$ID" ]; then
  echo "NO_SERVICE_MATCH"
  connmanctl services
  exit 1
fi

{
  echo "agent on"
  sleep 2
  echo "connect $ID"
  sleep 4
  echo "__PSK__"
  sleep 12
  echo "services"
  sleep 2
  echo "quit"
} | connmanctl

sleep 5
ip -4 addr show wlan0
ip route
ping -c 2 -W 2 223.5.5.5
'@

$boardScript = $boardScript.Replace('__SSIDMATCH__', $SsidMatch).Replace('__PSK__', $pskEsc)
$flatScript = ($boardScript -replace "`r`n", "`n")
$scriptB64 = [System.Convert]::ToBase64String([System.Text.Encoding]::UTF8.GetBytes($flatScript))

$serial = New-Object System.IO.Ports.SerialPort($Port, $Baud, "None", 8, "One")
$serial.ReadTimeout = 500
try {
    $serial.Open()
    Start-Sleep -Milliseconds 300
    $serial.DiscardInBuffer()

    Write-Host "### connecting board to WiFi (ssid match: $SsidMatch)"
    $serial.Write("echo $scriptB64 | base64 -d > /tmp/pdi_conn.sh; sh /tmp/pdi_conn.sh`r")

    $text = ""
    $elapsed = 0
    while ($elapsed -lt $Timeout) {
        $chunk = $serial.ReadExisting()
        if ($chunk) { $text += $chunk }
        Start-Sleep -Milliseconds 200
        $elapsed += 200
    }
    Write-Host $text
}
finally {
    if ($serial.IsOpen) { $serial.Close() }
    $serial.Dispose()
}