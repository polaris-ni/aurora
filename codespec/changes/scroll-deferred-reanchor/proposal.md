# CHG-152 视口留在缓冲内时原位补绘、逼近边缘才搬移重锚

| 字段 | 值 |
|:---|:---|
| 变更编号 | CHG-152 |
| 提出日期 | 2026-11-30 |
| 当前状态 | 已归档 |
| 关联需求 | 无 |
| 影响面 | `include/aurora/widget/scroll.h`（`on_paint` 增量分支与触发条件）；`tests/unit/utest_scroll.cpp`（增量 / 跳转像素对照补亚像素步进）。`aurora_api.json` 无差异 |
| 前置 | CHG-147 / CHG-150（增量重锚与只搬可见行段）、CHG-151（局部重绘抑制 Display List） |

## 动机

增量路径此前每个滚动帧都重锚点：锚点跟随偏移、把可见行段整体 `memmove` 一次，再补画前导条带。3 屏缓冲里视口两侧各有约一屏余量，偏移在余量内移动时缓冲窗口仍然有效；逐帧搬移只是为了让「缓冲行 ↔ 内容行」的映射保持不变，而映射本可以随 blit 位移逐帧变化。

同机探针（Release，MinGW GCC，`simd_level=2`，三次独立进程）在 CHG-151 之后仍测得：

| 场景 | 整帧 avg | p50 | p99 |
|:---|:---|:---|:---|
| `synthetic-uniform`（1100×760） | 0.535 ms | 0.313 ms | 0.887 ms |
| `app-uniform`（滚动视口 589 dp） | 0.391 ms | 0.380 ms | 1.226 ms |

其中每帧的整屏 `memmove`（`synthetic` 约 0.14 ms/帧）是纯可省成本。

## 变更内容

1. 增量触发拆成两类：
   - **原位补绘**（`inplace`）：视口仍完整落在缓冲窗口内（`in_buffer`）且 blit 物理位移为整数时，锚点保持不动，只把「新进视口行段」按内容坐标 `clear + 裁剪重绘` 进缓冲，有效行段（`valid_lo_/valid_hi_`）随之生长；不搬移任何像素。
   - **搬移重锚**（`reanchor`）：视口脱离缓冲窗口、或位移非整数（亚像素偏移 / 缩放比不成整数）时沿用原逻辑（只搬可见行段 + 前导条带重绘）。
2. 原位补绘要求 `(buffer_origin_y_ - offset_y_) * scale` 为整数、且既有重锚路径的 `-overscan * scale` 同为整数：此时合成按 `floor` 取最近源行恰为纯平移，屏幕结果与「搬移 + 前导条带」逐像素一致；条件不满足时回落逐帧重锚，保持既有像素基线。
3. 脏带换算仍以 `delta` 为 0（锚点未动）执行；重锚帧沿用原 `delta` 换算与视口夹取。
4. 计数器 `scroll_r_reanchor` 的语义扩为「增量重绘帧数（搬移重锚或原位补绘）」。

## 验收判据

1. 逐位一致：滚动 dump 的 `comp_a` / `comp_b` / `scroll` 整幅 SHA-256 与改动前相同；`mix_dirty == mix_clean`（40 / 80 / 120 / 167）四点一致；`utest_scroll.incremental_scroll_matches_one_shot_jump_pixels` 的整数步进段与新增亚像素步进段均与一次跳转整幅逐像素相同。
2. 性能：`synthetic-uniform` 与 `app-uniform` 整帧、p50、p99 均下降；`lazy` / `grid` 在噪声内。
3. 门禁：`ctest --preset ninja-test` 全绿、`format-check` 0 差异、改动 TU 的 `lint` 0 告警、`aurora_api.json` 无差异。

## 回写落点

- `codespec/specification/03-layout-render.md` §8.1：补「原位补绘 + 边缘重锚」的纪律与整数位移前提。
- `codespec/ARCHITECTURE.md` §10.5：补对应硬约束条目。

## 实施记录

已归档。落地内容与实测：

- `Scroll::on_paint` 新增 `inplace` 分支（锚点不动、按内容坐标补绘新进行段），与原有 `reanchor` 分支共用 `to_px` / `repaint_rows`（Display List 抑制纪律同 CHG-151）；触发条件按 `offset_changed` / `in_buffer` / 位移整数性拆分。
- 同机多次测量（Release，MinGW GCC，`simd_level=2`，三次独立进程，中位）：

| 场景 | 整帧 avg | p50 | p99 |
|:---|:---|:---|:---|
| `synthetic-uniform` | 0.535 → **0.329 ms（-38%）** | 0.313 → 0.308 ms | 0.887 → **0.478 ms（-46%）** |
| `app-uniform` | 0.391 → **0.299 ms（-24%）** | 0.380 → 0.263 ms | 1.226 → **1.049 ms（-14%）** |
| `lazy-uniform` | 0.560 → 0.578 ms | — | — |
| `grid-uniform` | 0.572 → 0.582 ms | — | — |

  相对本轮优化前的起点（`app` 0.884 / p99 3.31，`synthetic` 1.24 / p99 1.61）累计下降约 66% / 68% 与 73% / 70%。
- 逐位一致：`comp_a` `9C687C86D10F9E6C`、`comp_b` `BFBCD15027F83D80`、`scroll` `23F63994AB3A74B9` 与改动前相同；`mix_dirty == mix_clean` 四点一致；`utest_scroll.incremental_scroll_matches_one_shot_jump_pixels` 新增 2.5dp 亚像素步进段（走逐帧重锚）并通过。
- 门禁：`ctest --preset ninja-test` 489/489 全绿；`format-check` 0 差异；含 `scroll.h` 的 `utest_scroll.cpp` clang-tidy 0 告警；`aurora_api.json` 无差异。
