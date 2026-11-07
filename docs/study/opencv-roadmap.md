# OpenCV 学习路线（面向本项目的 3 周计划）

> 目标：**不学"OpenCV 全貌"，只学本项目用得上的 6 块**。学完第 2 周即可实现 SRS 3.4 节（颜色量化）全部需求；学完第 3 周即可补上 SRS 里缺失的「形状量化」模块。
>
> 时间预算：每天 1~1.5 h，共约 20 h。每周一个小工具作为可验证产出。

## 0. 两条原则

1. **先用 Python 学算法，再用 C++ 改写上板。** OpenCV 的 Python 与 C++ API 名称几乎一一对应（`cv2.cvtColor` ↔ `cv::cvtColor`），先学 Python 可以省掉编译、内存管理、指针的干扰，把注意力放在"图像怎么算"上。等到写板端代码时只做 API 翻译。
2. **只学本项目的 6 块，其余一概跳过。** 特征点匹配（SIFT/ORB）、光流、DNN 模块、video 模块、photo 模块的高级功能与这个项目无关，学了也不会用。

## 1. 环境准备（半天）

```bash
# PC 端（推荐先用这个）
pip install opencv-python numpy matplotlib
python -c "import cv2; print(cv2.__version__)"   # 确认 >= 4.5
```

- 编辑器：VS Code + Python 插件；或直接用 Jupyter Notebook（画图方便，适合边看边试）
- 素材：自己拍的零件照片 20~30 张；也可以用 OpenCV 自带的 `samples/data/*.jpg`
- **不要**一上来就在板子上折腾交叉编译 OpenCV，那是第 2 周之后才需要决策的事

## 2. 第 1 周：图像基础 + ROI 统计（对应 FR-COL-01/04/05/06/07）

| 天 | 内容 | 关键 API | 验证方式 |
|---|---|---|---|
| 1 | 图像是 numpy 数组：形状 `(H,W,3)`、`uint8`、**BGR 不是 RGB**；读/写/显示 | `imread / imwrite / imshow / waitKey` | 打印 `img.shape`、`img.dtype`，把通道顺序打乱看图变色 |
| 2 | ROI 切片、缩放、**视图 vs 拷贝**（关键坑） | `img[y1:y2, x1:x2]`、`.copy()`、`resize` | 改 ROI 像素看原图是否变化 |
| 3 | 色彩空间转换；**8 位图 H∈[0,179]**, S,V∈[0,255] | `cvtColor(BGR2HSV / BGR2Lab / BGR2GRAY)` | 打印某像素的 BGR 与 HSV，手算核对 |
| 4 | 掩膜与逻辑运算 | `inRange`、`bitwise_and`、`countNonZero` | 只保留红色区域并统计像素数 |
| 5 | 形态学去噪（SRS 要求 3×3 开闭运算） | `getStructuringElement`、`morphologyEx(MORPH_OPEN/CLOSE)` | 加椒盐噪声后看掩膜是否干净 |
| 6 | 带掩膜的统计量 + **环形量平均色相** | `meanStdDev(src, mask=...)`、`np.sin/np.cos` + `atan2` | 用红色零件（跨 0 边界）验证：直接平均会错，圆上平均才对 |
| 7 | **小工具 1**：`roi_stats.py` — 框选 ROI → 输出 HSV 均值/标准差 + 有效像素占比 | 综合 | 输出结果与肉眼判断一致 |

**第 1 周结束你应该能回答**：为什么不能对 640×640 的模型输入做颜色统计？为什么平均色相要先转单位圆？

## 3. 第 2 周：颜色量化与色差（对应 FR-COL-08~13、FR-ILL-03）

| 天 | 内容 | 关键点 |
|---|---|---|
| 8 | HSV 色相分区 → 中文颜色词 | 按 SRS 表5 的 9 个区间实现，注意 H 是 0~179 |
| 9 | 修饰词逻辑（明度/饱和度阈值） | 阈值来自配置，不要硬编码 |
| 10 | Lab 空间与 ΔE：先手算 **CIE76**（欧氏距离，10 行代码） | `L*a*b*` 三通道含义；8 位图需先归一化到实际量程 |
| 11 | **CIEDE2000**：查公式实现，或用 `colour-science` 库对拍验证 | 建议：自己实现 + 用库校验 10 组随机色，误差 < 0.01 |
| 12 | 反光/阴影/低饱和掩膜 + 有效像素占比判定 | V≥230&S≤30 高光、V≤50 阴影、S≤30 背景 |
| 13 | **阈值扫描**：把 3 种颜色零件的 ΔE 分布画成直方图，看能否用一条阈值分开 | 这是论文里最漂亮的一张图 |
| 14 | **小工具 2**：`delta_e.py` — 双击选标准图与待测图 → 输出 ΔE + 判定 | 顺带产出 `color_std.json` 的雏形 |

**第 2 周结束**：SRS 3.4 节的颜色部分可以完整实现；你也有了「ΔE 阈值怎么定」的实证依据（而不是抄别人的 2.0/4.0）。

## 4. 第 3 周：形状量化（SRS 缺这块，属于加分项）

> 现在文档里「形状缺陷」完全依赖 YOLO 分类，没有量化依据。补上这一块，题目里的"形状"才站得住，答辩也有算法可讲。

| 天 | 内容 | 关键 API |
|---|---|---|
| 15 | 前景分割：固定背景板 + Otsu 阈值 / 颜色阈值 | `cvtColor`、`threshold(THRESH_OTSU)` |
| 16 | 轮廓提取与基本量 | `findContours(RETR_EXTERNAL, CHAIN_APPROX_SIMPLE)`、`contourArea`、`arcLength` |
| 17 | 形状描述子：**圆度** $4\pi A/P^2$、**凸性** $A/A_{convex}$、长宽比、最小外接矩形填充率 | `convexHull`、`minAreaRect`、`boxPoints` |
| 18 | **凸缺陷检测**（直接对应"缺角/崩边"） | `convexityDefects`，看缺陷深度与面积 |
| 19 | 多边形逼近与 Hu 矩 | `approxPolyDP`、`matchShapes` |
| 20 | 多目标与最小面积过滤；参数敏感性实验 | — |
| 21 | **小工具 3**：`shape_defect.py` — 输入图 → 标出缺口位置 + 输出圆度/凸性/缺口面积比 | 用人工剪角的零件照片验证 |

**第 3 周结束**：你有了与颜色模块并列的「形状量化」模块，两者共同构成"双量化 + 深度学习定位"的级联结构——这就是论文的创新点。

## 5. 必学 API 总表（按 SRS 条目）

| SRS 条目 | 需要的能力 | Python API | C++ API |
|---|---|---|---|
| FR-COL-01 | ROI 裁剪（视图/拷贝） | 切片 + `.copy()` | `Mat(roi)` 是浅拷贝，`.clone()` 深拷贝 |
| FR-COL-04 | 色彩空间转换 | `cvtColor` | `cv::cvtColor` |
| FR-COL-05 | 掩膜 + 开闭运算 | `inRange`、`morphologyEx` | 同名 |
| FR-COL-06 | 有效像素占比 | `countNonZero` | `cv::countNonZero` |
| FR-COL-07 | 均值/标准差 + 环形平均 | `meanStdDev`、`np.sin/cos` | `cv::meanStdDev` + `std::sin/cos` |
| FR-COL-10 | ΔE（CIEDE2000） | 自己实现（或 `colour.delta_E`） | 自己实现（约 60 行） |
| FR-COL-13 | 中文标注绘制 | `putText`（中文需 PIL 或 Qt） | **板端用 Qt 绘制，不用 OpenCV 画字** |
| FR-ILL-03 | 过曝比例 | `inRange` + `countNonZero` | 同名 |
| FR-ILL-02 | CLAHE（仅显示帧） | `createCLAHE` | `cv::createCLAHE` |
| 形状量化 | 轮廓/凸包/凸缺陷 | `findContours`、`convexHull`、`convexityDefects` | 同名 |
| FR-CAL-02（P2） | 标定与去畸变 | `calibrateCamera`、`initUndistortRectifyMap`、`remap` | 同名 |

**注意**：`putText` 不支持中文。界面上的中文标注（"偏暗红（ΔE 3.2）"）应由 Qt 绘制，OpenCV 只负责算数据——这一点在板端实现时很容易踩坑。

## 6. 学习资源

### 首选：官方文档（最准确，且不会被旧 API 误导）

- OpenCV 4.x 官方教程总入口：<https://docs.opencv.org/4.x/d9/df8/tutorial_root.html>
- Python 版教程目录：<https://docs.opencv.org/4.x/d6/d00/tutorial_py_root.html>
- 重点章节：**Core operations**（Mat/ROI/内存）、**Image processing (imgproc)**（色彩空间、形态学、轮廓、直方图）、**Camera calibration**（P2 才看）
- 官方 `samples/` 目录里的例子可直接跑，比看博文可靠

### 中文补充

- OpenCV 中文社区：<https://www.opencv.org.cn/>（内容版本偏旧，但中文检索方便，适合查概念）
- 书：《OpenCV 4 快速入门》（冯振、郭延宁）——中文、C++ 为主、覆盖 imgproc 与轮廓，适合当第 2、3 周的配套读物；《学习 OpenCV 4》偏厚，当手册查

### 视频（B 站，搜关键词即可，不必追某个 UP 主）

- `OpenCV 4 C++ 教程` —— 偏工程，适合后期写板端代码时对照
- `OpenCV Python 入门` —— 适合第 1 周快速建立直觉
- `OpenCV 颜色识别 / 轮廓检测 实战` —— 第 2、3 周针对性看

> ⚠️ **旧版本陷阱**：B 站与 CSDN 上大量代码是 OpenCV 2/3 时代（`cv.CV_LOAD_IMAGE_COLOR`、`cv2.cv.*`、`cvFindContours` 的 C 接口）。看到这类写法直接跳过，以官方 4.x 文档为准。

### 实战型博客

- LearnOpenCV：<https://learnopencv.com/> —— 每篇一个完整可跑例子，颜色检测、轮廓分析、ΔE 都有
- PyImageSearch：<https://pyimagesearch.com/> —— 讲得细，适合零基础补概念

## 7. 不要学的内容（明确排除）

- 特征点匹配：SIFT / ORB / 单应性 —— 本项目相机固定，不需要
- 光流与目标跟踪：`calcOpticalFlow*`、`Tracker*` —— 用检测 + 状态机替代
- `dnn` 模块：模型跑在 RKNN 上，不用 OpenCV 推理
- `video` 模块（背景建模等）、`photo` 模块（HDR/去噪）
- OpenCV 的 GUI 高级控件 —— `imshow` 只用于调试，正式界面是 Qt

## 8. 学完后的自检清单

- [ ] 能解释 `img[y1:y2, x1:x2]` 与 `.copy()` 的区别，以及为什么这会影响 ROI 统计
- [ ] 能解释 8 位图 H 为什么是 0~179 而不是 0~360
- [ ] 能独立实现 CIE76 与 CIEDE2000，并用库对拍
- [ ] 能解释为什么平均色相不能直接取算术平均
- [ ] 能画出 3 种颜色的 ΔE 分布直方图，并据此定阈值
- [ ] 能用 `convexityDefects` 找到缺角并给出量化指标
- [ ] 能说明为什么 CLAHE 只能用于显示帧
