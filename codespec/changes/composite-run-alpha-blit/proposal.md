# CHG-149 可分离合成快路径按连续段整块搬运不透明像素

| 字段 | 值 |
|:---|:---|
| 变更编号 | CHG-149 |
| 提出日期 | 2026-11-30 |
| 当前状态 | 已归档 |
| 关联需求 | 无 |
| 影响面 | `src/aurora/render/painter.cpp`（`Painter::composite_pixels` 可分离仿射快路径）；`tests/unit/utest_painter.cpp`（新增混合 alpha 行逐位基准用例）。公共 API 与 `aurora_api.json` 无差异 |
| 前置 | CHG-109（可分离仿射快路径）、CHG-135（落点整数换算） |

## 动机

滚动容器的每帧离屏合成（`Scroll::on_paint` 末尾的一次 `composite`）是滚动主项。同机探针（Release，MinGW GCC，`simd_level=2`，1100×760 视口）实测合成耗时：

| 场景 | 合成耗时 / 帧 | 单像素成本 |
|:---|:---|:---|
| `synthetic-uniform`（200 行 × 6 Chip，缓冲 3 屏） | 0.586 ms | ≈0.70 ns/px |
| `app-uniform`（商店首页形态，滚动视口 589 dp） | 0.502 ms | ≈0.78 ns/px |

两场景整帧分别约 1.24 ms / 1.18 ms，合成占 40% 以上。可分离快路径当前对每个目标像素逐一读源 alpha、分支（0 跳过 / 255 直写 / 其余线性光混合）并写 4 字节：源内容里大片不透明卡片底与大片透明间隙本可以整块搬运或整段跳过，却被逐像素分支摊薄成标量循环。

纯平移（滚动稳态）下 `sx_map` 在有效列区间内是步长 +1 的连续映射，源行与目标行都连续，具备整段处理的先决条件。

## 变更内容

1. 在可分离仿射快路径内，判定有效列区间 `[vx0, vx1]` 的 `sx_map` 是否为步长 +1 的连续映射（一次 O(宽) 预判，纯平移恒真，缩放/翻转不满足则保持原有逐像素循环）。
2. 连续时按行整块处理源连续段：
   - 以 8 像素（4 个 64 位字）为一组判定 alpha 齐一性——四字相与的高字节仍为 `0xFF` 时该组 8 像素全不透明，直接整组写目标；四字相或的高字节为 0 时该组全透明，整组跳过；
   - 组内 alpha 不齐一时回落逐像素分支，判定次序与写出口径与被替换的循环逐字相同（`0` 跳过 / `255` 直写 RGB+A=255 / 其余 `blend_srgb_over_region(..., 1)`）；
   - 尾部不足一组的部分走同一逐像素分支。
3. 不改变任何调用方、矩阵解释、裁剪收缩、表构造与慢路径；`global_alpha < 1`、圆角裁剪等前置条件已由快路径守卫排除，语义不变。

## 验收判据

1. 逐位一致：新增 `utest_painter.composite_row_run_blit_matches_per_pixel`，构造同时含全不透明段、全透明段、半透明段与 AA 像素的源，按整数平移合成，与逐像素基准（同判定次序）比对 0 像素差异；全部既有 golden 不变；滚动 dump 整幅 SHA-256 前后一致。
2. 性能：同机同构建交错 A/B（各跑三次取最小），`bench_scroll` 的 `app-uniform` / `synthetic-uniform` 整帧与 `PaintTiming.composite` 均下降，其余场景在噪声内。
3. 门禁：`ctest --preset ninja-test` 全绿、`format-check` 0 差异、改动 TU 的 `lint` 0 告警、`aurora_api.json` 无差异。

## 回写落点

- `codespec/specification/03-layout-render.md` §8.1：补「可分离合成快路径对连续源段按 alpha 齐一组整块搬运」的纪律与前置条件。
- `codespec/ARCHITECTURE.md` §10.5：补「离屏合成的连续段处理不得逐像素重复 alpha 分支」的实测条目。

## 实施记录

已归档。落地内容与实测：

- `Painter::composite_pixels` 可分离快路径新增连续段判定与 `composite_row_run`：有效列区间的 `sx_map` 为步长 +1 时按行整段处理，8 像素一组取 alpha 齐一（全 255 整组 32 字节直写 / 全 0 整组跳过 / 否则逐像素回落），尾部逐像素；单像素分支抽为 `composite_one_pixel`，与原有内联分支逐字同式。
- 同机同构建交错 A/B（Release，MinGW GCC，`simd_level=2`，各三次取最小值）：

| 场景 | 合成 / 帧 | 帧 avg | 帧 p50 |
|:---|:---|:---|:---|
| `synthetic-uniform`（1100×760，3 屏缓冲） | 0.56 → 0.24 ms | 1.24 → 0.91 ms | 1.25 → 0.99 ms |
| `app-uniform`（1100×760 窗口，滚动视口 589 dp） | 0.48 → 0.21 ms | 1.15 → 0.88 ms | 1.07 → 0.75 ms |

- 逐位一致：复合微场景（不透明 / 透明 / 半透明 / AA 混合行，另含 `global_alpha = 0.5` 分支）与同一 200×6 Chip 树滚动 167 帧的整幅 dump，四份 SHA-256 与改动前逐一相同；新增 `utest_painter.composite_row_run_blit_matches_per_pixel` 以逐像素基准比对 0 差异，既有 golden 不变。
- 门禁：`ctest --preset ninja-test` 489/489 全绿；`format-check` 0 差异；`painter.cpp` clang-tidy 0 告警；`aurora_api.json` 无差异。
