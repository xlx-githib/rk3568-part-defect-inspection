#!/bin/bash
# 把交叉编译产物推到板端并可选地跑起来。
#
#   ./deploy.sh                      # 传到板端 /userdata/pdi 并跑一次冒烟
#   ./deploy.sh -n                   # 只传，不运行
#   BOARD=root@192.168.43.195 ./deploy.sh
#
# 为什么不直接用 scp/rsync：
#   * PC 的 OpenSSH 9.x 默认走 SFTP 协议，板端 8.8 协商失败（255）
#   * VM 的 OpenSSH 8.2 是老式 scp，不认识 -O 开关
#   * 板端 rsync 3.1.3 因 zlib 编译方式拒绝 -z
# 所以统一用 tar 走 ssh 管道——两端都有 tar，协议层面无坑。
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

BASENAME="$(basename "$BIN")"
BINDIR="$(dirname "$BIN")"

# 用暂存目录拼出「扁平」的待传结构：pdi_app 放顶层，config/models 原样
STAGE="$(mktemp -d)"
trap 'rm -rf "$STAGE"' EXIT

cp "$BIN" "$STAGE/$BASENAME"
for extra in config models; do
    [ -d "$extra" ] && cp -r "$extra" "$STAGE/"
done

echo "== 上传: $(ls "$STAGE" | tr '\n' ' ')=="
tar -cf - --exclude='.gitkeep' -C "$STAGE" . \
    | ssh "${SSH_OPTS[@]}" "$BOARD" "mkdir -p '$DEST' && tar -xf - -C '$DEST'"

if [ "$RUN" != "1" ]; then
    echo "== 已上传到 $DEST，未运行（RUN=0）=="
    exit 0
fi

echo "== 板端试运行: $DEST/$BASENAME $ARGS =="
ssh "${SSH_OPTS[@]}" "$BOARD" "chmod +x '$DEST/$BASENAME'; cd '$DEST' && ./$BASENAME $ARGS"