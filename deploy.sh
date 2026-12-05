#!/bin/bash
# 把交叉编译产物推到板端并可选地跑起来。
#
#   ./deploy.sh                      # 传到板端 /userdata/pdi 并跑一次冒烟
#   ./deploy.sh -n                   # 只传，不运行
#   BOARD=root@192.168.43.195 ./deploy.sh
#
# 注意：板端是 OpenSSH 8.8（Buildroot），scp 新版走 SFTP 协议会失败，
#       这里默认用 `scp -O`（旧协议）；若板端有 rsync 会优先用 rsync。
set -e
cd "$(dirname "$0")"

BOARD="${BOARD:-root@192.168.43.195}"
DEST="${DEST:-/userdata/pdi}"
RUN="${RUN:-1}"
BIN="${BIN:-build-aarch64/pdi_app}"
ARGS="${ARGS:---frames 60 --fps 30 --size 1280x720}"

if [ "$1" = "-n" ]; then RUN=0; fi

[ -f "$BIN" ] || { echo "!! 找不到 $BIN，先跑 ./build.sh" >&2; exit 1; }

SSH_OPTS=(-o ConnectTimeout=8 -o StrictHostKeyChecking=no)
echo "== 目标板端: $BOARD:$DEST =="
ssh "${SSH_OPTS[@]}" "$BOARD" "mkdir -p '$DEST'"

echo "== 上传可执行文件 =="
if ssh "${SSH_OPTS[@]}" "$BOARD" "command -v rsync >/dev/null"; then
    rsync -az -e "ssh ${SSH_OPTS[*]}" "$BIN" "$BOARD:$DEST/"
else
    scp -O "${SSH_OPTS[@]}" "$BIN" "$BOARD:$DEST/"
fi

# 配置与随包资源（存在才传）
for extra in config models; do
    [ -d "$extra" ] || continue
    echo "== 上传 $extra/ =="
    if ssh "${SSH_OPTS[@]}" "$BOARD" "command -v rsync >/dev/null"; then
        rsync -az --exclude '.gitkeep' -e "ssh ${SSH_OPTS[*]}" "$extra" "$BOARD:$DEST/"
    else
        scp -O -r "${SSH_OPTS[@]}" "$extra" "$BOARD:$DEST/"
    fi
done

if [ "$RUN" != "1" ]; then
    echo "== 已上传，未运行（RUN=0）=="
    exit 0
fi

echo "== 板端试运行: $DEST/$(basename "$BIN") $ARGS =="
ssh "${SSH_OPTS[@]}" "$BOARD" "chmod +x '$DEST/$(basename "$BIN")'; cd '$DEST' && ./$(basename "$BIN") $ARGS"