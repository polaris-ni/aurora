# CHG-140 圆角填充的直边段行区间预计算与跨行复用

| 字段 | 值 |
|:---|:---|
| 变更编号 | CHG-140 |
| 提出日期 | 2026-11-29 |
| 当前状态 | 已归档 |
| 关联需求 | 无 |
| 影响面 | `src/aurora/render/painter.cpp`（`fill_rect_slow_path` 的圆角裁剪信息与行内全覆写写入）。公共 API 与 `aurora_api.json` 无差异 |
| 前置 | CHG-139（字符命中的码点数改为惰性求值） |

## 动机

`fill_rounded_rect` 组合为 `push_clip_rounded` + `fill_rect` + `pop_clip`，任何圆角裁剪都使填充走
`fill_rect_slow_path`。该路径每行对每个圆角裁剪调用两次 `rounded_full_x_range`（全覆写阈值一次、AA 支持区间一次），
但圆角矩形的直边段（SDF 的 `py ≤ 0`）内这两个区间与 y 无关，等于每行重复算同两个常数。

库外探针（1920×1080，200 个 88×40 卡片）：半径 0（快速路径）0.289 ms，半径 1 即 0.706 ms、半径 8 为 0.778 ms——
成本与圆角半径几乎无关，说明瓶颈在「逐行重复的区间计算 + 逐行小段写入」而非圆弧几何。

## 变更内容

1. `RoundedInfo` 增加直边段行窗口 `straight_y0/y1` 与预计算的 `straight_full` / `straight_aa` 两个区间；进入行循环前按裁剪算一次（窗口由 `cy`、`hh`、`rad` 推出并保守收缩两行，边界行仍逐行走 `rounded_full_x_range`）。
2. 行循环内按 `y` 是否落在窗口选择预计算区间或走原公式。
3. 行内全覆写区间在 `fa == 1` 时先写一行，后续起点与长度相同的行整段 `memcpy`；过渡带只改写各自行的两端，区间内像素恒为源色，故任一已写行都可作复制源。

## 验收判据

1. 逐位一致：全部 golden 不变；`utest_painter` 的圆角填充 / 裁剪用例全绿。
2. 性能：同机同构建交错 A/B，`rounded_clip_fill` 与 `tree_full_redraw` 下降；库外探针同向下降。
3. 门禁：`ctest --preset ninja-test` 全绿、`format-check`、改动 TU 的 `lint`；`aurora_api.json` 无差异。

## 回写落点

- `codespec/specification/03-layout-render.md` §8.1：补「圆角裁剪填充的直边段区间必须按裁剪预计算」。
- `codespec/ARCHITECTURE.md` §10.5：新增同主题约束与实测。

## 实施记录

已归档。落地内容与实测：

- 直边段区间预计算（窗口保守收缩两行）+ 行内全覆写跨行复制。
- 同机同构建交错 A/B（各跑三次取最小值；Release，MinGW GCC，`simd_level=2`）：

| 场景 | 1280×720@1.0 | 1920×1080@1.0 | 2560×1440@1.0 |
|:---|:---|:---|:---|
| `rounded_clip_fill` | 0.125 → 0.103 ms | 0.252 → 0.219 ms | 0.451 → 0.420 ms |

| 场景 | 1280×720@2.0 | 1920×1080@1.5 | 2560×1440@1.0 |
|:---|:---|:---|:---|
| `tree_full_redraw` | 1.515 → 1.401 ms | 1.435 → 1.246 ms | 1.079 → 0.995 ms |

- 库外探针（200 个 88×40、圆角 8 的卡片，仅填充）0.778 → 0.727 ms（-6.6%）；带一行文本 1.018 → 0.939 ms（-7.8%）。
- 门禁：`ctest --preset ninja-test` 489/489 全绿（含 golden 与全部 `check_*`）；`format-check` 0 差异；
  改动 TU clang-tidy 0 告警；`aurora_api.json` 无差异。
