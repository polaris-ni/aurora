# CHG-126 径向渐变的全覆写区在圆角裁剪下也复用扫描线内核

| 字段 | 值 |
|:---|:---|
| 变更编号 | CHG-126 |
| 提出日期 | 2026-11-29 |
| 当前状态 | 已归档 |
| 关联需求 | 无 |
| 影响面 | `src/aurora/render/painter.cpp`（`draw_radial_gradient` 的 `span_batch` 守卫）、`tests/unit/utest_painter.cpp`（批处理 / 逐像素对照补圆角裁剪几何）。公共 API 与 `aurora_api.json` 无差异 |

## 动机

`draw_radial_gradient` 的「按段复用扫描线内核」守卫要求 `grad_rounded_count == 0`（无圆角裁剪），因此圆角裁剪下的径向渐变（圆形光晕、圆角卡片上的径向底色）即便落在每行全覆写中段，也退回逐像素 `sqrt` + 采样。

但全覆写中段 `[safe_x0, safe_x1)` 按定义是「各圆角裁剪全覆写范围的交集」，其上 coverage 恒为 1；守卫里的另两个条件（全不透明色、全局透明度 1）已保证写出口径是「源色 + A=255 覆写」。因此内核直写与逐像素写出口径本就逐位相同，`grad_rounded_count == 0` 这条限制并无正确性依据。

上一轮为「整屏渐变 + 胶囊裁剪」新增的常驻场景显示：`radial_gradient_pill_clip` 在 1920×1080@1.0 仍要 18.08 ms，而同样色标数的 `radial_gradient_multistop`（无裁剪，走内核）只要 2.3 ms——差距几乎全部来自这段逐像素回退。

## 变更内容

1. `span_batch` 守卫去掉 `grad_rounded_count == 0`，保留 `radial_segmented`、`global_alpha_ == 1.0`、全部色标 `a == 255` 三个条件；注释改为说明「全覆写区在圆角裁剪下按定义 coverage 恒为 1」。
2. 内核调用点、run 终点发现、左右分段与非内部点前缀逻辑完全不动。

## 验收判据

1. 逐位一致：`utest_painter.radial_gradient_span_batch_matches_per_pixel_fallback` 扩展为「无裁剪 / 圆角裁剪」两组，圆角裁剪下批处理（`alpha = 1`）与逐像素回退（`alpha = 0.999999`，量化后仍 255）必须逐字节相同。
2. 性能：同机同构建交错 A/B，`radial_gradient_pill_clip` 应大幅下降，`radial_gradient_multistop` / `linear_*` / `tree_full_redraw` 不退化。
3. 门禁：`ctest --preset ninja-test` 全绿、`format-check`、改动 TU 的 `lint`；`aurora_api.json` 无差异。

## 回写落点

- `codespec/specification/03-layout-render.md` §8.1：径向渐变段补「全覆写区不论有无圆角裁剪都按段复用扫描线内核」。
- `codespec/ARCHITECTURE.md` §10.5：补一条「批量内核的启用条件只应由写出口径决定，不得以『无圆角裁剪』代替『coverage 恒为 1』」。

## 实施记录

已归档。落地内容与实测：

- `span_batch` 去掉 `grad_rounded_count == 0`，保留 `radial_segmented`、`global_alpha_ == 1.0`、全色标 `a == 255`；
  run 终点发现、左右分段、饱和端点前缀与内核调用点未变。
- 同机同构建交错 A/B（各跑三次取最小值；Release，MinGW GCC），`radial_gradient_pill_clip`（整屏 5 色标径向 +
  半径 = 半高的胶囊裁剪）：

| 场景 | 1280x720@1.0 | 1920x1080@1.0 | 2560x1440@1.0 |
|:---|:---|:---|:---|
| `radial_gradient_pill_clip` | 7.72 → 0.92 ms | 18.90 → 1.85 ms | 31.91 → 3.08 ms |

- 对照在噪声内：`radial_gradient_multistop` 2.22–2.35 → 2.22–2.26 ms、`linear_gradient_pill_clip` 14.2–15.3 →
  14.0–14.5 ms、`fill_alpha_full` 0.635–0.649 → 0.646–0.670 ms、`tree_full_redraw` 0.92–1.01 → 0.91–0.92 ms。
- 用例：`utest_painter.radial_gradient_span_batch_matches_per_pixel_fallback` 扩为「无裁剪 / 圆角裁剪」两组，
  批处理（`alpha = 1`）与逐像素回退（`alpha = 0.999999`，量化后仍 255）逐字节相同。
- 门禁：`ctest --preset ninja-test` 489/489 全绿（含 golden 与全部 `check_*`）；`format-check` 0 差异；改动 TU
  与用例 clang-tidy 0 告警；`aurora_api.json` 无差异。
