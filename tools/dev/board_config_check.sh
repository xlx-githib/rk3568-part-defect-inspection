#!/bin/sh
# 板端配置层自检：优先级、错误信息、字段校验。
# 由 PC 通过 sftp 送到 VM，再由 VM 送到板端执行。
#   sh /userdata/pdi/board_config_check.sh
#
# 退出码 0 = 全部通过，1 = 有失败项。
cd /userdata/pdi || exit 1

pass=0
fail=0

# check <说明> <实际退出码>
check() {
    if [ "$2" -eq 0 ]; then
        echo "  OK   $1"
        pass=$((pass + 1))
    else
        echo "  FAIL $1"
        fail=$((fail + 1))
    fi
}

# has <输出> <期望片段> <说明>
has() {
    printf '%s' "$1" | grep -qF "$2"
    check "$3（找 $2）" "$?"
}

echo "== 1. 配置文件被读取 =="
out=$(./pdi_app --config config/pdi.json --frames 2 2>&1)
has "$out" "已加载 config/pdi.json" "读到配置文件"
has "$out" "pool=6，queue=3" "字段值正确"

echo "== 2. 命令行覆盖优先于配置文件 =="
# 断言「生效配置」日志，而不是峰值借出：后者与线程调度有关，
# 队列满时生产者在 push 上自旋会额外占着帧，导致峰值在 3~5 之间浮动。
out=$(./pdi_app --config config/pdi.json --queue 2 --frames 8 2>&1)
has "$out" "生效配置: backend=mock pool=6 queue=2" "queue 被覆盖为 2"

echo "== 3. 类型错：字符串当整数 =="
printf '{\n  "camera": { "pool_size": "6" }\n}\n' > config/_t.json
out=$(./pdi_app --config config/_t.json --frames 1 2>&1)
has "$out" "需要数字" "报错指向 pool_size"

echo "== 4. 范围错 =="
printf '{\n  "camera": { "pool_size": 99 }\n}\n' > config/_t.json
out=$(./pdi_app --config config/_t.json --frames 1 2>&1)
has "$out" "pool_size = 99 超出允许范围 [2, 32]" "报出允许范围"

echo "== 5. 枚举错 =="
printf '{\n  "camera": { "type": "v4l3" }\n}\n' > config/_t.json
out=$(./pdi_app --config config/_t.json --frames 1 2>&1)
has "$out" "camera.type 只能是 mock / v4l2 / playback / daheng" "列全合法取值"

echo "== 6. 跨字段校验 =="
printf '{\n  "inspect": { "delta_e_warn": 5.0, "delta_e_fail": 2.0 }\n}\n' > config/_t.json
out=$(./pdi_app --config config/_t.json --frames 1 2>&1)
has "$out" "不能小于 delta_e_warn (5)" "指出两个值"

echo "== 7. 语法错：报错精确到行列 =="
printf "{\n  'x': 1\n}\n" > config/_t.json
out=$(./pdi_app --config config/_t.json --frames 1 2>&1)
has "$out" "第 2 行第 3 列" "行号列号都对"

echo "== 8. 坏配置必须拒绝启动 =="
printf '{\n  "camera": { "type": "v4l3" }\n}\n' > config/_t.json
./pdi_app --config config/_t.json --frames 1 >/dev/null 2>&1
[ $? -ne 0 ]
check "退出码非 0" "$?"

echo "== 9. 配置文件缺失 -> 用默认值继续 =="
out=$(./pdi_app --config config/_nope.json --frames 2 2>&1)
has "$out" "不存在，使用内置默认值" "给出警告"
has "$out" "pool=6" "继续用默认 pool=6"

rm -f config/_t.json

echo
echo "板端结果：通过 $pass，失败 $fail"
[ "$fail" -eq 0 ] || exit 1