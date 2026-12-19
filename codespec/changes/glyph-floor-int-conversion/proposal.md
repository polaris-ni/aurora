# CHG-137 字形落点取整去掉 libm floor

| 字段 | 值 |
|:---|:---|
| 变更编号 | CHG-137 |
| 提出日期 | 2026-11-29 |
| 当前状态 | 已归档 |
| 关联需求 | 无 |
| 影响面 | `src/aurora/render/font_engine.cpp`（`emit_glyphs_with_context` 的字形落点）。公共 API 与 `aurora_api.json` 无差异 |
| 前置 | CHG-136（逐像素 alpha 取整与几何边界取整去掉 libm） |

## 动机

文本排版每字形要算两次落点：`pen_x + sg.x_off` 与 `pen_y + sg.y_off`，各调用一次 `std::floor`。基线构建（SSE2）下 `std::floor(float)` 是外部 libm 调用。字形落点被行盒、画布与字形位图偏移共同夹在有限范围内（远小于 2^23），整数换算在该范围内与 `std::floor` 逐值相同。

## 变更内容

1. `font_engine.cpp` 新增 `floor_px`（向零截断后按差值补一，与 `painter.cpp` 的 `floor_to_int` 同一口径）。
2. `emit_glyphs_with_context` 的两处落点 `static_cast<int>(std::floor(pen_x + sg.x_off))` / `(pen_y + sg.y_off)` 改用 `floor_px`。
3. 其余排版、推进与写出口径不动。

## 验收判据

1. 逐位一致：全部 golden 不变；`utest_font_engine` 与文本相关用例全绿。
2. 性能：同机同构建交错 A/B，文本场景下降（幅度预期为个位数百分比，受频率漂移影响）。
3. 门禁：`ctest --preset ninja-test` 全绿、`format-check`、改动 TU 的 `lint`；`aurora_api.json` 无差异。

## 回写落点

- `codespec/specification/03-layout-render.md` §8.1：在「逐像素 alpha 取整不得调用 libm」段落补字形落点一句。
- `codespec/ARCHITECTURE.md` §10.5：在同一约束条目补字形落点与实测。

## 实施记录

已归档。落地内容与实测：

- 两处字形落点改 `floor_px`。
- 同机同构建交错 A/B（各跑三次取最小值；Release，MinGW GCC，`simd_level=2`）：

| 场景 | 1280×720@1.0 | 1920×1080@1.0 | 1920×1080@1.5 | 2560×1440@1.0 |
|:---|:---|:---|:---|:---|
| `text_cjk_12lines` | 0.29 → 0.28 ms | 0.31 → 0.27 ms | 0.62 → 0.59 ms | 0.29 → 0.28 ms |
| `grid_text_batched_spans` | 0.56 → 0.58 ms | 0.82 → 0.81 ms | 1.47 → 1.42 ms | 0.84 → 0.80 ms |
| `grid_text_per_span_calls` | 0.63 → 0.62 ms | 0.88 → 0.84 ms | 1.51 → 1.49 ms | 0.89 → 0.86 ms |

- 整体在 1%～5% 量级；1920×1080 的 `text_cjk_12lines` 达 -11%（含频率波动）。文本由字形位图的 gamma 混合主导，
  落点取整是其中的固定项，故本轮收益小于渲染原语轮次。
- 门禁：`ctest --preset ninja-test` 489/489 全绿（含 golden 与全部 `check_*`）；`format-check` 0 差异；
  改动 TU clang-tidy 0 告警；`aurora_api.json` 无差异。
