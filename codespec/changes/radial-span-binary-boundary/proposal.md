# CHG-119 多色标径向渐变按单调性二分求段边界，去掉逐像素重复取样

| 字段 | 值 |
|:---|:---|
| 变更编号 | CHG-119 |
| 提出日期 | 2026-11-29 |
| 当前状态 | 已归档 |
| 关联需求 | 无 |
| 影响面 | `src/aurora/render/painter.cpp`（`GradientSpan` 增 `locate_from`、`draw_radial_gradient` 全覆写区的 run 长度发现改为二分）、`tests/unit/utest_painter.cpp`（扩充分场景）。公共 API 与 `aurora_api.json` 无差异 |

## 动机

`radial_gradient_multistop` 是当前 `bench_render` 榜首（1920×1080 @ scale 1.0 为 5.11 ms，而同为全屏径向的两色标版为 1.54 ms）。多出的约 3.5 ms 来自色标段 run 的**逐像素发现**：全覆写区内每个像素先求一次 `sqrt` + 饱和判定，再对每个待定像素跑一次段号探针；确定 run 长度后，扫描线内核又把同一批像素的 `t` 重算一遍。等于每个像素被采样两次。

径向渐变的 `t = clamp(sqrt((x−cx)² + py²) · inv_r, 0, 1)` 在圆心两侧各自关于 x 单调：右半非降、左半非增。因此「段号是否仍为当前段」与「t 是否仍在 (0,1)」这两个谓词沿 x 单向翻转，run 终点可以用同一 float 谓词二分求出，只需 O(log 行宽) 次取样。

## 变更内容

1. `GradientSpan` 增只读方法 `locate_from(t, start)`：从给定段号按 `sample` 的同一推进条件求 t 所属段，不改成员；`locate(t)` 改为 `seg = locate_from(t, seg)`，推进条件保持单一来源。
2. 全覆写区的段内 run 长度由「逐像素线性扫描」改为二分：`same_run(xx)` 用与原先逐字相同的表达式求 `rt`，要求仍在 (0,1) 内且 `locate_from(rt, seg) == seg`；在 `[x+1, xb)` 上二分首个不满足处作为 run 终点。
3. run 起点仍逐像素处理非内部点（`t` 饱和到 0 / 1 的前缀），二分只在已确认的内部点之后启动——该半边内部点不会再回到饱和区，故谓词单调成立。
4. 写入口径不变：run 内仍调同一扫描线内核（`gradient_radial_fill`），端点饱和像素仍逐像素 `sample` 早退，段号 / 颜色 / 量化逐字不变。

## 验收判据

1. 逐位一致：`radial_gradient_segmented_matches_per_pixel_reference`（测试端独立逐像素基准）与 `radial_gradient_span_batch_matches_per_pixel_fallback`（批量 vs 逐像素回退）全绿；用例扩充到「整数圆心 + 圆心所在行（`t == 0` 的非内部点）」与更多段边界。
2. 性能：同机同构建重跑 `bench_render`，`radial_gradient_multistop` 应有可测下降；`perf_gates.json` 不收紧。
3. 门禁：`ctest --preset ninja-test` 全绿、`format-check`、改动 TU 的 `lint`；`aurora_api.json` 无差异。

## 回写落点

- `codespec/specification/03-layout-render.md` §8.1：多色标径向段推进补「run 终点按单调性二分、不重复取样」。
- `codespec/ARCHITECTURE.md` §10.5：补「批量内核前的区间发现不得逐像素重算内核本就要算的量」一条。

## 实施记录

已归档。落地内容与实测：

- `GradientSpan` 增 `locate_from(t, start)`，`locate(t)` 改为 `seg = locate_from(t, seg)`；二分探针与 `sample` 共用同一段号推进条件。
- 段内 run 长度改为 `[x+1, xb)` 上的二分：谓词 `same_run(xx)` 用与原先逐字相同的表达式求 `rt`，要求 `rt ∈ (0,1)` 且 `locate_from(rt, seg) == seg`；非内部点前缀仍逐像素 `sample` 早退。
- 同机 `bench_render`（Release，MinGW GCC）1920×1080 @ scale 1.0：`radial_gradient_multistop` 5.106 → 2.348 ms（约 2.2 倍），`radial_gradient_full` 与 `linear_gradient_full` 读数在噪声内不变。
- 用例扩充：`radial_gradient_span_batch_matches_per_pixel_fallback` 与 `radial_gradient_segmented_matches_per_pixel_reference` 各加「整数圆心 + 圆心所在行（`t == 0` 非内部点）+ 段边界 0.5」场景。
- 门禁：`ctest --preset ninja-test` 489/489 全绿；`format-check` 0 差异；`src/aurora/render/painter.cpp` 与 `tests/unit/utest_painter.cpp` clang-tidy 0 告警；`aurora_api.json` 无差异。
