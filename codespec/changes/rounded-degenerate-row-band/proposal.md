# CHG-154 圆角填充退化行的弦中段按常覆盖率整段混合

| 字段 | 值 |
|:---|:---|
| 变更编号 | CHG-154 |
| 提出日期 | 2026-11-30 |
| 当前状态 | 已归档 |
| 关联需求 | 无 |
| 影响面 | `src/aurora/render/painter.cpp`（`fill_rect_slow_path` 的退化行分支）。`aurora_api.json` 无差异 |
| 前置 | CHG-140（直边段行区间预计算）、CHG-145（y 无关几何预计算）、CHG-146（过渡带内联特化） |

## 动机

圆角填充的顶行 / 底行（圆弧的长弦）没有任何 `coverage == 1` 的列：`row_range(t = -0.5)` 返回空，
行循环把 `safe_x0 = safe_x1 = x0` 当作「退化行走逐像素」，整条 AA 支持区间逐像素调
`coverage()`（含 `sqrt`）。宽胶囊（标签、卡片、整行条带）的整帧开销几乎都落在这一处：

| 几何（字体无关的纯填充微基准，500 次均值） | µs/次 |
|:---|:---|
| 1100×48 直角 | 3.4 |
| 1100×48 圆角 r=2 | 17.3 |
| 1100×48 圆角 r=8 / r=16 / r=24 | 17.5 / 18.7 / 18.2 |
| 550×48 圆角 r=2 | 8.8 |
| 1100×24 圆角 r=2 | 15.5 |
| 275×12 圆角 r=2 | 3.8 |

成本 ≈ 3.4 µs 基准 + 两行 × 宽度 × 每像素 6 ns，且与半径近似无关——正是两行退化行的整行扫描。
虚拟列表 / 网格的条目背景是整行宽胶囊，每帧每条目的两行即上千列。

单圆角裁剪下这两行的 SDF 有解析结构：`py > 0` 时 `qx ≤ 0` 的弦中段（`|x − cx| ≤ hw − rad`）
里 `max(qx, 0) = 0`，距离只由 `qy` 决定，coverage 与 x 无关（且弦中段通常占整行 95% 以上）。

## 变更内容

1. `fill_rect_slow_path` 的退化行（`safe_x0 > safe_x1`）在**单一圆角裁剪**下不再整行逐像素：
   取弦中段 `[ceil(cx − (hw − rad)) + 2, floor(cx + (hw − rad)) + 1 − 2)`（各收 2 列，保证
   `qx < 0` 严格成立、吸收浮点舍入），用该段内一次 `coverage()` 求常量覆盖度，整段按同一
   `a8` 走 `blend_srgb_over_region` 批量混合（与逐像素 `put_band_pixel` 同一量化与混合公式，
   写 A = 255）；两端圆弧仍逐像素。覆盖度为 0 时回落到原逐行逐像素，保证不写任何字节。
2. `put_band_pixel` 的「覆盖度 → 有效 alpha」抽为小 lambda，供逐像素与批量两条路径共用，
   保证两条路径取整口径逐位一致。
3. 多圆角裁剪、非退化行、渐变填充的圆角路径均不改动。

## 验收判据

1. 逐位一致：滚动 dump 的 `comp_a` / `comp_b` / `scroll` 整幅 SHA-256 与改动前相同，
   `mix_dirty == mix_clean`（40 / 80 / 120 / 167）四点一致；`utest_painter` / `utest_scroll` 全绿。
2. 圆角填充微基准（1100×48 胶囊）提速 ≥ 2 倍；`lazy-uniform` / `grid-uniform` 整帧平均耗时不升且
   有可测下降，`app-uniform` / `synthetic-uniform` 不升。
3. 门禁：`ctest --preset ninja-test` 全绿、`format-check` 0 差异、`painter.cpp` 的 `lint` 0 告警、
   `aurora_api.json` 无差异。

## 回写落点

- `codespec/specification/03-layout-render.md` §8.1：圆角填充段补「退化行弦中段常覆盖率批量混合」的实现口径。
- `codespec/ARCHITECTURE.md` §10.5：补对应条目。

## 实施记录

已归档。落地内容与实测：

- `fill_rect_slow_path` 的半开全覆写区间 `[safe_x0, safe_x1)` 为空即判为退化行；唯一带半径的圆角裁剪下取弦中段
  `[ceil(cx − (hw − rad)) + 2, floor(cx + (hw − rad)) − 1)`，段内一次 `coverage()` 求常量覆盖度后整段
  `blend_srgb_over_region`（量化式与逐像素共用 `band_alpha`，A 写 255），两端圆弧仍逐像素；覆盖度为 0 或
  弦中段为空时回落原逐像素扫描。
- 同批把「过渡带内联特化」的适用条件从「裁剪栈只有一层」放宽为「唯一带半径的圆角裁剪」：其余层均为矩形裁剪，
  `shrink_to_clips` 已把行迭代域收进其包围矩形（含边界），coverage 恒为 1。真实控件树（窗口裁剪 + 容器裁剪 +
  圆角背景）此前因此从未命中该特化与本次批量路径——这是本轮收益的主要来源。
- 同批两处形状写入微优化：`fill_opaque_span` 的不透明分支改为 16 像素源模式按 64 字节整块复制；圆弧过渡带把
  源色线性光值与 `1 − a` 提到循环外（避免写入缓冲与 gamma 表的疑似别名造成逐像素回读）。库外探针 260×96 胶囊
  12.4 → 9.5 µs，像素逐位不变。
- 圆角填充微基准（500 次均值）：1100×48 r=2 17.3 → 5.1 µs、1100×48 胶囊 19.0 → 6.9 µs、1100×24 15.5 → 3.5 µs、
  550×48 8.8 → 2.8 µs、275×12 3.8 → 1.0 µs。
- 端到端（Release，MinGW GCC，`simd_level=2`，三次独立进程取中位）：`lazy-uniform` 整帧 avg 0.577 → 0.300 ms
  （p50 0.537 → 0.285，p99 1.138 → 0.520）、`grid-uniform` 0.608 → 0.461 ms（p50 0.546 → 0.392，p99 1.148 → 1.019）、
  `app-uniform` 0.306 → 0.257 ms（p95 0.481 → 0.386）、`synthetic-uniform` 0.312 → 0.274 ms（p95 0.476 → 0.346）。
  `lazy` 场景的 `paint_timing` 分项 `fill` 0.385 → 0.140 ms。
- 逐位一致：`comp_a` `9C687C86D10F9E6C`、`comp_b` `BFBCD15027F83D80`、`scroll` `23F63994AB3A74B9` 与改动前相同；
  `mix_dirty == mix_clean` 四点一致。
- 门禁：`ctest --preset ninja-test` 489/489 全绿；`format-check` 0 差异；`painter.cpp` clang-tidy 0 告警；
  `aurora_api.json` 无差异。
