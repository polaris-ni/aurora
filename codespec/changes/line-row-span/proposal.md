# CHG-117 宽描边按行解析出羽化带包络，内层不再扫整个包围盒

| 字段 | 值 |
|:---|:---|
| 变更编号 | CHG-117 |
| 提出日期 | 2026-11-29 |
| 当前状态 | 已归档 |
| 关联需求 | 无 |
| 影响面 | `src/aurora/render/painter.cpp`（`Painter::draw_line` 内层迭代区间 + 匿名命名空间的胶囊体行包络助手）、`tests/unit/utest_painter.cpp`（逐像素基准对照用例）。公共 API 与 `aurora_api.json` 无差异 |

## 动机

`bench_render` 的 `stroke_wide_slanted`（24 dp 宽的两条整屏斜线）在 1920×1080 @ scale 1.0 为 11.58 ms，是当前原语榜首。`draw_line` 已用平方判据提前剔除零覆盖像素，但**包围盒仍是整屏**：斜线的包围盒等于整幅画布，于是每行都从 `x0` 扫到 `x1`，每个像素做一次投影参数（两次乘法 + 一次除法 + `saturate`）、两次减法、平方距离与三次比较，只有极少数像素真正落在羽化带内。约 200 万像素/线 × 2 条线的纯「算完即丢」扫描占了几乎全部耗时。

线段到采样点的距离由「线段 ⊕ 半径 r 圆盘」的胶囊体定义（`t` 钳到 `[0,1]` 即圆帽）。胶囊体是凸集，其与扫描线的交集是一个连续 x 区间，可解析求出。

## 变更内容

1. 新增匿名命名空间助手 `capsule_row_span(ax, ay, dx, dy, len_sq, r, py)`：返回给定行中心 `py` 与胶囊体的 x 包络（闭区间，可能比真实交集略宽，多出的列仍由既有平方判据复核）。求法为三段区间的并：
   - 斜带段：`|wx·dy − wy·dx| ≤ r·len` 且 `0 ≤ wx·dx + wy·dy ≤ len²`（两个关于 `wx` 的线性不等式求交，`dx` / `dy` 为 0 时退化为对 `wy` 的常量判定）；
   - 两个圆帽：`|wx − 0|` / `|wx − dx| ≤ sqrt(r² − wy²)`（`r² < wy²` 时该行无交）。
2. `Painter::draw_line` 每行先求包络，把内层 x 区间收进 `[包络左界 − 1, 包络右界 + 2)` 并与裁剪后的 `[x0, x1)` 求交；行与胶囊体无交时整行跳过。`r` 取既有判据的同一常量 `sqrt(feather_outer_sq)`，故被跳过的列在原实现里必然 `dist_sq > feather_outer_sq`（连同 `cov ≤ 0` 一起 continue），输出逐位不变。
3. 距离公式、`cov` 求值、`lround` 量化、`set_pixel` 调用与整段快速路径一字不改；只改「哪些列需要被求值」。
4. `stroke_polyline` 不在本案内（其内层对每条线段求值，需要按段并集求包络，另案评估）。

## 验收判据

1. 逐位一致：新增 `utest_painter` 用例，以「逐像素基准」独立复算（对每个像素按文档口径求 `t` / `dist` / `cov`，`cov > 0` 时调 `blend_pixel` 写入同一底色），与 `draw_line` 输出整幅逐字节比对；覆盖水平 / 垂直 / 45° / 缓斜 / 陡斜 / 退化零长 / 亚像素宽 / 半透明色。既有 golden 与 `utest_painter` 全绿。
2. 性能：同机同构建重跑 `bench_render`，`stroke_wide_slanted` 应有量级下降；`perf_gates.json` 不收紧。
3. 门禁：`ctest --preset ninja-test` 全绿、`format-check`、改动 TU 的 `lint`；`aurora_api.json` 无差异。

## 回写落点

- `codespec/specification/03-layout-render.md` §8.1：补「描边羽化带按行解析包络、内层不扫包围盒」。
- `codespec/ARCHITECTURE.md` §10.5：补「解析可求的覆盖包络不得退化为整包围盒逐像素求距离」一条。

## 实施记录

已归档。落地内容与实测：

- 新增匿名命名空间助手 `capsule_row_span`：圆帽甲 / 乙的纵向偏移各自相对端点（`wy` 与 `wy − dy`）求根，斜带段用垂直距与投影两条线性不等式求交，最后取三段并集；无交返回 `valid = false`。
- `Painter::draw_line` 每行先取包络，换算像素列时先钳进包围盒再取整（避免 ±inf 转 int），行与胶囊体无交时整行跳过；行尾整段写入改用收窄后的右界。
- 开发期探针 `probe_span` 发现并修正一处错误：两个圆帽最初共用 `wy`（相对起点）求根，导致线段终点圆帽在行方向偏差 `dy` 时漏列（垂直 / 陡斜线的末端）。修正后九种形态整幅 0 像素差异。
- 同机 `bench_render`（Release，MinGW GCC）改前 → 改后：

| 场景 | 1280x720@1.0 | 1920x1080@1.0 | 1920x1080@2.0 | 2560x1440@2.0 |
|:---|:---|:---|:---|:---|
| `stroke_wide_slanted` | 5.079 → 0.425 ms | 11.582 → 0.863 ms | 45.466 → 1.934 ms | 79.290 → 2.550 ms |

- 门禁：`ctest --preset ninja-test` 489/489 全绿（含 golden 与全部 `check_*`）；`format-check` 0 差异；`src/aurora/render/painter.cpp` 与 `tests/unit/utest_painter.cpp` clang-tidy 0 告警；`aurora_api.json` 无差异。
- 新增用例 `utest_painter.draw_line_row_span_matches_per_pixel_reference`：九种形态（水平 / 垂直 / 45° / 缓斜 / 陡斜 / 零长 / 亚像素宽 / 半透明 / 1.5 倍缩放）× 不透明与透明底，与逐像素基准整幅逐字节比对。
