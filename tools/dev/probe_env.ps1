# 一次性信息采集：判断哪种"编译+部署"路线最合适
# 结果写入 probe_env_result.txt，避免终端输出丢失影响判断
$ErrorActionPreference = 'Continue'
$out = Join-Path $PSScriptRoot 'probe_env_result.txt'
$L = New-Object System.Collections.Generic.List[string]

function Add-Line([string]$s) { $L.Add($s) }

Add-Line "================ 采集时间 $(Get-Date -Format 'yyyy-MM-dd HH:mm:ss') ================"

# ---------- VM (Ubuntu) ----------
$vm = (Test-NetConnection 192.168.198.131 -Port 22 -WarningAction SilentlyContinue).TcpTestSucceeded
Add-Line ""
Add-Line "################ VM 192.168.198.131 (Ubuntu) ################"
Add-Line "SSH_REACHABLE=$vm"

if ($vm) {
    $vmCmd = @'
echo "--- os ---"; . /etc/os-release 2>/dev/null; echo "$PRETTY_NAME"
echo "--- arch ---"; uname -m; nproc
echo "--- host tools ---"
for t in gcc g++ cmake make git rsync ninja; do
  if command -v $t >/dev/null 2>&1; then echo "$t = $($t --version 2>&1 | head -1)"; else echo "$t = MISSING"; fi
done
echo "--- cross toolchain in PATH ---"
command -v aarch64-buildroot-linux-gnu-g++ || echo "not in PATH"
command -v aarch64-linux-gnu-g++ || echo "not in PATH (arm64 distro cross)"
echo "--- SDK dirs ---"
ls -d ~/rk3568_linux_sdk 2>/dev/null || echo "no ~/rk3568_linux_sdk"
ls -d ~/rk3568_linux_sdk/buildroot/output/*/host/bin 2>/dev/null || true
ls -d /opt/*3568* /opt/*toolchain* /opt/*aarch64* 2>/dev/null || true
echo "--- existing workspace ---"
ls -d ~/rk3568-intrusion-detector ~/rk3568-part-defect-inspection 2>/dev/null || echo "no repos cloned yet"
echo "--- ssh to board reachable? ---"
timeout 5 bash -c 'cat < /dev/null > /dev/tcp/192.168.43.195/22' 2>/dev/null && echo "BOARD_REACHABLE_FROM_VM=yes" || echo "BOARD_REACHABLE_FROM_VM=no"
'@
    $res = & ssh -o BatchMode=yes -o ConnectTimeout=10 tgg@192.168.198.131 $vmCmd 2>&1
    Add-Line "---- VM 探测结果 ----"
    foreach ($line in $res) { Add-Line $line }
}

# ---------- Board ----------
$bd = (Test-NetConnection 192.168.43.195 -Port 22 -WarningAction SilentlyContinue).TcpTestSucceeded
Add-Line ""
Add-Line "################ BOARD 192.168.43.195 (RK3568) ################"
Add-Line "SSH_REACHABLE=$bd"

if ($bd) {
    $bdCmd = @'
echo "--- os ---"; uname -a
echo "--- native build tools ---"
for t in gcc g++ cc cmake make git rsync python3; do
  if command -v $t >/dev/null 2>&1; then echo "$t = $($t --version 2>&1 | head -1)"; else echo "$t = MISSING"; fi
done
echo "--- disk ---"; df -h / /userdata 2>/dev/null
echo "--- data dirs ---"; ls -d /userdata/* 2>/dev/null | head -20
'@
    $res = & ssh -o BatchMode=yes -o ConnectTimeout=10 root@192.168.43.195 $bdCmd 2>&1
    Add-Line "---- 板端探测结果 ----"
    foreach ($line in $res) { Add-Line $line }
}

$L | Out-File $out -Encoding utf8
Write-Host "written: $out"