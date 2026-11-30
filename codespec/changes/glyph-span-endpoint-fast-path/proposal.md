# CHG-122 字形批量混合的零覆盖 / 满覆盖端点退化

| 字段 | 值 |
|:---|:---|
| 变更编号 | CHG-122 |
| 提出日期 | 2026-11-29 |
| 当前状态 | 已归档 |
| 关联需求 | 无 |
| 影响面 | `src/aurora/render/painter.cpp`（`Painter::blend_subpixel_span` 的 `blend_range`）、`tests/unit/utest_painter.cpp`（新增与逐像素基准的对照用例）。公共 API 与 `aurora_api.json` 无差异 |

## 动机

文本光栅的落笔全部经 `blend_subpixel_span`，逐像素做一次 gamma-correct source-over。`bench_render` 的
`grid_text_batched_spans`（288 段短串、2592 个字形）在 1920×1080 @1.0 约 1.3–2.5 ms（随机器状态浮动），
其中约 88% 落在该混合内核上（探针拆解：整批 1.42 ms，同批片段挪到画布外只留 shaping 与字形循环时 0.18 ms）。

字形位图的覆盖率分布高度两极化：零覆盖像素（字形包围盒里的空白）常占一半以上，满覆盖像素（笔画芯部）
又占墨水像素的可观比例。当前实现对这两类像素与中间覆盖度走完全相同的路径——3 次 `srgb_to_linear`
查表、3 次乘加、3 次 `linear_to_srgb` 量化查表。而这两个端点的结果有闭式：

- 覆盖率 0：混合结果恒等于目标像素本身（`linear_to_srgb ∘ srgb_to_linear` 对 8 位分量恒等），
  可观测的只有 A 通道被置 255；
- 覆盖率 255 且源不透明：结果即源色本身。

## 变更内容

1. `blend_range` 在源不透明（`cov == 1.0F`，即 `global_alpha_ == 1` 且源色 alpha 255）时，逐像素先判覆盖率字节：
   - 三通道全 0：直接跳过 RGB 写入；纯矩形裁剪路径（`skip_zero`）连 A 也不写（保持其原有「零覆盖不写」语义），
     圆角裁剪路径仍写 A = 255（与逐像素回退同口径）。
   - 三通道全 255：直接写源色与 A = 255。
   - 其余：走原混合表达式（`cov == 1` 下 `(cr / 255.0F) * cov` 与 `cr / 255.0F` 逐位相同）。
2. 源半透明（`cov != 1.0F`）完全保持原循环，一字未改。
3. 逐位不变依据：`linear_to_srgb(srgb_to_linear(v)) == v` 已对 0..255 穷举验证（0 失配）；满覆盖时
   `sr_lin × 1 + dst_lin × 0` 在浮点下精确等于 `sr_lin`，故量化结果就是源分量。

## 验收判据

1. 逐位一致：新增 `utest_painter` 用例，以逐像素 `blend_subpixel`（公共 API，单像素黄金）为独立基准，
   对 Gray / LCD 两种模式 × 不透明 / 半透明源 × 矩形裁剪 / 圆角裁剪 / 无裁剪，用含 0 / 255 / 中间值的覆盖率表
   整幅逐字节比对；既有 golden 与文本相关用例全绿。
2. 性能：同机同构建重跑 `bench_render`，`grid_text_batched_spans` / `grid_text_per_span_calls` /
   `text_cjk_12lines` 应有稳定下降，`tree_full_redraw` 不退化。
3. 门禁：`ctest --preset ninja-test` 全绿、`format-check`、改动 TU 的 `lint`；`aurora_api.json` 无差异。

## 回写落点

- `codespec/specification/03-layout-render.md` §8.1：补「字形批量混合的零覆盖 / 满覆盖端点退化」。
- `codespec/ARCHITECTURE.md` §10.5：补「覆盖度端点的闭式结果不得走完整伽马混合」一条。

## 实施记录

已归档。落地内容与实测：

- `blend_range` 在 `cov == 1.0F` 时新增端点分支：三通道全 0 跳过 RGB（`skip_zero` 为真时连 A 也不写，否则写 A = 255，与逐像素回退同口径）；三通道全 255 直接覆写源色与 A = 255。其余覆盖度与 `cov != 1` 的半透明源完全走原循环。
- 探针拆解（库外程序）：288 段短串整批 1.42 ms，把同一批片段挪到画布外（只留 shaping 与字形循环）0.18 ms，其余 88% 在该混合内核上；单段 n=8 的跨度约 5.4 ns/px。
- 同机同构建交错 A/B（两套二进制各跑三次取最小值；Release，MinGW GCC）：

| 场景 | 1280x720@1.0 | 1920x1080@1.0 | 2560x1440@1.0 |
|:---|:---|:---|:---|
| `grid_text_batched_spans` | 0.942 → 0.703 ms | 1.248 → 0.962 ms | 1.255 → 0.968 ms |
| `grid_text_per_span_calls` | 0.996 → 0.761 ms | 1.288 → 1.028 ms | 1.314 → 1.032 ms |
| `text_cjk_12lines` | 0.473 → 0.341 ms | 0.460 → 0.371 ms | 0.481 → 0.340 ms |
| `tree_full_redraw`（文字占比小） | 1.020 → 0.908 ms | 1.100 → 1.142 ms | 1.269 → 1.343 ms |
| `rounded_clip_fill`（未改路径，对照） | 0.126 → 0.130 ms | 0.267 → 0.271 ms | 0.477 → 0.477 ms |

- `tree_full_redraw` 的同码三次读数本身散布在 1.10–1.68 ms（机器频率漂移），1080p / 1440p 的差值落在该散布内，按噪声处理；未改路径的 `rounded_clip_fill` 三档差值 ≤ 0.004 ms 可作噪声标尺。
- 门禁：`ctest --preset ninja-test` 489/489 全绿（含 golden 与全部 `check_*`）；`format-check` 1379/1379 合规、0 差异；`src/aurora/render/painter.cpp` 与 `tests/unit/utest_painter.cpp` clang-tidy 0 告警；`aurora_api.json` 无差异。
- 新增用例 `utest_painter.blend_subpixel_span_endpoints_match_per_pixel_reference`：Gray / LCD × 全局透明度 1 / 0.5 × 无裁剪 / 矩形裁剪 / 圆角裁剪，覆盖率表混入 0、255 与多种中间值，与逐像素 `blend_subpixel` 整幅逐字节比对。首版误把「源色半透明」也当作可比基准，探针显示 `blend_subpixel` 按子像素文字口径不读源色 alpha（既有行为），故改用 `set_alpha` 覆盖非 1 权重。
