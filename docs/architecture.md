# 架构与代码约定

## 1. 代码风格约定

### 1.1 命名

| 类别 | 规则 | 例子 |
|---|---|---|
| 类型 | 大驼峰 | `Frame`、`MockCameraSource`、`CameraCapability` |
| 函数 / 方法 | 小驼峰，动词开头 | `getFrame`、`validateParams`、`releaseSlot` |
| 变量 / 成员 | 小驼峰，**不加尾下划线**，直接说明「是什么」 | `max_items`、`items`、`items_mutex`、`frame_size` |
| 常量 | `k` + 大驼峰 | `PixelFormat::kNV12` |
| 循环变量 | 用真实含义，不用单字母 | `resolution`、`format`、`row`、`column`（而非 `r`、`f`、`y`、`x`） |
| 可变的「游标」 | 用完整词 | `arguments`（而不是 `ap`）、`time_text`（而不是 `ts`） |

**为什么不加尾下划线**：`cap_` / `q_` / `m_` / `cv_` 这类缩写只有作者自己看得懂，隔一周回来就要重新对照；
而且 `cv` 在本项目里几乎等于 OpenCV 的命名空间，读代码容易串味。

**为什么成员不加 `_` 也不冲突**：成员用「名词」，方法用「动词」，
`items` / `items_mutex` / `items_ready` 与 `size()` / `capacity()` / `push()` 天然不重名。

### 1.2 命名空间

- `.cpp` 文件里统一写 `using namespace std;`、`using namespace std::chrono;`，避免满屏 `std::`。
- `.hpp` 头文件里**保留显式 `std::`**：头文件会被每个包含者继承，
  等以后引入 OpenCV 再 `using namespace cv;` 时，`std::` 与 `cv::` 撞名（`min` / `max` / `count` / `sort`）排查起来很痛苦。
- 用到 OpenCV 的 `.cpp`：保留 `using namespace std;`，但 `cv::` 前缀照写，
  或写成 `namespace cvx = cv;`，不要 `using namespace cv;`。
- 自己的辅助函数不要和标准库同名。例如像素格式名函数叫 `pixelFormatName()`，
  不叫 `to_string()`——后者会把 `std::to_string(int)` 遮住，报错信息还很难懂。

### 1.3 文件内可见性

- 只在当前 `.cpp` 用的函数 / 全局变量放进**匿名命名空间**，而不是靠 `g_` 前缀表示"这是全局的"。
  匿名命名空间已经保证外部链接不可见，前缀是多余的。

## 2. 分层与目录

```
src/common/     帧结构、有界队列、日志（无任何外部依赖）
src/capture/    HAL 接口 + 各后端实现（mock / v4l2 / daheng）
src/infer/      RKNN 推理封装（letterbox / decode / NMS / 坐标逆映射）
src/business/   单件状态机、判定融合、件级统计
src/output/     CSV 日志、JPEG 留档、U 盘导出
board/qt_gui/   板端 Qt 界面
```

依赖方向单向：`board/qt_gui` → `business` → `infer` / `output` → `capture` → `common`。
`capture` 不得反向依赖任何上层，也不得包含 OpenCV / Qt / 相机 SDK 头文件。

## 3. 线程模型

（待补：T1 采集 / T2 推理 / T3 颜色形状 / T4 判定 / T5 显示）

## 4. 帧数据流

（待补：后端借出 → T2 投递结果 + ROI 小图 → 引用归零归还）
