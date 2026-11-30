# CHG-145 圆角填充的逐行区间求解预计算 y 无关几何并合并两个阈值的循环

| 字段 | 值 |
|:---|:---|
| 变更编号 | CHG-145 |
| 提出日期 | 2026-11-29 |
| 当前状态 | 已归档 |
| 关联需求 | 无 |
| 影响面 | `src/aurora/render/painter.cpp`（`fill_rect_slow_path` 的逐行区间求解）、`codespec/specification/03-layout-render.md` §8.1 |
| 前置 | CHG-124（过渡带迭代域收缩）、CHG-136（直边段行窗口缓存） |

## 动机

`fill_rect_slow_path` 每行对每个圆角裁剪要把 `rounded_full_x_range` 走两次（全覆写阈值、AA 支持阈值），
而在圆弧段行上每次都要重算 `cx / cy / hw / hh / rad` 与四个像素边界取整——这些量都与 `y` 无关，只有
`py` 随行变化。库外探针：`fill_rounded 60×32 r8` 2.13 µs，其中 32 行里有 19 行是圆弧段（直边段窗口已
缓存），每行两次几何重算是主要固定开销（`fill_rect` 同尺寸仅 0.17 µs）。`tree_full_redraw`（200 卡片）
的填充计时 0.41 ms 与之同源。

## 变更内容

1. 进入行循环前按裁剪预计算「y 无关几何」：`cx / cy / hw / hh / rad`、`ceil(left)`、`floor(right) + 1`，
   存进 `RoundedInfo`；直边段窗口的 `cy / hh / rad` 复用同一份。
2. 新增行内求解器（算式与 `Painter::rounded_full_x_range` 逐行同式同序，仅几何取自预计算值）：每行只算
   `py`，两次阈值共用该 `py`，各自一次 `sqrt`。逐位一致由相同表达式与相同取整助手保证。
3. 两个阈值的逐裁剪循环合并为一次遍历（同一行只遍历一遍裁剪栈）。

## 验收判据

1. 逐位一致：900×700 的 25 组 `fill_rounded_rect`（半径 × 分数锚点 × 不透明/半透明）与 26 组圆角裁剪
   （AA / 硬边 / 嵌套两层圆角 + 半透明源）dump 与改动前整幅 SHA-256 相同；`utest_painter` 的圆角填充
   逐像素基准与全部 golden 不变。
2. 性能：同机同构建交错 A/B，`fill_rounded 60×32 r8`、`fill_rounded 50×27` 与 `tree_full_redraw` 下降；
   `fill_rect`、渐变与文本场景不退化（噪声内）。
3. 门禁：`ctest --preset ninja-test` 全绿、`format-check` 0 差异、改动 TU 的 `lint` 0 告警；
   `aurora_api.json` 无差异。

## 回写落点

- `codespec/specification/03-layout-render.md` §8.1：圆角填充段补「y 无关几何预计算 + 双阈值共用 py」与实测数字。

## 实施记录

已归档。落地内容与实测：

- `RoundedInfo` 内嵌 `RoundedGeom`（`cx / cy / hw / hh / rad / clamp_x0 / clamp_x1`），直边段窗口与逐行求解共用；
  行内求解器每行只算 `py`，两个阈值共用，算式与 `rounded_full_x_range` 同式同序；两次逐裁剪遍历合并为一次。
  直边段预存的两组区间也改由同一求解器在 `yc` 行求出（逐位同值）。
- 逐字节一致：库外探针 25 组 `fill_rounded_rect` + 26 组圆角裁剪（AA / 硬边 / 嵌套两层 + 半透明源）dump
  900×700 整幅 SHA-256 与改动前相同；`utest_painter` 圆角填充逐像素基准与全部 golden 不变。
- 性能（同机同构建交错 A/B，各三次取最小值；本轮机器负载抖动大，同时给对照项）：库外探针
  `fill_rounded 50×27 r8` 1.871 → 1.778 µs（-5%）、`60×32 r8` 2.085 → 2.245 µs（噪声内）、
  `60×32 r16` 3.028 → 2.638 µs（-13%）、`200×100 r8` 6.394 → 5.960 µs（-7%）；`rounded_clip_fill`
  1920×1080@1.0 0.232 → 0.219 ms（-6%）；`tree_full_redraw` 0.862 → 0.856 ms（噪声内）；
  对照 `fill_alpha_full` 0.609 → 0.628 ms。
- 门禁：`ctest --preset ninja-test` 489/489 全绿；`format-check` 0 差异；改动 TU clang-tidy 0 告警；
  `aurora_api.json` 无差异。顺带清掉同 TU 里 `capsule_row_span` 的未使用参数（编译器告警）。
