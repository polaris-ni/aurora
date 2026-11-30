# CHG-125 渐变过渡带收缩到 AA 支持区间

| 字段 | 值 |
|:---|:---|
| 变更编号 | CHG-125 |
| 提出日期 | 2026-11-29 |
| 当前状态 | 已归档 |
| 关联需求 | 无 |
| 影响面 | `src/aurora/render/painter.cpp`（`draw_linear_gradient` / `draw_radial_gradient` 的左右过渡区迭代域）、`tools/bench/bench_render.cpp`（新增两个大圆角裁剪渐变场景）、`tests/unit/utest_painter.cpp`（新增渐变 + 圆角裁剪对照用例）。公共 API 与 `aurora_api.json` 无差异 |

## 动机

线性 / 径向渐变的「圆角裁剪感知」路径把每行分成「全覆写中段 + 左右逐像素过渡带」。过渡带的迭代域是
`[x0, safe_x0)` 与 `[safe_x1, x1)`，其中 `x0`/`x1` 已被 `shrink_to_clips` 收缩到裁剪矩形，但圆角裁剪的每行全覆写界
（`safe_x0`/`safe_x1`）在大半径下会比裁剪矩形内缩上百列。SDF 羽化只有 1 像素宽，过渡带里绝大多数列的 coverage
为 0，逐像素 `set_pixel` 做完判界、裁剪栈遍历、SDF 开方后才早退——半径越大浪费越大。

上一轮把同一收缩落到 `fill_rect` 后，渐变路径仍是原口径：全屏渐变 + 胶囊形（r = 半高）裁剪、或渐变面积远大于
圆形/胶囊裁剪（光晕裁成圆形卡片）时，每行有数百列被扫空。`bench_render` 原先没有「渐变 + 大圆角裁剪」场景，
这个形态此前未被度量。

## 变更内容

1. `draw_linear_gradient` 与 `draw_radial_gradient` 的左右过渡区迭代域收缩到与「coverage > 0 支持区间」的交集：
   支持区间由既有的 `rounded_full_x_range(cr, y, +0.5F)` 逐圆角裁剪取交（`t = 0.5` 即 `d < 0.5` 的列），再各外扩
   1 像素兜住解析界与逐像素 SDF 的最后一位取整差。区间外任一裁剪的 coverage 已为 0，乘积必为 0，`set_pixel`
   也必然早退不写任何字节，故只扫支持区间逐位不变。
2. 两处过渡带的逐像素几何/采样表达式、写入口径与全覆写区逻辑完全不动，仅改循环上下界。
3. `bench_render` 新增 `linear_gradient_pill_clip` / `radial_gradient_pill_clip`：整屏渐变 + 半径 = 半高的
   胶囊裁剪（每行都带较宽的过渡带），把该形态纳入常驻指标。

## 验收判据

1. 逐位一致：新增 `utest_painter.gradient_rounded_clip_matches_per_pixel_coverage`，对「线性（水平 / 竖直）+
   径向」×「正胶囊 / 非整数锚点普通圆角」以逐像素 `blend_pixel` 基准整幅比对；故意把支持区间阈值改成
   `0.0F`（缩得过窄）时该用例必须转红。既有 golden 全部不变。
2. 性能：同机同构建交错 A/B，两个新场景在大半径形态下应下降，其余既有场景（含未改路径）不退化。
3. 门禁：`ctest --preset ninja-test` 全绿、`format-check`、改动 TU 的 `lint`；`aurora_api.json` 无差异。

## 回写落点

- `codespec/specification/03-layout-render.md` §8.1：渐变段补「过渡带收缩到 AA 支持区间」。
- `codespec/ARCHITECTURE.md` §10.5：把「逐像素回退段的迭代域必须先收缩到 coverage > 0 的支持区间」扩写为覆盖
  填充与渐变。

## 实施记录

已归档。落地内容与实测：

- 两处渐变的左右过渡带上下界改为与支持区间求交；支持区间 = 逐圆角裁剪 `rounded_full_x_range(…, 0.5F)` 的交集，
  再外扩 1 像素。像素写出口径与全覆写区逻辑未变。
- 同机同构建交错 A/B（各跑三次取最小值；Release，MinGW GCC），`bench_render` 新场景（整屏 5 色标渐变 +
  半径 = 半高的胶囊裁剪）：

| 场景 | 1280x720@1.0 | 1920x1080@1.0 | 2560x1440@1.0 |
|:---|:---|:---|:---|
| `linear_gradient_pill_clip` | 8.84 → 6.74 ms | 18.08 → 14.44 ms | 33.03 → 25.00 ms |
| `radial_gradient_pill_clip` | 9.38 → 8.02 ms | 21.61 → 18.08 ms | 38.59 → 31.02 ms |

- 既有场景（同一交错 A/B）在噪声内：`linear_gradient_full` 1.31–1.35 → 1.33–1.36 ms、`radial_gradient_multistop`
  2.24–2.65 → 2.25–2.30 ms、`rounded_clip_fill` 0.27–0.30 → 0.28–0.29 ms、`tree_full_redraw` 0.97–1.02 →
  0.91–0.99 ms、`fill_alpha_full` / `text_cjk_12lines` 无方向性变化。
- 库外探针（同进程、多次取最小值，普通填充作噪声标尺 0.19–0.21 ms）：800×480 胶囊 r=240 线性 3.29–3.32 →
  2.56 ms（约 -22%）、径向 3.93 → 3.12 ms（约 -21%）；1920×1080 单圆角 r=500 线性 17.0–17.5 → 13.5–13.8 ms
  （约 -21%）、径向 16.3–16.5 → 14.2–14.6 ms（约 -12%）；r=32 小圆角 2.90–2.92 → 2.90–2.91 ms（过渡带本只有
  1–2 列，无可省）。
- 门禁：`ctest --preset ninja-test` 全绿（含 golden 与全部 `check_*`）；`format-check` 0 差异；改动 TU 与用例
  clang-tidy 0 告警；`aurora_api.json` 无差异。
