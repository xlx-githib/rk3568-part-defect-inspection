cmake_minimum_required(VERSION 3.16)
project(pdi LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release)
endif()

# 源码里有中文注释与中文字符串，MSVC 必须显式指定 UTF-8
if(MSVC)
    add_compile_options(/utf-8 /W4)
    # 统一用 C 的 stdio（板端 g++ 上 fopen 没有问题），关掉 MSVC 的安全警告
    add_compile_definitions(_CRT_SECURE_NO_WARNINGS)
else()
    add_compile_options(-Wall -Wextra)
endif()

find_package(Threads REQUIRED)

add_library(pdi_core STATIC
    src/common/frame.cpp
    src/common/log.cpp
    src/common/json.cpp
    src/common/config.cpp
    src/capture/mock_backend.cpp
    src/capture/playback_backend.cpp
    src/capture/icamera_source.cpp
)
target_include_directories(pdi_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(pdi_core PUBLIC Threads::Threads)

# std::filesystem 在 GCC 8 上要单独链 libstdc++fs（Buildroot 老工具链常见）
if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU" AND CMAKE_CXX_COMPILER_VERSION VERSION_LESS 9.0)
    target_link_libraries(pdi_core PUBLIC stdc++fs)
endif()

# V4L2 后端只在 Linux 上编译（板端）；Windows 下整段不参与构建
if(UNIX AND NOT APPLE)
    if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/src/capture/v4l2_backend.cpp)
        target_sources(pdi_core PRIVATE src/capture/v4l2_backend.cpp)
        target_compile_definitions(pdi_core PUBLIC PDI_HAS_V4L2=1)
    endif()
endif()

add_executable(pdi_app src/main.cpp)
target_link_libraries(pdi_app PRIVATE pdi_core)
