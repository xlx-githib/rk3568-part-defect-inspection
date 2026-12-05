# Run board-side commands over the serial console (Windows PowerShell).
# Usage (separate multiple commands with ;; ):
#   ser.cmd "hostname;;ip -4 addr show"
#   ser.cmd -File board_cmds.txt
param(
    [string]$Port = "COM5",
    [int]$Baud = 1500000,
    [string]$Commands = "",
    [string]$FromFile = "",
    [int]$Timeout = 4000,
    [int]$SettleMs = 400,
    [switch]$Raw
)

$ErrorActionPreference = "Stop"

if (-not [string]::IsNullOrEmpty($FromFile)) {
    $text = Get-Content -LiteralPath $FromFile -Raw -Encoding UTF8
    $commandList = @($text -split "`r?`n" | ForEach-Object { $_.Trim() } | Where-Object { $_ -ne "" })
}
else {
    $commandList = @($Commands -split ';;' | ForEach-Object { $_.Trim() } | Where-Object { $_ -ne "" })
}

$serial = New-Object System.IO.Ports.SerialPort($Port, $Baud, "None", 8, "One")
$serial.ReadTimeout = 500
$serial.NewLine = "`r"

try {
    $serial.Open()
    Start-Sleep -Milliseconds 200
    $serial.DiscardInBuffer()

    foreach ($command in $commandList) {
        Write-Output "`n### $command"
        $serial.Write("$command`r")

        Start-Sleep -Milliseconds $SettleMs
        $text = ""
        $elapsed = 0
        while ($elapsed -lt $Timeout) {
            $chunk = $serial.ReadExisting()
            if ($chunk) { $text += $chunk }
            Start-Sleep -Milliseconds 100
            $elapsed += 100
        }
        Write-Output $text
    }
}
finally {
    if ($serial.IsOpen) { $serial.Close() }
    $serial.Dispose()
}