# CHG-121 圆角裁剪下的不透明填充整段覆写，不再走多余的伽马往返

| 字段 | 值 |
|:---|:---|
| 变更编号 | CHG-121 |
| 提出日期 | 2026-11-29 |
| 当前状态 | 已归档 |
| 关联需求 | 无 |
| 影响面 | `src/aurora/render/painter.cpp`（`Painter::fill_rect_slow_path` 行内全覆写段）。公共 API 与 `aurora_api.json` 无差异 |

## 动机

`bench_render` 的 `rounded_clip_fill`（整屏圆角裁剪 + 不透明底色填充）在 1920×1080 @ scale 1.0 为 1.735 ms，而同样面积的**无裁剪**不透明填充 `fill_opaque_full` 只要 0.263 ms，半透明整屏填充 `fill_alpha_full` 为 1.162 ms。圆角裁剪把 `fill_rect` 整体推入慢路径（`fill_rect_slow_path`），该路径对每行「coverage 恒为 1」的中间段统一调用 `blend_linear_region`——即使源色不透明（`fa == 1.0`、`finv == 0.0`）。

此时每像素做的是 `linear_to_srgb(srgb_to_linear(src) × 1 + srgb_to_linear(dst) × 0)`，即一次 sRGB 解码 + 一次 12 位量化编码，纯属空转。圆角卡片 / 圆角按钮背景在真实界面里几乎每帧都有，这笔开销直接落在整帧绘制里。

## 变更内容

1. `Painter::fill_rect_slow_path` 的行内全覆写段：当 `fa == 1.0F`（即 `c.a == 255` 且 `global_alpha_ == 1.0`）时，改走既有的 `fill_opaque_row` 整段覆写，跳过该段每像素的 `blend_linear_region` 伽马往返；其余情况（半透明、全局透明度 < 1）保持原调用不变。
2. 圆弧过渡列仍走 `set_pixel`，其结果不受影响。
3. 逐位不变依据：`fa == 1.0` 时 `blend_linear_region` 的输出为 `linear_to_srgb(srgb_to_linear(v))`；对 8 位分量穷举 0..255 验证该往返恒等（0 处不等），故与 `set_pixel` 在 `c.a == 255`、`coverage == 1` 分支的直接覆写逐值相同。

## 验收判据

1. 逐位一致：既有 `utest_painter.rounded_fill_row_fast_path_matches_per_pixel_coverage` 以逐像素「基准」独立复算整幅逐字节比对，继续 0 差异；全部 golden 不变。
2. 性能：同机同构建重跑 `bench_render`，`rounded_clip_fill` 应接近 `fill_opaque_full` 量级；其余场景不退化。
3. 门禁：`ctest --preset ninja-test` 全绿、`format-check`、改动 TU 的 `lint`；`aurora_api.json` 无差异。

## 回写落点

- `codespec/specification/03-layout-render.md` §8.1：补「圆角裁剪下的不透明全覆写段直接整段写入，不做伽马往返」。
- `codespec/ARCHITECTURE.md` §10.5：补「源不透明且覆盖度为 1 时，混合必须退化为覆写」一条。

## 实施记录

已归档。落地内容与实测：

- `Painter::fill_rect_slow_path` 的行内全覆写段增加 `fa == 1.0F` 分支，改调既有匿名命名空间助手 `fill_opaque_row`（与 `set_pixel` 的 `a == 255` 分支同一条直写路径）；半透明与全局透明度 < 1 的调用一字未改，圆弧过渡列的 `set_pixel` 也未改。
- 开发期探针（库外程序，`init_gamma_tables` 后穷举 0..255）确认 `linear_to_srgb(srgb_to_linear(v))` 恒等，失配 0/256，故改写与旧输出逐字节相同。
- 同机同构建 A/B（两套二进制各跑三次，取最小值，交错执行；Release，MinGW GCC）：

| 场景 | 1280x720@1.0 | 1920x1080@1.0 | 2560x1440@1.0 |
|:---|:---|:---|:---|
| `rounded_clip_fill` | 0.380 → 0.131 ms | 0.814 → 0.271 ms | 1.437 → 0.507 ms |
| `tree_full_redraw` | 1.085 → 0.964 ms | 1.331 → 1.105 ms | 1.363 → 1.383 ms |
| `fill_opaque_full`（未改路径，对照） | 0.086 → 0.085 ms | 0.183 → 0.188 ms | 0.360 → 0.381 ms |
| `fill_alpha_full`（未改路径，对照） | 0.281 → 0.269 ms | 0.633 → 0.598 ms | 1.151 → 1.208 ms |

- 门禁：`ctest --preset ninja-test` 489/489 全绿（含 golden 与全部 `check_*`）；`format-check` 1379/1379 合规、0 差异；`src/aurora/render/painter.cpp` clang-tidy 0 告警；`aurora_api.json` 无差异。
- 逐位一致由既有 `utest_painter.rounded_fill_row_fast_path_matches_per_pixel_coverage`（圆角裁剪 + 逐像素基准复算，四种形态整幅比对）继续钉住，未新增用例。
