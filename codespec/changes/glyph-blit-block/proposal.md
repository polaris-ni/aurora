# CHG-131 字形覆盖率位图整块混合

| 字段 | 值 |
|:---|:---|
| 变更编号 | CHG-131 |
| 提出日期 | 2026-11-29 |
| 当前状态 | 已归档 |
| 关联需求 | 无 |
| 影响面 | `include/aurora/render/painter.h`（私有成员 `blend_subpixel_block` 与前向声明的内部通道）、`src/aurora/render/detail/glyph_blit.h`（新增内部头）、`src/aurora/render/painter.cpp`、`src/aurora/render/font_engine.cpp`（软合成 sink）、`tests/unit/utest_painter.cpp`。公共 API 与 `aurora_api.json` 无差异 |
| 前置 | CHG-124（径向分段按段复用扫描线内核） |

## 动机

文本软合成对每个字形的每一行调用一次 `blend_subpixel_span`。字形位图通常只有十几行、每行不足十字，逐行入口的固定开销（入口检查、y 取舍、x 交集、源色线性光查表，约五十个周期/行）压过像素本身。库外探针（1920×1080 网格文本 288 run × 7 字形）：整帧 0.94 ms 中，逐字形成本与字形高度成线性；窄字形（`||||`，每行约 2 像素）每字形 0.33 µs，几乎全是入口开销。

## 变更内容

1. 新增 `Painter::blend_subpixel_block(x0, y0, c, src, w, h, pitch, lcd, src_alpha)`（私有成员）：把多行覆盖率位图一次交进内核。
   - 行取舍按块算一次：画布边界与全部矩形裁剪的 y 区间取交集，等价于逐行提前返回；取整口径与 `blend_subpixel` 一致（下界 `ceil`、上界 `floor`）。
   - x 交集、源色线性光查表、`cov` 一次算完，逐行只跑像素循环（含零 / 满覆盖端点退化）。
   - 录制态、以及「圆角裁剪且 `src_alpha != 1`」逐像素回退，保持既有语义。
2. `Painter::blend_subpixel_span` 改为 `blend_subpixel_block` 的 `h == 1` 特例（行步长 = 本行字节数），两条入口共用同一实现，口径由构造一致。
3. 新增内部头 `src/aurora/render/detail/glyph_blit.h`：`detail::GlyphBlitAccess::blend_block` 转发到上述私有成员；`painter.h` 增加前向声明与 `friend`，与 `detail::FrameBaseAccess` 同形制，不进公共 API 面。
4. `font_engine.cpp` 的 `SoftwareBlitSink` 改为逐字形调用一次整块混合（Gray 行步长 = 宽，LCD = 宽 × 3）。

## 验收判据

1. 逐位一致：`utest_painter.glyph_blit_block_matches_row_spans` 以「整块一次」对「逐行 `blend_subpixel_span`」逐字节比较，覆盖 Gray / LCD × 全局透明度 1 / 0.5 × 源 alpha 1 / 0.6 × 无裁剪 / 矩形裁剪 / 圆角裁剪 × 原地锚点 / 左上出界锚点；既有 golden 与 `blend_subpixel_span` 端点用例全部不变。
2. 性能：同机同构建交错 A/B，文本类场景下降且非文本场景不退化。
3. 门禁：`ctest --preset ninja-test` 全绿、`format-check`、改动 TU 的 `lint`；`aurora_api.json` 无差异。

## 回写落点

- `codespec/specification/03-layout-render.md` §8.1：补「字形位图整块混合」一段（入口形态、共享实现、行取舍口径）。
- `codespec/ARCHITECTURE.md` §10.5：新增「多行小位图须整块进内核」约束与实测。

## 实施记录

已归档。落地内容与实测：

- `blend_subpixel_span` 与 `blend_subpixel_block` 合并为单一实现；`SoftwareBlitSink` 逐字形一次整块混合。
- 同机同构建交错 A/B（各跑三次取最小值；Release，MinGW GCC）：

| 场景 | 1280×720@1.0 | 1920×1080@1.0 | 2560×1440@1.0 |
|:---|:---|:---|:---|
| `grid_text_batched_spans` | 0.70 → 0.60 ms | 0.96 → 0.82 ms | 0.96 → 0.83 ms |
| `grid_text_per_span_calls` | 0.75 → 0.63 ms | 1.01 → 0.86 ms | 1.01 → 0.87 ms |
| `text_cjk_12lines` | 0.33 → 0.29 ms | 0.34 → 0.28 ms | 0.32 → 0.29 ms |
| `tree_full_redraw` | 0.78 → 0.72 ms | 0.88 → 0.89 ms（噪声） | 1.07 → 1.00 ms |
| `fill_opaque_full`（对照） | 0.085 → 0.085 ms | 0.190 → 0.188 ms | 0.349 → 0.348 ms |

- 库外探针（同进程、288 run × 7 字形）：整批 0.94 → 0.81 ms；窄字形（`||||`）每字形 0.33 → 0.20 µs（-39%），
  常规字形 -13%～-15%；同位置对照与错位对照基本一致，确认收益来自入口合并而非图集命中率变化。
- 门禁：`ctest --preset ninja-test` 489/489 全绿（含 golden 与全部 `check_*`）；`format-check` 0 差异；改动 TU
  clang-tidy 0 告警；`aurora_api.json` 无差异。
