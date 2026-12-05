# Download the VS Code Server bundle that matches this VS Code build.
# The board itself cannot reach HTTPS (BusyBox wget only speaks HTTP),
# so we fetch it here and push it over SSH afterwards.
$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'

$commit  = 'fcf604774b9f2674b473065736ee75077e256353'
$url     = "https://update.code.visualstudio.com/commit:$commit/server-linux-arm64/stable"
$dst     = Join-Path $PSScriptRoot 'vscode-server-arm64.tar.gz'
$logFile = Join-Path $PSScriptRoot 'dl.txt'

try {
    Write-Host "Downloading $url"
    Invoke-WebRequest -Uri $url -OutFile $dst -TimeoutSec 600 -MaximumRedirection 10
    $size = (Get-Item $dst).Length
    "OK SIZE=$size PATH=$dst" | Out-File $logFile -Encoding ascii
    Write-Host "OK SIZE=$size"
}
catch {
    "FAIL: $($_.Exception.Message)" | Out-File $logFile -Encoding ascii
    Write-Host "FAIL: $($_.Exception.Message)"
}