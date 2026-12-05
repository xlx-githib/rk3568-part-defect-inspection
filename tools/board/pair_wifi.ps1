# Connect the board to a WiFi network over the serial console (connman).
# Usage:
#   .\pair_wifi.ps1 -Ssid "MyHotspot"
# PSK is read from the local saved WiFi profile unless -Psk is given.
param(
    [Parameter(Mandatory = $true)][string]$Ssid,
    [string]$Psk = "",
    [string]$Port = "COM5",
    [int]$Baud = 1500000,
    [int]$Timeout = 30000
)

$ErrorActionPreference = "Stop"

if ([string]::IsNullOrEmpty($Psk)) {
    $profile = & "$env:SystemRoot\System32\netsh.exe" wlan show profile name="$Ssid" key=clear | Out-String
    $match = [regex]::Match($profile, "Key Content\s*:\s*(.+)")
    if (-not $match.Success) { throw "Cannot read saved WiFi password, pass -Psk manually" }
    $Psk = $match.Groups[1].Value.Trim()
}

$ssidEsc = $Ssid -replace "'", "'\''"
$pskEsc = $Psk -replace "'", "'\''"

$boardScript = @"
set -x
connmanctl disable wifi
sleep 2
connmanctl enable wifi
sleep 3

mkdir -p /var/lib/connman/pdi_manual
printf '[service_pdi_manual]\nType = wifi\nName = %s\nPassphrase = %s\n' '$ssidEsc' '$pskEsc' > /var/lib/connman/pdi_manual/settings
chmod 600 /var/lib/connman/pdi_manual/settings

connmanctl disable wifi
sleep 2
connmanctl enable wifi
sleep 10

connmanctl services
ip -4 addr show wlan0
ip route
"@

$flatScript = ($boardScript -replace "`r`n", "`n")
$scriptBytes = [System.Text.Encoding]::UTF8.GetBytes($flatScript)
$scriptB64 = [System.Convert]::ToBase64String($scriptBytes)

$serial = New-Object System.IO.Ports.SerialPort($Port, $Baud, "None", 8, "One")
$serial.ReadTimeout = 500
try {
    $serial.Open()
    Start-Sleep -Milliseconds 200
    $serial.DiscardInBuffer()

    Write-Host "### pushing wifi config"
    $line = "echo $scriptB64 | base64 -d > /tmp/pdi_wifi.sh; sh /tmp/pdi_wifi.sh"
    $serial.Write("$line`r")

    $text = ""
    $elapsed = 0
    while ($elapsed -lt $Timeout) {
        $chunk = $serial.ReadExisting()
        if ($chunk) { $text += $chunk }
        Start-Sleep -Milliseconds 150
        $elapsed += 150
    }
    Write-Host $text
}
finally {
    if ($serial.IsOpen) { $serial.Close() }
    $serial.Dispose()
}