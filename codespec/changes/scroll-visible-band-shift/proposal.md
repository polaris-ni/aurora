# CHG-150 滚动重锚只搬可见行段并跟踪有效行区间

| 字段 | 值 |
|:---|:---|
| 变更编号 | CHG-150 |
| 提出日期 | 2026-11-30 |
| 当前状态 | 已归档 |
| 关联需求 | 无 |
| 影响面 | `include/aurora/widget/scroll.h`（重锚路径、脏带换算与有效行段跟踪）；`include/aurora/render/detail/scroll_shift.h`（新增内部通道，不属于公共 API 面）；`include/aurora/render/painter.h`（友元声明）；`src/aurora/render/painter.cpp`（`ScrollShiftAccess::shift_rows` 实现）；`tests/unit/utest_scroll.cpp`（补滚动序列可见像素用例）。`aurora_api.json` 无差异 |
| 前置 | CHG-109 / CHG-135（合成快路径）、CHG-147（增量重锚） |

## 动机

滚动容器每帧重锚点都对整块离屏缓冲做一次按行 `memmove`。缓冲高 = 视口高 ×(1 + 2×overscan)，默认 3 屏；而合成只读取视口那一屏，另两屏（上下各一屏）从不进入任何读取路径。同机探针（Release，MinGW GCC，`simd_level=2`）实测搬移开销：

| 场景 | 缓冲厚 | `PaintTiming.shift` / 帧 | 整帧 |
|:---|:---|:---|:---|
| `synthetic-uniform`（1100×760 视口） | 3 屏 | 0.515 ms | 0.92 ms |
| `app-uniform`（滚动视口 589 dp） | 3 屏 | 0.270 ms | 0.89 ms |

搬移量里 2/3 是纯带宽浪费：这些行在新锚点下即使搬过去也不会被合成读取。

## 变更内容

1. 新增内部通道 `detail::ScrollShiftAccess::shift_rows(Painter&, dy, dst_y0, dst_y1)`：只搬目标行区间内、且源行落在缓冲内的一段（单次 `memmove`），返回实际搬移的行区间；不走公共 API 面（与 `FrameBaseAccess` / `GlyphBlitAccess` 同一模式）。
2. `Scroll` 重锚点改为「只搬新视口内可由旧有效行段覆盖的行」，未覆盖的前导行段（按滚动量，通常 ≈12 dp）按行段重绘；不再对整块缓冲搬移。
3. 跟踪「当前锚点下仍可读的行区间」`valid_lo_/valid_hi_`：整块重录 = 整块缓冲；发生行搬移 = 收缩为新视口；锚点未变（端点夹取阶段、亚像素位移）= 按新旧视口并集生长。条带重绘会把新行并入有效区间，故夹取阶段只有前导一侧需要重绘。
4. 脏带（动画后代标脏）坐标按本帧锚点位移 `delta` 换算到新锚点，并夹到新视口行段：视口外的动画更新不再重绘，等其滚入视口时由前导条带逐段绘出；脏带与重锚点同帧时两者都执行。
5. 重锚点触发条件由「正在滚动」改为「偏移自上次绘制后发生变化或视口脱离缓冲」，覆盖程序化跳转与收位滑动。

## 验收判据

1. 逐位一致：滚动 40 / 80 / 120 / 167 帧的整幅 SHA-256 与改动前逐一相同；同一棵树「每帧标脏的动画后代」与「不标脏」两条路径在四个检查点的整幅像素完全相同；既有 golden 不变。
2. 性能：同机同构建多次测量，`synthetic-uniform` 整帧与 `shift` 显著下降、p99 不升；`app-uniform` 整帧与 p99 不升；`lazy` / `grid` 与其它原语在噪声内。
3. 门禁：`ctest --preset ninja-test` 全绿、`format-check` 0 差异、改动 TU 的 `lint` 0 告警、`aurora_api.json` 无差异。

## 回写落点

- `codespec/specification/03-layout-render.md` §8.1：补「滚动重锚只搬可见行段 + 有效行区间」的纪律与前置。
- `codespec/ARCHITECTURE.md` §10.5：补「离屏缓冲搬移只覆盖会被读取的行」的实测条目。

## 实施记录

已归档。落地内容与实测：

- 新增 `include/aurora/render/detail/scroll_shift.h`（`ScrollShiftAccess::shift_rows`，声明为 `Painter` 友元，不属于公共 API 面），实现于 `src/aurora/render/painter.cpp`：只对给定目标行区间做一次 `memmove`，并按 `Painter::shift_pixels` 同一取整口径换算位移。
- `Scroll::on_paint` 重锚点分支改为「搬可见行段 + 前导条带重绘」，新增 `valid_lo_/valid_hi_` 有效行段跟踪与 `last_painted_offset_y_` 偏移记录；脏带按 `delta` 换算并夹到新视口；重锚点触发改为「偏移变化或脱离缓冲」。
- 同机多次测量（Release，MinGW GCC，`simd_level=2`，三次取最小）：

| 场景 | 整帧 avg | p50 | p99 | `shift` / 帧 |
|:---|:---|:---|:---|:---|
| `synthetic-uniform`（1100×760） | 0.92 → 0.53 ms | 0.94 → 0.54 ms | 1.61 → 0.98 ms | 0.52 → 0.15 ms |
| `app-uniform`（滚动视口 589 dp） | 0.89 → 0.85 ms | — | 3.56 → 3.2 ms | 0.27 → 0.08 ms |

  `lazy-uniform` / `grid-uniform` 维持 0.55 / 0.58 ms（走各自自驱滚动路径，不经该缓冲）。
- 逐位一致：滚动 40 / 80 / 120 / 167 帧整幅 SHA-256 与改动前逐一相同；同一棵树「每帧标脏的动画后代」与「不标脏」两路在四个检查点整幅相同；新增 `utest_scroll.incremental_reanchor_keeps_viewport_content_correct` 逐帧校验视口采样点（覆盖顶部夹取、自由段、底部夹取与回滚）。
- 门禁：`ctest --preset ninja-test` 489/489 全绿；`format-check` 0 差异；`painter.cpp` 与含 `scroll.h` 的 `utest_scroll.cpp` clang-tidy 0 告警；`aurora_api.json` 无差异。
