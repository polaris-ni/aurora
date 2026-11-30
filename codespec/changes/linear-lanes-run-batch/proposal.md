# CHG-129 分段线性渐变的批量组加宽并改用首尾单调校验

| 字段 | 值 |
|:---|:---|
| 变更编号 | CHG-129 |
| 提出日期 | 2026-11-29 |
| 当前状态 | 已归档 |
| 关联需求 | 无 |
| 影响面 | `src/aurora/render/painter.cpp`（`draw_linear_gradient` 分段内区批量）、`include/aurora/render/detail/painter_simd.h`（`gradient_linear_lanes_fill` 支持多组、尾段按标量黄金口径重写）。公共 API 与 `aurora_api.json` 无差异 |
| 前置 | CHG-128（ lanes 内核与首个批量版本） |

## 动机

CHG-128 之后，`linear_gradient_pill_clip` 在 1920×1080 仍需约 4.1 ms。逐项分析：内区每 8 像素要做一次分发（`ensure_simd_init` + 层级 switch）、一次 4/8 项逐项合法性判断（每项 2–3 个比较 + 分支）和一次 lanes 数组往返。`t` 的递推链本身只值约 4 周期/像素（约 1.3 ns/px），其余全是固定开销。

## 变更内容

1. 批量组宽从「一个向量宽度」改为「四倍向量宽度」（AVX2 32 像素 / SSE2 16 像素），`gradient_linear_lanes_fill` 内部按向量宽度循环处理多组，尾段按标量黄金逐字改写（显式 `float` 转换、截断后夹取），分发与 `ensure_simd_init` 由每 8 像素一次降为每 32 像素一次。
2. 分段内区的合法性判定改用单调性：`t` 在段内单调，整组仍在 `(0,1)` 且不越出本段只需校验首项与尾项（增序：首项 `> 0`、尾项 `< 1` 且 `<= stop1`；降序反之），删掉逐项比较与短路分支。
3. 批量宽度在行循环外取一次；`t` 递推、段推进、单像素回退分支与写出口径均未改动。

## 验收判据

1. 逐位一致：`utest_painter.linear_gradient_unit_alpha_matches_quantized_path`（`set_alpha(1.0)` 批量对 `set_alpha(0.999999)` 标量）逐字节相同；既有 golden 全部不变。
2. 性能：同机同构建交错 A/B，`linear_gradient_pill_clip` 应继续下降，其余场景不退化。
3. 门禁：`ctest --preset ninja-test` 全绿、`format-check`、改动 TU 的 `lint`；`aurora_api.json` 无差异。

## 回写落点

- `codespec/specification/03-layout-render.md` §8.1：补「组宽 = 四倍向量宽度、单调性只校验首尾」。
- `codespec/ARCHITECTURE.md` §10.5：在批量条目里补「组内校验利用单调性只比首尾、组宽取向量宽度整数倍」。

## 实施记录

已归档。落地内容与实测：

- 组宽改为 4× 向量宽度（AVX2 命中时 32 像素），分发器按向量宽度循环；首尾单调校验替代逐项判断。
- 同机同构建交错 A/B（各跑三次取最小值；Release，MinGW GCC）：

| 场景 | 1280x720@1.0 | 1920x1080@1.0 | 2560x1440@1.0 |
|:---|:---|:---|:---|
| `linear_gradient_pill_clip` | 1.85 → 1.28 ms | 4.14 → 2.35 ms | 7.22 → 3.72 ms |

- 对照在噪声内：`radial_gradient_multistop` 1.86–1.92 → 1.84–1.98 ms、`tree_full_redraw` 0.89–0.94 →
  0.90–0.98 ms、`fill_alpha_full` / `text_cjk_12lines` 无方向性变化。
- 该场景累计（自过渡带收缩起）18.90 → 2.35 ms（约 -88%）。
- 门禁：`ctest --preset ninja-test` 489/489 全绿（含 golden 与全部 `check_*`）；`format-check` 0 差异；改动 TU
  clang-tidy 0 告警；`aurora_api.json` 无差异。
