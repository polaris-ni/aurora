# CHG-130 径向渐变的饱和平台整段常色写入

| 字段 | 值 |
|:---|:---|
| 变更编号 | CHG-130 |
| 提出日期 | 2026-11-29 |
| 当前状态 | 已归档 |
| 关联需求 | 无 |
| 影响面 | `src/aurora/render/painter.cpp`（`draw_radial_gradient` 分段路径的非内部点处理）、`tests/unit/utest_painter.cpp`（新增相切行几何）。公共 API 与 `aurora_api.json` 无差异 |
| 前置 | CHG-124（径向分段按段复用扫描线内核）、CHG-129（线性批量组加宽） |

## 动机

多色标径向的全覆写区只把 `t` 严格在 `(0,1)` 内的连续 run 交给扫描线内核，`t >= 1` 的钳位平台仍走逐像素 `span.sample` + `write_opaque_pixel`。平台颜色恒为尾色（`sample` 在 `t >= 1` 时早退），故这段逐像素工作没有语义贡献。库外探针（全屏 1920×1080、五色标）：半径 1（整屏饱和）3.55 ms，半径半宽（约 18% 像素饱和）2.03 ms，而半径放大到无饱和时 1.65 ms——饱和区占了约 0.38 ms。

## 变更内容

1. `fill_half` 的 `!interior` 分支：`span_batch` 成立且 `t >= 1` 时改为整段常色写入（尾色 + `A = 255`，与 `sample` 的早退和 `write_opaque_pixel` 的 `a == 255` 分支同一字节口径）。
2. `t` 在该半边关于 x 单调，故平台只可能是：增序半边的后缀（直接写到 `xb`）；降序半边的前缀（解析估计边界 `|x − cx| = sqrt(r² − py²)`，再用与主循环逐字相同的 float 谓词前后收敛）。
3. `t <= 0` 的另一侧平台在径向只发生在单个圆心列（`dist == 0`），保持逐像素，不引入额外分支。

## 验收判据

1. 逐位一致：`utest_painter.radial_gradient_span_batch_matches_per_pixel_fallback`（批量对 `set_alpha(0.999999)` 的逐像素回退）逐字节相同，新增「整数半径与圆心、py == r 的相切行」几何；既有 golden 全部不变。
2. 性能：同机同构建交错 A/B，`radial_gradient_multistop` 下降，其余场景不退化。
3. 门禁：`ctest --preset ninja-test` 全绿、`format-check`、改动 TU 的 `lint`；`aurora_api.json` 无差异。

## 回写落点

- `codespec/specification/03-layout-render.md` §8.1：补「径向 `t >= 1` 平台整段常色写入 + 边界解析定位」。
- `codespec/ARCHITECTURE.md` §10.5：把「饱和点逐像素处理」改为「饱和平台须整段常色写入」，并给出实测。

## 实施记录

已归档。落地内容与实测：

- 饱和平台改为常色整段写入；降序半边用 `r² − py²` 给出边界估计，再由同一谓词收敛（相切行 `radicand == 0` 时整行常色）。
- 同机同构建交错 A/B（各跑三次取最小值；Release，MinGW GCC）：

| 场景 | 1280x720@1.0 | 1920x1080@1.0 | 2560x1440@1.0 |
|:---|:---|:---|:---|
| `radial_gradient_multistop` | 0.93 → 0.83 ms | 1.86 → 1.71 ms | 3.23 → 2.89 ms |

- 库外探针（同进程隔离几何）：全屏 1920×1080 五色标、半径 1 → 3.55 → 0.21 ms；半径半宽 2.03 → 1.72 ms；
  无饱和半径 1.65 → 1.60 ms（噪声内）。
- 对照在噪声内：`radial_gradient_pill_clip`（饱和角被胶囊裁掉）、`linear_gradient_pill_clip`、
  `linear_gradient_full`、`radial_gradient_full`、`tree_full_redraw`。
- 门禁：`ctest --preset ninja-test` 489/489 全绿（含 golden 与全部 `check_*`）；`format-check` 0 差异；改动 TU
  clang-tidy 0 告警；`aurora_api.json` 无差异。
