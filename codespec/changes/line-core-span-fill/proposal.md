# CHG-132 宽描边内区按行解析求区间

| 字段 | 值 |
|:---|:---|
| 变更编号 | CHG-132 |
| 提出日期 | 2026-11-29 |
| 当前状态 | 已归档 |
| 关联需求 | 无 |
| 影响面 | `src/aurora/render/painter.cpp`（`Painter::draw_line` 行循环）。公共 API 与 `aurora_api.json` 无差异 |
| 前置 | CHG-117（宽描边按行解析羽化带包络）、CHG-131（字形整块混合） |

## 动机

`draw_line` 已按行把迭代收窄到胶囊 x 包络，但包络内所有列仍逐像素求投影与距离，内区（coverage 恒为 1）的像素也要各付一次除法、乘加与分支。库外探针（1920×1080 两条对角斜线）：4 dp 0.35 ms、24 dp 0.58 ms、100 dp 1.30 ms——成本随宽度线性增长，说明内区逐像素分类是主要开销；而内区在每行上本就是一个连续区间。

## 变更内容

1. 内区半径 ≥ 3 像素（`r_core >= 3`）时，用同一 `capsule_row_span` 以 `0.98 × r_core` 求核包络，两端再各收 1 列，得到内区区间并 `fill_opaque_row` 整段覆写。
   - 区间是「coverage 恒为 1」像素的严格子集：余量为 2% 半径（零点几像素）加 1 列，区间内像素真实距离至少比 `r_core` 小 1 像素以上。
   - 核包络无交（或不足 1 列）的行，两侧羽化带合并为整行，不得整行跳过（首版曾因此丢行，由既有逐像素基准用例转红）。
2. 带内像素（区间左右各约 1～2 列）仍逐字使用精确除法、`saturate(hw + 0.5 − dist)` 与 `lround` 量化。
3. 窄线（`r_core < 3`）保留原逐像素分类与 run 批量；集合判定改用乘倒数 `proj × (1/len²)` 分类（带宽内仍用精确除法），省掉每列一次除法。

## 验收判据

1. 逐位一致：`utest_painter.draw_line_row_span_matches_per_pixel_reference`（含斜向、近水平 / 近垂直、零长、半透明色、scale 1.5、透明底）与全部 golden 不变。
2. 性能：同机同构建交错 A/B，宽线场景下降、窄线与非线条场景不退化。
3. 门禁：`ctest --preset ninja-test` 全绿、`format-check`、改动 TU 的 `lint`；`aurora_api.json` 无差异。

## 回写落点

- `codespec/specification/03-layout-render.md` §8.1：补「宽线内区解析区间 + 保守余量 + 倒数仅用于分类」。
- `codespec/ARCHITECTURE.md` §10.5：新增「宽线内区必须按行解析求区间」约束与实测。

## 实施记录

已归档。落地内容与实测：

- 内区整段覆写 + 两侧羽化带；窄线走原路径。
- 同机同构建交错 A/B（各跑三次取最小值；Release，MinGW GCC）：

| 场景 | 1280×720@1.0 | 1920×1080@1.0 | 2560×1440@1.0 |
|:---|:---|:---|:---|
| `stroke_wide_slanted` | 0.39 → 0.27 ms | 0.58 → 0.40 ms | 0.76 → 0.55 ms |
| `fill_alpha_full`（对照） | 0.27 → 0.29 ms | 0.59 → 0.61 ms | 1.12 → 1.09 ms |
| `linear_gradient_full`（对照） | 0.56 → 0.58 ms | 1.25 → 1.27 ms | 2.27 → 2.28 ms |
| `tree_full_redraw`（对照） | 0.78 → 0.74 ms | 0.88 → 0.83 ms | 1.03 → 1.05 ms |
| `hit_test_x1000`（对照） | 0.56 → 0.57 ms | 0.56 → 0.55 ms | 0.59 → 0.56 ms |

- 库外探针（同进程、两条 1920×1080 对角斜线）：24 dp 0.58 → 0.42 ms、100 dp 1.30 → 0.52 ms、
  4 dp 0.35 → 0.36 ms（窄线走原路径，噪声内）。
- 门禁：`ctest --preset ninja-test` 489/489 全绿（含 golden 与全部 `check_*`）；`format-check` 0 差异；
  改动 TU clang-tidy 0 告警；`aurora_api.json` 无差异。
