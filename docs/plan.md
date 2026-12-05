# 阶段计划与进度

## 总体节奏

| 阶段 | 时间 | 产出 | 状态 |
|---|---|---|---|
| 0 需求收敛 + 骨架 | 2026-11-08 ~ 11-21（2 周） | 需求 V2.1、HAL 契约、Mock 后端、离线回放、仓库骨架 | 进行中 |
| 1 数据集 + 模型 | 11-22 ~ 12-20（4 周） | 自采数据集、训练、ONNX→RKNN INT8、板端跑通 | 未开始 |
| 2 颜色 + 形状量化 | 12-21 ~ 01-18（4 周） | 颜色量化、形状量化、融合判定、离线评测（混淆矩阵 / ΔE 分布） | 未开始 |
| 3 板端系统集成 | 01-19 ~ 02-22（5 周，含寒假） | 界面、看板、留档、导出、端到端调优 | 未开始 |
| 4 稳定性 + 文档 | 02-23 ~ 03-22（4 周） | 长稳、降级、HAL 契约测试、SRS 回写 | 未开始 |
| 5 论文与答辩 | 03-23 ~ 04-30 | 论文、图表、实验补全、PPT | 未开始 |

## 阶段 0 任务分解（当前）

- [ ] SRS 遗留 8 项修订 → V2.1（见 `srs-review.md`）
- [x] HAL 接口契约（首版）：`Frame` / `ICameraSource` / `CameraCapability` / `validateParams`
      —— `src/common/frame.hpp`、`src/capture/icamera_source.hpp`
- [x] `MockBackend`（按固定节奏出帧、校验归还）—— `src/capture/mock_backend.*`
- [x] 有界队列、日志基础设施 —— `src/common/block_queue.hpp`、`src/common/log.*`
- [x] 离线回放（图片序列 → 与在线相同链路）—— **2026-12-05 板端实测通过**：`PlaybackCameraSource`
      支持 P5 PGM 序列与裸 NV12/YUV 帧序列；板端回放 40 帧（15 帧素材循环）全部通过，
      回放输出与原始素材 **MD5 逐字节一致**，可复现性得到验证。用法：
      `./pdi_app --backend playback --source samples --frames 40 --fps 60`
- [x] 配置（JSON 分节，`camera.type` / `camera.v4l2` / `camera.daheng`）—— **2026-12-06 三端实测通过**：手写递归下降 JSON 解析器（`src/common/json.*`，零第三方依赖，报错精确到行列）+ 强类型配置层（`src/common/config.*`）+ 样例配置 `config/pdi.json` + 文档 `docs/config.md`；优先级为 `配置文件 < 命令行 < PC 远程下发`，命令行全部用 `std::optional`，缺字段用默认值、字段类型错则拒绝启动。PC(MSVC `/W4`) / VM(aarch64 GCC 10.3.0 `-Wall -Wextra`) 均零错误零警告，板端 9 组断言全过（脚本 `tools/dev/board_config_check.sh`）
- [ ] PC 端 Qt 调试界面 + 板端最小 TCP JSON 协议（原板端 GUI 方案已废弃：1080p Qt+Weston 占满 4 核）
- [x] `V4l2Backend`（OV13850 真帧，板端）—— **2026-12-05 板端实测通过**：1280x720 NV12，取帧 20/归还 30、峰值借出 5（池 6）、异常 0，图像质量与 `v4l2-ctl` 参考帧一致
- [x] OpenCV 学习（用户已掌握基础）

## 待确认事项（阻塞项）

1. ~~**Galaxy SDK 是否有 aarch64 Linux 版本**~~ —— ✅ **已确认：有 aarch64 版本**（2026-12-05）。
   结论：大恒后端走 **Galaxy SDK 原生路线**，不启用 Aravis 备选方案。
   策略：相机到货前，先把与设备无关的部分全部做完（HAL / 回放 / 配置 / 算法 / 判定 / 队列 / 日志），
   到货后只需补一个 `DahengBackend : ICameraSource`（约 400 行）即可对接，其余代码零改动。
   需向厂商索取：aarch64 Linux 版 SDK 包 + `libgxiapi.so` 的构建说明 + 触发/曝光/增益 API 文档。
2. ~~**正点原子镜像 `/data` 分区实际大小与挂载点**~~ —— ✅ **已实测：`/userdata` 52G**，`/dev/root` 5.9G（剩 4.8G）。
   留档与模型统一放 `/userdata`，够用。
3. **板端是否交叉编译 OpenCV** —— 等 PC 端算法验证完成后再定，三条路线：交叉编译 / 自写 / PC 验证 + 板端自写 + 对拍。

## 复用清单（来自 rk3568-intrusion-detector）

| 用途 | 来源文件 | 改造点 |
|---|---|---|
| V4L2 采集 | `src/capture/v4l2_camera.*` | 抽出 `V4l2Backend`，实现 `ICameraSource` |
| 有界队列 | `src/common/block_queue.hpp` | 直接复用（已是满丢最旧 + move 语义） |
| 帧结构 | `src/common/frame.hpp` | 补 stride / format / ts / release_cb |
| RKNN 推理 | `src/infer/rknn_engine.*` | 换类别表与后处理参数 |
| 单件状态机 | `src/business/roi_monitor.*` | stay/leave_confirm → 件级判定与去重 |
| 板端界面 | `board/qt_gui/*` | 改布局、叠加绘制、看板 |
| 运行时参数 | `src/common/console.*` | 复用控制台热更新思路 |
