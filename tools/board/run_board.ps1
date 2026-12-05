# Push a local shell script to the board over serial and run it.
# The script is base64-encoded so newlines/quotes/Chinese never break.
# Usage:
#   run_board.ps1 -ScriptFile .\board_bringup.sh
param(
    [string]$Port = "COM5",
    [int]$Baud = 1500000,
    [Parameter(Mandatory = $true)][string]$ScriptFile,
    [int]$TimeoutMs = 60000,
    [string]$RemotePath = "/tmp/pdi_task.sh",
    [hashtable]$Env = @{}
)

$ErrorActionPreference = "Stop"

$scriptText = Get-Content -LiteralPath $ScriptFile -Raw -Encoding UTF8
$flat = ($scriptText -replace "`r`n", "`n")

# Prepend exported env vars (kept on separate short lines to survive serial)
$prefix = ""
foreach ($key in $Env.Keys) {
    $value = ([string]$Env[$key]) -replace "'", "'\''"
    $prefix += "export $key='$value'`n"
}
$flat = $prefix + $flat
$payload = [System.Convert]::ToBase64String([System.Text.Encoding]::UTF8.GetBytes($flat))

$serial = New-Object System.IO.Ports.SerialPort($Port, $Baud, "None", 8, "One")
$serial.ReadTimeout = 500
$serial.WriteTimeout = 5000
try {
    $serial.Open()
    Start-Sleep -Milliseconds 300
    $serial.DiscardInBuffer()

    Write-Output "### upload $($flat.Length) chars -> $RemotePath"

    # Serial consoles silently drop bytes on long lines; write in small chunks.
    $serial.Write("rm -f $RemotePath`r")
    Start-Sleep -Milliseconds 400

    $chunkSize = 120
    for ($offset = 0; $offset -lt $payload.Length; $offset += $chunkSize) {
        $len = [Math]::Min($chunkSize, $payload.Length - $offset)
        $piece = $payload.Substring($offset, $len)
        $serial.Write("printf '%s' '$piece' >> $RemotePath`r")
        Start-Sleep -Milliseconds 220
    }

    Write-Output "### decode + run"
    $serial.Write("base64 -d $RemotePath > ${RemotePath}.sh && chmod +x ${RemotePath}.sh`r")
    Start-Sleep -Milliseconds 800
    $serial.Write("sh ${RemotePath}.sh`r")

    $buffer = ""
    $elapsed = 0
    while ($elapsed -lt $TimeoutMs) {
        $chunk = $serial.ReadExisting()
        if ($chunk) { $buffer += $chunk }
        Start-Sleep -Milliseconds 150
        $elapsed += 150
    }
    Write-Output $buffer
}
finally {
    if ($serial.IsOpen) { $serial.Close() }
    $serial.Dispose()
}