# 基于机器视觉的工业零件颜色与形状缺陷检测系统

Machine-Vision Based Part Defect Inspection System (RK3568 + Daheng Industrial Camera)

> 本科毕业设计。仓库当前处于**软件骨架搭建阶段**：需求基线 V2.0 已完成评审，代码尚未开始。

## 1. 项目定位

单工位、固定视角的零件外观检测。相机取像后，在 RK3568 板端完成目标定位、缺陷分类、颜色量化与融合判定，结果实时绘制在 5.5 寸 MIPI 屏上，NG 件自动留档并支持按日统计与一键导出。

| 项 | 内容 |
|---|---|
| 主控 | RK3568（4×Cortex-A55，NPU 1.0 TOPS，4 GB / 64 GB） |
| 相机（最终） | 大恒（Daheng）工业相机，GigE Vision / USB3 Vision，Galaxy SDK 或 Aravis |
| 相机（本期替代） | 正点原子 MCOV13850，MIPI CSI-2，V4L2 |
| 显示 | 5.5 寸 MIPI DSI，1920×1080，电容触摸，Qt 5.15 + Wayland |
| 推理 | RKNN（YOLO 系列，INT8），librknnrt |
| 传统视觉 | OpenCV 4.5+（颜色量化、轮廓与形状特征） |

## 2. 本期的核心交付物：相机抽象层（HAL）

**最终形态是大恒工业相机，OV13850 只是临时替代。** 因此在没有工业相机的阶段，本期的重点不是把某台相机调到极致，而是把**与设备无关的那一层**做扎实：

- `Frame` 帧契约：数据指针、stride、宽高、像素格式、时间戳、帧序号、归还回调（`release_cb`）
- `ICameraSource`：`open / getFrame / close / getCapabilities`
- 帧所有权模型：后端借出、引用计数归零时归还（V4L2 的 `QBUF` / SDK 的 `QueueBuffer`）
- 能力查询驱动配置校验与界面下拉框，代码中不出现 `1920x1080`、`NV12` 等硬编码
- `MockBackend`：不接任何相机即可在桌面上跑通整条链路并验证帧归还

换相机时只新增一个 `DahengBackend`，算法、判定、界面、留档、统计不改动。

## 3. 目录结构

```
src/
  capture/     相机 HAL 与各后端实现（v4l2 / daheng / mock）
  common/      帧结构、有界队列、配置、日志、控制台
  infer/       RKNN 推理封装（letterbox / decode / NMS / 坐标逆映射）
  business/    单件状态机、判定融合、件级统计
  output/      CSV 日志、JPEG 留档、U 盘导出、推流（可选）
board/qt_gui/  板端 Qt 界面（Wayland）
host/qt_gui/   PC 端上位机 / 离线工具（可选）
config/        运行配置（JSON，按后端分节）
models/        RKNN 模型与类别表（模型文件不入库）
tools/         板端调试脚本、PC 端离线工具
docs/          架构、需求、源文件地图、开发日志、学习笔记
```

## 4. 文档

| 文件 | 说明 |
|---|---|
| `docs/plan.md` | 阶段计划、当前进度、待办 |
| `docs/srs-review.md` | 需求 V2.0 的评审结论与遗留待改项 |
| `docs/architecture.md` | 代码风格约定、分层与依赖方向、线程模型（待补） |
| `docs/study/opencv-roadmap.md` | OpenCV 学习路线（3 周）与必学 API 对照表 |
| `docs/devlog/` | 每日真实进度与踩坑记录 |
| `docs/source-map.md` | 关键文件与函数行号索引（待补） |

## 4.1 开发链路（PC → VM → 板端）

| 环节 | 在哪做 | 做什么 |
|---|---|---|
| 写代码 | PC VS Code | 提交、push |
| 编译 | VM Ubuntu | `git pull` + `./build.sh`（交叉编译 aarch64） |
| 部署 | VM | `./deploy.sh`（scp/rsync 到 `/userdata/pdi`） |
| 运行/看日志 | 板端 | `./pdi_app ...`，或 `ssh board` 直接进板端 |

`ssh board` 走的免密公钥已在板端 `/root/.ssh/authorized_keys`，日常改配置、看日志、杀进程用它最方便。
**不建议**在板端跑 VS Code Server（Buildroot 无 HTTPS 下载能力、热点传输 150MB 易断、板端 4 GB RAM 也吃紧）。

## 5. 关联仓库

- 前置项目（技术验证 / 代码复用来源）：`rk3568-intrusion-detector`
  已跑通 V4L2 采集、RKNN 推理、有界队列、Qt 板端界面、GStreamer 推流、运行时参数热更新。

## 6. 当前状态

- [x] 需求规格说明书 V2.0（评审稿）
- [ ] 需求遗留问题修订（见 `docs/srs-review.md`）
- [x] HAL 接口契约（首版）
- [x] Mock 后端 + 帧所有权回归用例
- [ ] 离线回放链路
- [ ] V4L2 后端（OV13850 真帧）
- [ ] 数据集与模型训练
- [ ] 颜色量化 / 形状量化模块
- [ ] 板端界面与留档
- [ ] 大恒后端落地（后续阶段）

## 7. 构建与运行

纯 C++17，无第三方依赖。**源码只在 PC / VM 用 git 同步，板端不写代码、不做编译**：

```
PC (VS Code 写代码)  --git push-->  VM Ubuntu (pull + 交叉编译)  --scp/rsync-->  RK3568 (只运行)
```

### 7.1 PC 上（Windows，快速改代码 + 跑冒烟测试）

```
cmake -S . -B build -G "Visual Studio 17 2022" -A x64
cmake --build build --config Release
build\Release\pdi_app.exe --frames 90 --fps 30 --size 1280x720
```

### 7.2 VM 上（Ubuntu，交叉编译给板端）

VM 里 clone 本仓库后（只需一次）：

```
git clone https://github.com/xlx-githib/rk3568-part-defect-inspection.git
cd rk3568-part-defect-inspection
```

之后每次迭代：

```
git pull
./build.sh              # 交叉编译 -> build-aarch64/pdi_app
./build.sh host         # 可选：本机原生编译，在 Ubuntu 上直接跑冒烟测试
./deploy.sh             # 上传到板端 /userdata/pdi 并试运行
./deploy.sh -n          # 只上传不运行
```

`build.sh` 会自动使用 `cmake/toolchain-rk3568.cmake`，并在
`$HOME/rk3568_linux_sdk/buildroot/output/rockchip_rk3568/host/bin/aarch64-buildroot-linux-gnu-g++`
存在时优先用它；否则退回发行版 `aarch64-linux-gnu-g++`。
可用 `CROSS_COMPILE=aarch64-xxx- ./build.sh` 或 `BOARD_SYSROOT=/path/staging ./build.sh` 覆盖。

### 7.3 板端

`./deploy.sh` 已经把二进制放到 `/userdata/pdi/`，板端只做：

```
cd /userdata/pdi && ./pdi_app --frames 60
```

> 板端 OpenSSH 是 8.8（Buildroot），新版 `scp` 会因 SFTP 协议协商失败返回 255，
> 因此脚本用 `scp -O`（旧协议），板端装过 rsync 时优先用 rsync。
> 无线路径走手机热点，大文件传输易断——二进制只有几百 KB，没问题；
> 千万别把 VS Code Server（~150MB）往板端拷。

`pdi_app` 目前是阶段 0 的冒烟测试：打印后端能力 → 验证帧所有权（复制共享、最后一个引用才归还）→ 跑生产者/队列/消费者流水线并断言「产出帧数 == 归还帧数」。

常用参数：`--frames N`、`--fps F`、`--size WxH`、`--format gray|nv12|bgr`、`--pool N`（模拟驱动缓冲数）、`--queue N`。
