# CHG-124 圆角填充的逐像素回退域收缩到 AA 支持区间

| 字段 | 值 |
|:---|:---|
| 变更编号 | CHG-124 |
| 提出日期 | 2026-11-29 |
| 当前状态 | 已归档 |
| 关联需求 | 无 |
| 影响面 | `src/aurora/render/painter.cpp`（`rounded_full_x_range` 的像素取整、`fill_rect_slow_path` 左右过渡区迭代域）、`tests/unit/utest_painter.cpp`（补「填充区大于裁剪区」用例）。公共 API 与 `aurora_api.json` 无差异 |

## 动机

圆角填充（`fill_rounded_rect` 即 `push_clip_rounded` + `fill_rect`，也是卡片 / 胶囊按钮 / Chip 背景的共用路径）
把每行分成「全覆写中段 + 左右逐像素回退带」。回退带的迭代域原为 `[x0, safe_x0)` 与 `[safe_x1, x1)`，而 **SDF
羽化只有 1 像素宽**：带内绝大多数列 `coverage == 0`，逐像素路径在 `set_pixel` 里做完判界、剪裁栈遍历、SDF 开方
后才早退。半径越大浪费越大——库外探针：200 个 184×40 胶囊（r=20）1.80 ms、单个 1920×1080 胶囊（r=540）
2.38 ms；同尺寸普通填充只要 0.18 ms。这是 `tree_full_redraw` 里 200 个 Chip 背景（占该场景 63%）的主要耗时。

## 变更内容

1. `fill_rect_slow_path` 的左右过渡区迭代域收缩到与「coverage > 0 支持区间」的交集：支持区间由既有的
   `rounded_full_x_range(cr, y, +0.5F)` 逐圆角裁剪取交（该函数的 `t` 已是「有效半径外扩 |t|」，`t = 0.5` 即
   `d < 0.5` 的列），再各外扩 1 像素兜住解析界与逐像素 SDF 的最后一位取整差。区间外任一裁剪的 coverage 已为 0，
   乘积必为 0，`set_pixel` 也必然早退不写任何字节，故只扫支持区间逐位不变。
2. `rounded_full_x_range` 的像素边界取整由 `std::ceil` / `std::floor` 改为等价的整数换算（向零截断后按差值
   补一，`|x| < 2^23` 内精确）。该函数每行每圆角裁剪调用一次，基线构建（SSE2，无 `roundsd`）下两个库函数
   往返落在热路径上。
3. 退化行（全覆写区间为空）仍按原口径整行扫描，不做支持区间收缩（此时无法从全覆写界推得支持界）。

## 验收判据

1. 逐位一致：`utest_painter.rounded_fill_row_fast_path_matches_per_pixel_coverage` 继续以逐像素基准整幅比对
   （胶囊 / 非整数锚点 / 普通圆角四组），并补一组「填充区大于圆角裁剪区」（整行落在形状之外）的用例；
   全部 golden 不变。
2. 性能：同机同构建交错 A/B，`tree_full_redraw` 应下降且未改原语不退化。
3. 门禁：`ctest --preset ninja-test` 全绿、`format-check`、改动 TU 的 `lint`；`aurora_api.json` 无差异。

## 回写落点

- `codespec/specification/03-layout-render.md` §8.1：圆角填充段补「逐像素回退域收缩到支持区间」与「边界取整用
  整数等价换算」。
- `codespec/ARCHITECTURE.md` §10.5：补「逐像素回退段的迭代域必须先收缩到 coverage > 0 的支持区间」一条。

## 实施记录

已归档。落地内容与实测：

- 支持区间取「逐圆角裁剪 `rounded_full_x_range(…, 0.5F)` 的交集」再外扩 1 像素；左右回退循环的上下界改为与
  `[x0, safe_x0)` / `[safe_x1, x1)` 求交。退化行保持整行扫描。
- 同机同构建交错 A/B（各跑三次取最小值；Release，MinGW GCC）：

| 场景 | 1280x720@1.0 | 1920x1080@1.0 | 2560x1440@1.0 |
|:---|:---|:---|:---|
| `tree_full_redraw`（200 Chip） | 0.924 → 0.775 ms | 1.090 → 0.916 ms | 1.325 → 1.128 ms |
| `rounded_clip_fill`（r=24 整屏） | 0.131 → 0.125 ms | 0.270 → 0.268 ms | 0.466 → 0.498 ms |
| `fill_alpha_full`（对照） | 0.268 → 0.269 ms | 0.588 → 0.580 ms | 1.136 → 1.093 ms |
| `grid_text_batched_spans`（对照） | 0.703 → 0.708 ms | 0.954 → 0.980 ms | 0.949 → 0.970 ms |

- 库外探针（同进程、多次取最小值，普通填充作噪声标尺 0.174–0.195 ms）：200 个 184×40 胶囊 r=20 由 1.80 ms 降到
  1.09–1.16 ms（约 -38%），单个 1920×1080 胶囊 r=540 由 2.38 ms 降到 0.26–0.31 ms（约 -88%），r=6 小圆角由
  0.90 ms 起落到 0.97–1.05 ms 区间（小半径本就几乎无可省的空白列，主要受噪声影响）。
- 门禁：`ctest --preset ninja-test` 489/489 全绿（含 golden 与全部 `check_*`）；`format-check` 0 差异；改动 TU
  与用例 clang-tidy 0 告警；`aurora_api.json` 无差异。
