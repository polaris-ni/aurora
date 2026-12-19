# CHG-136 逐像素 alpha 取整与线宽包络取整去掉 libm 调用

| 字段 | 值 |
|:---|:---|
| 变更编号 | CHG-136 |
| 提出日期 | 2026-11-29 |
| 当前状态 | 已归档 |
| 关联需求 | 无 |
| 影响面 | `include/aurora/render/detail/gamma_lut.h`（新增 `round_half_up` 重载，`quantize_global_alpha` 改用）、`src/aurora/render/painter.cpp`（`draw_line` 逐行包络的 4 处 `std::floor` / `std::ceil`、4 处 AA 覆盖率 alpha 取整）。公共 API 与 `aurora_api.json` 无差异 |
| 前置 | CHG-121（一般仿射预计算）、CHG-135（仿射落点取整改整数换算） |

## 动机

基线构建（SSE2，无 SSE4.1 的 `roundss`）下 `std::lround` / `std::floor` / `std::ceil` 都不被内联，落到外部 libm 符号。它们出现在三类热点：

1. `quantize_global_alpha`：`set_pixel` 的每像素必经，即使全局透明度为 1 也调用一次 `lround`；
2. AA 边缘带的覆盖率 alpha 取整（`draw_line` 的带宽、圆角填充、圆、椭圆弧）；
3. `draw_line` 的逐行包络收拢（每行 4 次 `floor` / `ceil`）。

## 变更内容

1. `gamma_lut.h` 新增 `detail::round_half_up(float)` / `(double)`：`static_cast<int>(x + 0.5)`，调用侧保证 `x ∈ [0, 255]`。该量级下 `0.5` 恰是 ulp 的整数倍，`x + 0.5` 精确可表示，截断即四舍五入，与非负域 `std::lround` 逐值相同。
2. `quantize_global_alpha` 改用 `round_half_up`（double 重载）。
3. `painter.cpp` 四处 AA 覆盖率 alpha 取整改用 `detail::round_half_up(float)`（保留 float 乘积，避免改精度）。
4. `draw_line` 逐行包络的 `std::floor(std::clamp(...)) - 1`、`std::ceil(std::clamp(...)) + 2`、核心段 `ceil(...) + 1` / `floor(...) - 1` 改用既有的 `floor_to_int` / `ceil_to_int`（`|x| < 2^23` 内与 `std::floor` / `std::ceil` 逐值等价）。
5. clang-tidy 的 `bugprone-incorrect-roundings` 对通用「加 0.5」报警，在唯一入口处以 `NOLINTNEXTLINE` 就地豁免并注明前提。

## 验收判据

1. 逐位一致：全部 golden 不变；`utest_painter` 的逐像素基准用例（渐变 alpha 口径、阴影环、仿射映射）全绿。
2. 性能：同机同构建交错 A/B，`stroke_wide_slanted` 各档下降，`tree_full_redraw` 大缩放档下降，其余场景在噪声内。
3. 门禁：`ctest --preset ninja-test` 全绿、`format-check`、改动 TU 的 `lint`；`aurora_api.json` 无差异。

## 回写落点

- `codespec/specification/03-layout-render.md` §8.1：补「逐像素 alpha 取整不得调用 libm」。
- `codespec/ARCHITECTURE.md` §10.5：新增同主题约束与实测。

## 实施记录

已归档。落地内容与实测：

- `round_half_up` 两个重载 + `quantize_global_alpha` 改用它；四处 AA band 取整改用；`draw_line` 逐行包络改整数换算。
- 同机同构建交错 A/B（各跑三次取最小值；Release，MinGW GCC，`simd_level=2`）：

| 场景 | 1280×720@1.0 | 1920×1080@1.0 | 2560×1440@1.0 |
|:---|:---|:---|:---|
| `stroke_wide_slanted` | 0.26 → 0.20 ms | 0.40 → 0.29 ms | 0.53 → 0.37 ms |

| 场景 | 1280×720@1.5 | 1920×1080@1.5 | 2560×1440@1.5 |
|:---|:---|:---|:---|
| `stroke_wide_slanted` | 0.44 → 0.30 ms | 0.68 → 0.46 ms | 0.91 → 0.62 ms |

| 场景 | 1280×720@2.0 | 1920×1080@2.0 | 2560×1440@2.0 |
|:---|:---|:---|:---|
| `stroke_wide_slanted` | 0.60 → 0.43 ms | 0.92 → 0.66 ms | 1.24 → 0.90 ms |

- `tree_full_redraw` 1.5 / 2.0 缩放档 -3%～-7%；`rounded_clip_fill`、两个渐变胶囊裁剪场景在噪声内。
- 门禁：`ctest --preset ninja-test` 489/489 全绿（含 golden 与全部 `check_*`）；`format-check` 0 差异；
  改动 TU clang-tidy 0 告警；`aurora_api.json` 无差异。
