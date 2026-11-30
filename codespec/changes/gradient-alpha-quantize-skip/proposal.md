# CHG-127 渐变内区在全局透明度为 1 时跳过每像素 alpha 量化

| 字段 | 值 |
|:---|:---|
| 变更编号 | CHG-127 |
| 提出日期 | 2026-11-29 |
| 当前状态 | 已归档 |
| 关联需求 | 无 |
| 影响面 | `src/aurora/render/painter.cpp`（`draw_linear_gradient` 的三处逐像素写入、`draw_radial_gradient` 的 `write_opaque_pixel`）、`tests/unit/utest_painter.cpp`（新增 alpha 口径对照用例）。公共 API 与 `aurora_api.json` 无差异 |

## 动机

线性 / 径向渐变的内区逐像素写入在每次落笔前都调用 `detail::quantize_global_alpha(c.a, global_alpha_)`，其内部是 `std::lround(double)`——在基线构建（SSE2，无内建指令）下落到 libm 调用。绝大多数界面绘制的 `global_alpha` 恰为 1，此时该函数对任意 8 位 alpha 恒等（`lround(a × 1.0) == a` 且不越界），这次调用与随后的 `>= 255` 分支都是纯开销。

整屏渐变 + 胶囊裁剪（`linear_gradient_pill_clip`）在 1920×1080 约 14 ms，逐像素约 4–5 ns 花在这条没有语义贡献的调用上。

## 变更内容

1. `draw_linear_gradient`：循环前算出 `ga_is_one = (global_alpha_ == 1.0)`，新增局部 `quantize_or_identity`——成立时直接返回 `c.a`，否则仍调用唯一口径函数。三处逐像素写入（常数色整段、`sample_gradient` 回退、分段推进）统一走它。
2. `draw_radial_gradient`：`write_opaque_pixel` 同样按 `ga_is_one` 分流。
3. 两者的混合表达式、分支次序、遍历域与写入字节均不变。

## 验收判据

1. 逐位一致：新增 `utest_painter.linear_gradient_unit_alpha_matches_quantized_path`——同一几何在 `set_alpha(1.0)` 与 `set_alpha(0.999999)`（量化后 alpha 仍为原值）下的缓冲必须逐字节相同，覆盖分段 / `sample_gradient` 回退 / 圆角裁剪三种路径。
2. 性能：同机同构建交错 A/B，`linear_gradient_pill_clip` 与 `radial_gradient_multistop` 应下降，其余场景不退化。
3. 门禁：`ctest --preset ninja-test` 全绿、`format-check`、改动 TU 的 `lint`；`aurora_api.json` 无差异。

## 回写落点

- `codespec/specification/03-layout-render.md` §8.1：渐变段补「全局透明度为 1 时 alpha 量化走恒等」。
- `codespec/ARCHITECTURE.md` §10.5：补一条「全局透明度的整数化不得在内层循环逐像素走 lround」。

## 实施记录

已归档。落地内容与实测：

- 新增 `ga_is_one` 分流与 `quantize_or_identity` 助手；`global_alpha_ == 1.0` 时返回 `c.a`
  （`quantize_global_alpha(a, 1.0) == a` 对 0..255 穷举成立），其余取值保持原调用。
- 同机同构建交错 A/B（各跑三次取最小值；Release，MinGW GCC）：

| 场景 | 1280x720@1.0 | 1920x1080@1.0 | 2560x1440@1.0 |
|:---|:---|:---|:---|
| `linear_gradient_pill_clip` | 6.03 → 3.40 ms | 13.51 → 7.66 ms | 23.62 → 13.49 ms |
| `radial_gradient_multistop` | 1.01 → 0.90 ms | 2.13 → 1.90 ms | 3.67 → 3.22 ms |

- 其余场景在噪声内：`radial_gradient_pill_clip` 1.78 → 1.78 ms、`radial_gradient_full`、`linear_gradient_full`、
  `tree_full_redraw`、`fill_alpha_full` 无方向性变化。
- 用例：`utest_painter.linear_gradient_unit_alpha_matches_quantized_path` 以 `set_alpha(1.0)` 与
  `set_alpha(0.999999)` 两条口径逐字节比对（多色标单调分段 / 首标晚于 0 的回退 / 圆角裁剪各一组）。
- 门禁：`ctest --preset ninja-test` 489/489 全绿（含 golden 与全部 `check_*`）；`format-check` 0 差异；改动 TU
  与用例 clang-tidy 0 告警；`aurora_api.json` 无差异。
