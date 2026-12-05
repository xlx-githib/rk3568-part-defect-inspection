# 板端验证工具（PC → VM → 板端）

三段链路，每一段用一种可行协议：

```
PC (Windows)  --sftp-->  VM (Ubuntu 20.04)  --ssh-->  板端 (Buildroot aarch64)
```

## 为什么这么绕

| 链路 | 可行方式 | 不可行的方式 |
| --- | --- | --- |
| PC → VM | `sftp put` | 管道（PowerShell 会截断二进制，只剩 57 字节）；`scp`/`rsync`（版本不兼容） |
| PC → 板端 | 无直连 | 同上，且板端与 PC 不同网段 |
| VM → 板端 | `ssh` + `tar` 管道 | `scp`（OpenSSH 8.2 老式 scp 与板端 8.8 协商失败） |

**关键结论**：`sftp` 的 `put` 走独立协议，完全绕过 PowerShell 的文本管道，是本机唯一可靠的二进制传输方式。

## 完整流程

```powershell
cd d:\rk3568-part-defect-inspection

# 1. 提交改动（git archive 只打包已提交内容）
git add -A
git commit -m "..."

# 2. 打包并送到 VM
git archive --format=tar -o tools\dev\_pdi.tar HEAD
"put tools/dev/_pdi.tar /home/tgg/pdi.tar" | sftp -b - tgg@192.168.198.131

# 3. VM 解包 + 交叉编译
ssh tgg@192.168.198.131 "cd ~ && rm -rf pdi-src && mkdir pdi-src && tar -xf pdi.tar -C pdi-src && cd pdi-src && chmod +x build.sh deploy.sh && ./build.sh"

# 4. 部署到板端（RUN=0 只传不跑）
ssh tgg@192.168.198.131 "cd ~/pdi-src && RUN=0 ./deploy.sh"

# 5. 跑板端自检
ssh tgg@192.168.198.131 "cd ~/pdi-src && tar -cf - -C tools/dev board_config_check.sh | ssh -o StrictHostKeyChecking=no root@192.168.43.195 'tar -xf - -C /userdata/pdi'"
ssh tgg@192.168.198.131 "bash ~/vm_board.sh 'cd /userdata/pdi; sh board_config_check.sh'"
```

## 引号陷阱（踩过很多次）

PowerShell 会把 `\"` 当成字符串结束符，于是 `ssh host "cmd | grep -E \"a|b\""` 里的 `|` 被 PowerShell 自己吃掉，报 `无法将"b"项识别为 cmdlet`。

**三个规避办法，按推荐度排序：**

1. 远端命令写进 `.sh` 文件，用 sftp 送过去执行（`board_config_check.sh` 就是这么来的）
2. 外层用单引号，内层用双引号：`ssh vm 'bash ~/vm_board.sh "cd /x; ./app | tail -5"'`
3. 管道两端不加引号嵌套——需要 `grep -E` 时改用 `egrep 'a|b'` 并整体只用一层引号

## 已知坑

- **`git archive` 丢失可执行位** → 解包后必须 `chmod +x build.sh deploy.sh`，否则 `BUILD_EXIT=126`
- **板端 `ssh host "cd x && ./app"` 有时找不到文件** → 改成 `cd x; ./app`（分号），且板端 `root` 的 HOME 与 `sudo` 环境不同
- **峰值借出不是确定值** → 队列满时生产者会在 push 上自旋并继续持有帧，峰值在 3~5 浮动，不能拿来断言。断言请用「生效配置」日志行
- **`./build.sh` 会重建 `build-aarch64/`**，若之前用 root 跑过，普通用户会因权限失败 → `sudo rm -rf build-aarch64` 再编