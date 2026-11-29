#!/usr/bin/env bash
# 板端环境自检：在 RK3568 上执行，把完整输出贴回来即可
#   chmod +x check_env.sh && ./check_env.sh
# 只读取信息，不修改系统
set -u

line() { printf '\n===== %s =====\n' "$1"; }

line "系统"
uname -a
nproc
head -n 3 /etc/os-release 2>/dev/null

line "工具链"
for tool in gcc g++ cmake make git ninja v4l2-ctl ffmpeg; do
    if command -v "$tool" >/dev/null 2>&1; then
        printf '%-9s %s\n' "$tool" "$("$tool" --version 2>&1 | head -n 1)"
    else
        printf '%-9s 未安装\n' "$tool"
    fi
done

line "摄像头节点"
ls -l /dev/video* 2>/dev/null || echo "没有 /dev/video*（相机没插好或驱动没加载）"
if command -v v4l2-ctl >/dev/null 2>&1; then
    v4l2-ctl --list-devices 2>&1
else
    echo "v4l2-ctl 未安装：sudo apt install v4l-utils"
fi

line "摄像头支持的格式（逐个节点，最多 30 行/节点）"
for node in /dev/video*; do
    [ -e "$node" ] || continue
    echo "--- $node ---"
    command -v v4l2-ctl >/dev/null 2>&1 && v4l2-ctl -d "$node" --list-formats-ext 2>&1 | head -n 30
done

line "媒体拓扑（确认 ISP / CSI 链路）"
command -v media-ctl >/dev/null 2>&1 && media-ctl -p 2>&1 | head -n 40 || echo "media-ctl 未安装（apt install v4l-utils）"
dmesg 2>/dev/null | grep -iE "ov13850|rkcif|rkisp|v4l2" | tail -n 15

line "OpenCV 现状（决定要不要交叉编译）"
if pkg-config --exists opencv4 2>/dev/null; then
    echo "pkg-config opencv4: $(pkg-config --modversion opencv4)"
else
    echo "pkg-config 查不到 opencv4"
fi
ls -d /usr/include/opencv* 2>/dev/null || echo "无 opencv 头文件目录"
ls /usr/lib/*/libopencv_core* 2>/dev/null | head -n 3 || echo "无 opencv 库文件"

line "内存 / 磁盘（留档目录要用 /data）"
free -m
df -h / /data /userdata 2>/dev/null

line "结束：把以上完整输出贴回对话即可"
