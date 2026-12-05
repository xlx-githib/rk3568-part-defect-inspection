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
# 优先用正点原子 SDK 的 Buildroot 工具链，它自带完整 sysroot；
# 找不到才退回发行版交叉套件（需 apt install g++-aarch64-linux-gnu）。
if(NOT DEFINED CROSS_COMPILE OR CROSS_COMPILE STREQUAL "")
    file(GLOB _br_gpp "$ENV{HOME}/rk3568_linux_sdk/buildroot/output/*/host/bin/aarch64-buildroot-linux-gnu-g++")
    if(_br_gpp)
        list(GET _br_gpp 0 _br_gpp_first)
        get_filename_component(_br_bin "${_br_gpp_first}" DIRECTORY)
        set(CROSS_COMPILE "${_br_bin}/aarch64-buildroot-linux-gnu-")
        set(_USE_BR_TOOLCHAIN TRUE)
    else()
        set(CROSS_COMPILE "aarch64-linux-gnu-")
        set(_USE_BR_TOOLCHAIN FALSE)
    endif()
endif()

if(_USE_BR_TOOLCHAIN)
    # 直接给绝对路径，绕开 PATH
    set(CMAKE_C_COMPILER   "${CROSS_COMPILE}gcc")
    set(CMAKE_CXX_COMPILER "${CROSS_COMPILE}g++")
    find_program(CMAKE_AR     NAMES "${CROSS_COMPILE}ar")
    find_program(CMAKE_RANLIB NAMES "${CROSS_COMPILE}ranlib")
    find_program(CMAKE_STRIP  NAMES "${CROSS_COMPILE}strip")
    # 关键：Buildroot 工具链自带的 sysroot 已经指向 target/usr，
    # 再设 CMAKE_SYSROOT 会把它覆盖掉，导致找不到 libc 头文件。这里坚决不设。
    message(STATUS "[toolchain] 使用 Buildroot 工具链（内置 sysroot）: ${CROSS_COMPILE}")
else()
    find_program(CMAKE_C_COMPILER   NAMES ${CROSS_COMPILE}gcc REQUIRED)
    find_program(CMAKE_CXX_COMPILER NAMES ${CROSS_COMPILE}g++ REQUIRED)
    find_program(CMAKE_AR            NAMES ${CROSS_COMPILE}ar)
    find_program(CMAKE_RANLIB        NAMES ${CROSS_COMPILE}ranlib)
    find_program(CMAKE_STRIP         NAMES ${CROSS_COMPILE}strip)

    # 发行版套件没有目标 libc，必须显式给 sysroot
    if(NOT DEFINED BOARD_SYSROOT OR BOARD_SYSROOT STREQUAL "")
        file(GLOB _staging_dirs "$ENV{HOME}/rk3568_linux_sdk/buildroot/output/*/staging")
        if(_staging_dirs)
            list(GET _staging_dirs 0 BOARD_SYSROOT)
        endif()
    endif()
    if(BOARD_SYSROOT AND EXISTS "${BOARD_SYSROOT}/usr/include")
        set(CMAKE_SYSROOT "${BOARD_SYSROOT}")
        set(CMAKE_FIND_ROOT_PATH "${BOARD_SYSROOT}")
        link_directories("${BOARD_SYSROOT}/usr/lib")
        message(STATUS "[toolchain] 使用发行版交叉套件 + staging: ${BOARD_SYSROOT}")
    else()
        message(STATUS "[toolchain] 使用发行版交叉套件（无 staging）: ${CROSS_COMPILE}")
    endif()
endif()

# 交叉编译时：头文件/库只在目标根下找，可执行程序（protoc 之类）在本机找
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)

set(CMAKE_CXX_FLAGS_INIT "-O2 -Wall -Wextra")
set(CMAKE_EXE_LINKER_FLAGS_INIT "-Wl,--as-needed")