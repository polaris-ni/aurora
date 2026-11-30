# CHG-151 滚动缓冲局部重绘抑制显示列表录制与回放

| 字段 | 值 |
|:---|:---|
| 变更编号 | CHG-151 |
| 提出日期 | 2026-11-30 |
| 当前状态 | 已归档 |
| 关联需求 | 无 |
| 影响面 | `include/aurora/widget/scroll.h`（`on_paint` 的条带 / 脏带重绘）；`tests/unit/utest_scroll.cpp`（新增增量滚动与一次跳转的整幅像素对照用例）。`aurora_api.json` 无差异 |
| 前置 | CHG-147（增量重锚）、CHG-150（只搬可见行段） |

## 动机

`Scroll::on_paint` 的增量路径在离屏 `content_` 缓冲上以「前导条带 / 动画脏带」为裁剪重绘内容子树，但未按 Window 脏区裁剪的同一纪律抑制 Display List（`Painter::skip_dl_record`）。离屏缓冲尺寸与绘制界每帧随锚点变化，缓冲局部裁剪下 `Widget::paint` 的 DL 缓存既会整棵子树重录、也会在锚点不变时命中并回放整树命令集，条带重绘因此退化为全树级开销。

库外探针在同机 Release 构建上按帧归因（`detail::paint_timing_last()`，吸 330 个滚动帧）：

| 指标 | `app-uniform` | `synthetic-uniform` |
|:---|:---|:---|
| 条带墙钟 p50 / p95 / max | 0.035 / 1.255 / 3.42 ms | 0.02 / 0.05 / 0.09 ms |
| `dl_replays` / 帧 | 0.15 | 0.33 |
| 条带墙钟 / 帧（含重绘子树） | 0.45 ms | 0.03 ms |

`app` 的条带只有十余行、每个条带仅命中个位数控件，却周期性付出毫秒级：命中旧 DL 时回放的是整树命令，未命中时整树重录。`app` 整帧因此被固定成本主导（`--delta 12/24/48` 实测 0.843/0.964/1.014 ms，外推 delta=0 仍约 0.78 ms）。

## 变更内容

1. `Scroll::on_paint` 的前导条带重绘与动画脏带重绘，在调用内容子树 `paint` 前后对 `content_` 切换 `set_skip_dl_record(true)` 并在结束时复原：局部裁剪帧一律直绘，只遍历命中裁剪区的子节点，不录制、不回放。
2. 该纪律与 `ARCHITECTURE.md` §4 记载的「脏区裁剪期间禁用 Display List 子树缓存」同源：partial clip 下录制的 DL 只含裁剪区内命令，若被后续（不同裁剪的）回放复用会丢内容；抑制后行为与整帧路径逐位一致。

## 验收判据

1. 逐位一致：滚动 dump 的 `comp_a` / `comp_b` / `scroll` 整幅 SHA-256 与改动前相同，`mix_dirty == mix_clean`（40 / 80 / 120 / 167）四点逐一相同；新增 `utest_scroll.incremental_scroll_matches_one_shot_jump_pixels`（逐帧小步滚到底与一次跳到同一偏移，去掉右侧滚动条浮层列的整幅逐像素相同）通过。
2. 性能：`app-uniform` 整帧与 p99 显著下降；`synthetic-uniform` 不升；`lazy` / `grid` 在噪声内。
3. 门禁：`ctest --preset ninja-test` 全绿、`format-check` 0 差异、改动 TU 的 `lint` 0 告警、`aurora_api.json` 无差异。

## 回写落点

- `codespec/specification/03-layout-render.md` §8.1：补「滚动缓冲局部重绘须抑制显示列表」的纪律与实测。
- `codespec/ARCHITECTURE.md` §10.5：补对应硬约束条目（局部裁剪重绘不得经 DL 录制/回放）。

## 实施记录

已归档。落地内容与实测：

- `include/aurora/widget/scroll.h`：条带重绘与脏带重绘两处，对 `content_` 暂设 `set_skip_dl_record(true)`、结束复原；注释说明与 Window 脏区裁剪同源。
- 归因前后（同一探针口径，330 个采样帧）：`app` 条带墙钟 / 帧 0.451 → 0.030 ms，`scroll_total` 0.726 → 0.306 ms，`dl_replays` 0.15 → 0；`synthetic` 条带 0.031 → 0.024 ms。
- 同机多次测量（Release，MinGW GCC，`simd_level=2`，三次独立进程）：

| 场景 | 整帧 avg | p50 | p99 |
|:---|:---|:---|:---|
| `app-uniform`（滚动视口 589 dp） | 0.85 → 0.39 ms | 0.94 → 0.38 ms | 3.2 → 1.23 ms |
| `synthetic-uniform`（1100×760） | 0.54 → 0.53 ms | 0.54 → 0.53 ms | 1.00 → 0.89 ms |
| `lazy-uniform` | 0.55 → 0.56 ms | — | — |
| `grid-uniform` | 0.58 → 0.58 ms | — | — |
- 逐位一致：`comp_a` `9C687C86D10F9E6C`、`comp_b` `BFBCD15027F83D80`、`scroll` `23F63994AB3A74B9` 与改动前相同；`mix_dirty == mix_clean` 四点一致；新增用例 `utest_scroll.incremental_scroll_matches_one_shot_jump_pixels` 通过。
- 门禁：`ctest --preset ninja-test` 489/489 全绿；`format-check` 0 差异；含 `scroll.h` 的 `utest_scroll.cpp` clang-tidy 0 告警；`aurora_api.json` 无差异。
