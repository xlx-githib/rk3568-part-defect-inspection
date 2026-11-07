# 模型目录

模型文件（`*.rknn`、`*.onnx`）体积较大，默认不入库（见 `.gitignore`）。
需要版本管理时用 Git LFS，或只提交模型版本信息文件。

## 约定

```
models/
  v1/
    best.rknn          # 板端模型
    model_meta.json    # 版本、输入尺寸、类别表、量化方式、验证指标
```

`model_meta.json` 建议字段：

```json
{
  "version": "v1",
  "input_size": 640,
  "classes": ["OK", "SHAPE_DEFECT", "STAIN", "WRONG_PART"],
  "quantization": "asymmetric_int8",
  "dataset": { "train": 0, "val": 0 },
  "metrics": { "recall": {}, "false_positive_rate": 0 },
  "converted_at": "2026-MM-DD"
}
```

## 类别表（与 SRS 表4 一致）

| ID | 模型标识 | 界面标签 |
|---|---|---|
| 0 | OK | 合格 |
| 1 | SHAPE_DEFECT | 形状缺损 |
| 2 | STAIN | 表面污渍 |
| 3 | WRONG_PART | 错件 |

「待复检」不属于模型类别，由业务层判定规则派生。
