# One-shot: connect the board to the PC's current WiFi over serial,
# then report the board IP.
param(
    [string]$Ssid = "",
    [string]$Psk = "",
    [string]$Port = "COM5",
    [int]$TimeoutMs = 90000
)

$ErrorActionPreference = "Stop"
$repo = Split-Path -Parent $MyInvocation.MyCommand.Path

if ([string]::IsNullOrEmpty($Ssid)) {
    $wlan = & "$env:SystemRoot\System32\netsh.exe" wlan show interfaces | Out-String
    $m = [regex]::Match($wlan, "SSID\s*:\s*(.+)")
    if (-not $m.Success) { throw "Not connected to any WiFi on this PC" }
    $Ssid = $m.Groups[1].Value.Trim()
}

if ([string]::IsNullOrEmpty($Psk)) {
    $profile = & "$env:SystemRoot\System32\netsh.exe" wlan show profile name="$Ssid" key=clear | Out-String
    $m = [regex]::Match($profile, "Key Content\s*:\s*(.+)")
    if (-not $m.Success) { throw "Cannot read saved password for $Ssid" }
    $Psk = $m.Groups[1].Value.Trim()
}

Write-Output "SSID = $Ssid"
Write-Output "PSK length = $($Psk.Length)"

$envMap = @{ SSID = $Ssid; PSK = $Psk }

& "$repo\run_board.ps1" -Port $Port -ScriptFile "$repo\board_net.sh" -TimeoutMs $TimeoutMs -Env $envMap