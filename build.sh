#!/bin/bash
# 一键构建 pdi（在 Linux / VM Ubuntu 上执行）
#
#   ./build.sh              # 默认交叉编译 -> build-aarch64/pdi_app（给板端）
#   ./build.sh host         # 本机原生编译 -> build/pdi_app（在 Ubuntu 上跑冒烟测试）
#   ./build.sh cross        # 显式交叉编译
#   ./build.sh clean        # 清掉两个构建目录
#
# 环境变量：
#   CROSS_COMPILE  工具链前缀（默认自动探测 aarch64-buildroot-linux-gnu-）
#   BOARD_SYSROOT  buildroot staging/target 目录
#   JOBS           并行度（默认 nproc）
set -e
cd "$(dirname "$0")"

MODE="${1:-cross}"
JOBS="${JOBS:-$(nproc 2>/dev/null || echo 4)}"

case "$MODE" in
clean)
    rm -rf build build-aarch64
    echo "== cleaned =="
    exit 0
    ;;
host)
    echo "== 原生编译（在 Ubuntu 上跑冒烟/回放）=="
    cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
    cmake --build build -j"$JOBS"
    echo "== done: $(pwd)/build/pdi_app =="
    ;;
cross)
    echo "== 交叉编译 aarch64（给 RK3568 板端）=="
    cmake -S . -B build-aarch64 \
        -DCMAKE_TOOLCHAIN_FILE="$PWD/cmake/toolchain-rk3568.cmake" \
        -DCMAKE_BUILD_TYPE=Release
    cmake --build build-aarch64 -j"$JOBS"
    echo "== done: $(pwd)/build-aarch64/pdi_app =="
    file build-aarch64/pdi_app 2>/dev/null || true
    ;;
*)
    echo "usage: $0 [cross|host|clean]" >&2
    exit 2
    ;;
esac