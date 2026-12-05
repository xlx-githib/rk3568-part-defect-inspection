# 本地（PC）开发构建辅助脚本
#
# 交叉编译走 VM 的 build.sh，这个脚本只用于 PC 上快速验证：
# 编译 pdi_core + pdi_app，方便在 Windows 上跑 mock/playback 后端做逻辑调试。
#
# 用法：  .\tools\dev\build_pc.ps1
#         .\tools\dev\build_pc.ps1 -Clean

param(
    [switch]$Clean
)

$ErrorActionPreference = "Stop"

$cmake = "C:\Program Files\Microsoft Visual Studio\2022\Community\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe"
if (-not (Test-Path $cmake)) {
    $candidates = Get-ChildItem "C:\Program Files\Microsoft Visual Studio" -Directory -ErrorAction SilentlyContinue |
        ForEach-Object { Join-Path $_.FullName "Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe" } |
        Where-Object { Test-Path $_ }
    if ($candidates) { $cmake = $candidates[0] }
    else { throw "找不到 cmake.exe，请装 Visual Studio 的 C++ 工作负载或独立 CMake。" }
}

$root = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
$build = Join-Path $root "build-dev"

if ($Clean -and (Test-Path $build)) {
    Remove-Item $build -Recurse -Force
}
if (-not (Test-Path $build)) {
    New-Item -ItemType Directory $build | Out-Null
}

Push-Location $build
try {
    & $cmake $root -DCMAKE_BUILD_TYPE=Release -G "Visual Studio 17 2022" -A x64
    if ($LASTEXITCODE -ne 0) { throw "cmake 配置失败" }
    & $cmake --build . --config Release
    if ($LASTEXITCODE -ne 0) { throw "编译失败" }
    Write-Host "`n完成：$build\Release\pdi_app.exe" -ForegroundColor Green
} finally {
    Pop-Location
}