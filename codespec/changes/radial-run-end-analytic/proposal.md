# CHG-123 多色标径向渐变的 run 终点改为解析估计 + 同谓词步进

| 字段 | 值 |
|:---|:---|
| 变更编号 | CHG-123 |
| 提出日期 | 2026-11-29 |
| 当前状态 | 已归档 |
| 关联需求 | 无 |
| 影响面 | `src/aurora/render/painter.cpp`（`draw_radial_gradient` 行内全覆写区的 run 终点发现）、`tests/unit/utest_painter.cpp`（分场景扩充）。公共 API 与 `aurora_api.json` 无差异 |

## 动机

`bench_render` 的 `radial_gradient_multistop`（全屏 5 色标）在 1920×1080 @1.0 约 2.34 ms，而同尺寸两色标
`radial_gradient_full` 约 1.43 ms。按半边单调性二分求 run 终点已消掉「每个像素采样两次」，但每行每半边仍需
约十次谓词求值（每次一次 `sqrt` + 饱和 + 段号推进），全屏约 8600 个 run，累计仍在毫秒量级。

## 变更内容

1. 段边界 `t = s` 反解为 `px = sqrt((s / inv_r)² − py²)`（`s` 按方向取 `stops[seg+1]` / `stops[seg]`，并夹到
   `[0,1]`），据此给出终点估计：右半 `cx + px` 的下一个整数、左半 `cx − px` 截断取整。
2. 从估计处（夹到 `(x, xb]`）按与内核逐字相同的谓词（`rt` 表达式、`(0,1)` 内部判定、`locate_from` 段号推进）
   向前 / 向后走 1–2 步得到确切终点；走位超过 16 步则回退原二分（浮点极端：边界几乎与扫描线相切）。
3. 谓词与判据完全复用，终点与纯二分逐位相同；`t` 饱和端点前缀、段号 / 颜色 / 量化口径不变。

## 验收判据

1. 逐位一致：`utest_painter.radial_gradient_span_batch_matches_per_pixel_fallback`（批处理路径 vs 逐像素
   回落整幅逐字节比对）扩充到五组几何，含圆心在画布外、小半径 + 六色标密集窄段、段边界恰为 0.5 的相切行。
2. 性能：同机同构建交错 A/B，`radial_gradient_multistop` 应下降且 `radial_gradient_full` / `linear_gradient_full`
   不退化。
3. 门禁：`ctest --preset ninja-test` 全绿、`format-check`、改动 TU 的 `lint`；`aurora_api.json` 无差异。

## 回写落点

- `codespec/specification/03-layout-render.md` §8.1：把「同一 float 谓词二分求界」改写为「解析反解估计 + 同谓词步进，
  浮点极端回退二分」。
- `codespec/ARCHITECTURE.md` §10.5：同一条不变量补「先解析反解再步进校正，二分只作兜底」。

## 实施记录

已归档。落地内容与实测：

- `draw_radial_gradient` 的 `fill_half` 内以 `stop_target / inv_r` 反解估计，步进校正使用原 `same_run` 谓词；超限回退二分。估计取整用截断而非 `floor` / `ceil`（只影响起点，误差由谓词纠正）。
- 同机同构建交错 A/B（各跑三次取最小值；Release，MinGW GCC）：

| 场景 | 1280x720@1.0 | 1920x1080@1.0 | 2560x1440@1.0 |
|:---|:---|:---|:---|
| `radial_gradient_multistop` | 1.131 → 1.053 ms | 2.338 → 2.198 ms | 3.987 → 3.763 ms |
| `radial_gradient_full`（未改路径，对照） | 0.628 → 0.638 ms | 1.450 → 1.433 ms | 2.544 → 2.598 ms |
| `linear_gradient_full`（未改路径，对照） | 0.575 → 0.578 ms | 1.299 → 1.302 ms | 2.318 → 2.318 ms |

- 归因探针（库外程序，交错取最小值）说明剩余差距的来源：两色标 1.42 ms（每行一次内核调用）vs 五色标 1.88–2.17 ms；把段边界挪到圆心附近（每半边只剩一个 run）仍需 1.88 ms，故差额不在 run 数量，而在「通用分段循环 + 逐 run 内核分发」本身（每行两次半区循环、两次内核调用与标量尾部），列为后续方向，不在本提案内扩大改动面。
- 门禁：`ctest --preset ninja-test` 489/489 全绿（含 golden 与全部 `check_*`）；`format-check` 0 差异；改动 TU 的 clang-tidy 0 告警；`aurora_api.json` 无差异。
