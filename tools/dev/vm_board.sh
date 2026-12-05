#!/bin/bash
# 在 VM 上跑：登到板端执行一条命令，把原始输出带回来。
# 用法：bash vm_board.sh '板端要执行的命令'
# 之所以单独成文件：PowerShell → ssh → ssh 三层引号嵌套无法可靠转义。
BOARD=root@192.168.43.195
ssh -o StrictHostKeyChecking=no -o ConnectTimeout=8 "$BOARD" "$1"