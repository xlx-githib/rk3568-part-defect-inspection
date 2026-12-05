# RK3568 (aarch64) 交叉编译工具链
#
# 用法：
#   cmake -S . -B build-aarch64 \
#         -DCMAKE_TOOLCHAIN_FILE=cmake/toolchain-rk3568.cmake \
#         -DCMAKE_BUILD_TYPE=Release
#
# 可用环境变量覆盖（脚本 build.sh 会自动设置）：
#   CROSS_COMPILE  工具链前缀，默认 aarch64-buildroot-linux-gnu-
#   BOARD_SYSROOT  板端 sysroot / staging，默认探测正点原子 SDK 路径
#
# 找不到 Buildroot 工具链时会退回发行版工具链 aarch64-linux-gnu-g++，
# 此时若链接报缺库，请显式指定 BOARD_SYSROOT。

set(CMAKE_SYSTEM_NAME Linux)
set(CMAKE_SYSTEM_PROCESSOR aarch64)

# ---- 1. 选定工具链前缀 ----------------------------------------------------
if(NOT DEFINED CROSS_COMPILE OR CROSS_COMPILE STREQUAL "")
    if(EXISTS "$ENV{HOME}/rk3568_linux_sdk/buildroot/output/rockchip_rk3568/host/bin/aarch64-buildroot-linux-gnu-g++")
        set(CROSS_COMPILE "aarch64-buildroot-linux-gnu-")
    else()
        set(CROSS_COMPILE "aarch64-linux-gnu-")
    endif()
endif()

find_program(CMAKE_C_COMPILER   NAMES ${CROSS_COMPILE}gcc REQUIRED)
find_program(CMAKE_CXX_COMPILER NAMES ${CROSS_COMPILE}g++ REQUIRED)
find_program(CMAKE_AR            NAMES ${CROSS_COMPILE}ar)
find_program(CMAKE_RANLIB        NAMES ${CROSS_COMPILE}ranlib)
find_program(CMAKE_STRIP         NAMES ${CROSS_COMPILE}strip)

# ---- 2. sysroot / staging ------------------------------------------------
if(NOT DEFINED BOARD_SYSROOT OR BOARD_SYSROOT STREQUAL "")
    set(_candidates
        "$ENV{HOME}/rk3568_linux_sdk/buildroot/output/rockchip_rk3568/staging"
        "$ENV{HOME}/rk3568_linux_sdk/buildroot/output/rockchip_rk3568/staging/usr"
        "$ENV{HOME}/rk3568_linux_sdk/buildroot/output/rockchip_rk3568/target"
        "/usr/aarch64-linux-gnu"
    )
    foreach(_c IN LISTS _candidates)
        if(EXISTS "${_c}/usr/include" OR EXISTS "${_c}/include")
            set(BOARD_SYSROOT "${_c}")
            break()
        endif()
    endforeach()
endif()

# 把 staging/usr 与 staging（buildroot 的两种常见布局）都试一遍，谁有头文件用谁
if(BOARD_SYSROOT)
    set(CMAKE_SYSROOT "${BOARD_SYSROOT}")
    set(CMAKE_FIND_ROOT_PATH "${BOARD_SYSROOT}")
    if(EXISTS "${BOARD_SYSROOT}/usr/include")
        include_directories(SYSTEM "${BOARD_SYSROOT}/usr/include")
        link_directories("${BOARD_SYSROOT}/usr/lib")
    endif()
    if(EXISTS "${BOARD_SYSROOT}/include" AND NOT BOARD_SYSROOT MATCHES "/usr$")
        include_directories(SYSTEM "${BOARD_SYSROOT}/include")
    endif()
    if(EXISTS "${BOARD_SYSROOT}/lib")
        link_directories("${BOARD_SYSROOT}/lib")
    endif()
endif()

# 交叉编译时：头文件/库只在目标根下找，可执行程序（protoc 之类）在本机找
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)

# 板端自带 libstdc++/libgcc，静态链接 C++ 运行库可少一层部署依赖
set(CMAKE_CXX_FLAGS_INIT "-O2 -Wall -Wextra")
set(CMAKE_EXE_LINKER_FLAGS_INIT "-Wl,--as-needed")

message(STATUS "[toolchain] CROSS_COMPILE = ${CROSS_COMPILE}")
message(STATUS "[toolchain] BOARD_SYSROOT = ${BOARD_SYSROOT}")