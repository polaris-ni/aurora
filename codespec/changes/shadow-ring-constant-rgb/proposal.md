# CHG-134 阴影边缘环的常量色批量混合

| 字段 | 值 |
|:---|:---|
| 变更编号 | CHG-134 |
| 提出日期 | 2026-11-29 |
| 当前状态 | 已归档 |
| 关联需求 | 无 |
| 影响面 | `src/aurora/render/painter.cpp`（`Painter::draw_shadow` 的边缘环迭代）、`tests/unit/utest_painter.cpp`（新增逐像素基准用例）。公共 API 与 `aurora_api.json` 无差异 |
| 前置 | CHG-127（渐变过渡带收缩到 AA 支持区间）、CHG-133（扫描线内核自填整行） |

## 动机

`draw_shadow` 的内区由 `fill_rect` 覆盖，只有「扩展区 − 内部矩形」的边缘环逐像素求距离衰减。环内每个像素都调用 `set_pixel`：重复做三次源色 `srgb_to_linear` 查表、画布与裁剪判界、`quantize_global_alpha`（默认构建下是 `std::lround`）以及一次浮点除法。而环内所有像素共享同一 RGB，这些量与像素位置无关。库外探针（1920×1080、400×300 卡片、blur 16）：整次 `draw_shadow` 0.383 ms，其中内区 `fill_rect` 仅 0.042 ms，边缘环约 0.34 ms（每环像素 ~15 ns）。

## 变更内容

1. 边缘环新增批量路径：源色的三个线性光值在循环外计算一次，逐像素只做「目标线性化 + 乘加 + 量化」；alpha 归一改用既有的 256 项 `AURORA_ALPHA_NORM` 表（与逐像素 `c.a / 255.0F` 常量折叠同值）。
2. 批量路径仅在「无圆角裁剪（coverage 恒 1）且全局透明度为 1（`quantize_global_alpha` 对 8 位 alpha 恒等）」时启用；`shrink_to_clips` 与画布范围已保证行内像素都在全部矩形裁剪内，故省去逐像素判界。
3. 混合表达式、`uint8_t` 截断与 A=255 写法与 `set_pixel` 的 `c.a != 255` 分支逐字相同；圆角裁剪或非 1 全局透明度仍逐像素走 `blend_pixel`。
4. 三种带形态（内部行左右两带、矩形上下整行的三段）的横向距离统一为 `max(左距, 右距, 0)`，与逐带分支逐值相同；内区仍由 `fill_rect` 覆盖，不重复叠色。

## 验收判据

1. 逐位一致：新增 `utest_painter.shadow_ring_matches_per_pixel_reference`，以逐像素 `blend_pixel` 复算同一几何（偏移矩形 + 扩展区 + 逐行羽化）作独立基准，覆盖矩形裁剪 / 圆角裁剪 / 非 1 全局透明度 / 缩放 1.5，要求 0 像素差异；全部 golden 不变。
2. 性能：同机同构建交错 A/B，`shadow_card` 各缩放档下降，其余场景在噪声内。
3. 门禁：`ctest --preset ninja-test` 全绿、`format-check`、改动 TU 的 `lint`；`aurora_api.json` 无差异。

## 回写落点

- `codespec/specification/03-layout-render.md` §8.1：补「阴影边缘环的常量色批量混合」。
- `codespec/ARCHITECTURE.md` §10.5：新增「常量色的批量羽化不得逐像素重算源色线性值与全局透明度量化」约束与实测。

## 实施记录

已归档。落地内容与实测：

- 环带批量混合 + 逐像素回退；内区 `fill_rect` 不变。
- 同机同构建交错 A/B（各跑三次取最小值；Release，MinGW GCC，`simd_level=2`）：

| 场景 | 1280×720@1.0 | 1280×720@1.5 | 1280×720@2.0 |
|:---|:---|:---|:---|
| `shadow_card` | 0.37 → 0.20 ms | 0.89 → 0.48 ms | 1.53 → 0.83 ms |

| 场景 | 1920×1080@1.0 | 1920×1080@1.5 | 1920×1080@2.0 |
|:---|:---|:---|:---|
| `shadow_card` | 0.36 → 0.20 ms | 0.86 → 0.48 ms | 1.47 → 0.83 ms |

| 场景 | 2560×1440@1.0 | 2560×1440@1.5 | 2560×1440@2.0 |
|:---|:---|:---|:---|
| `shadow_card` | 0.36 → 0.20 ms | 0.87 → 0.48 ms | 1.55 → 0.87 ms |

- 库外探针（同进程、1920×1080 单卡片）：0.383 → 0.20 ms；其余场景（`fill_alpha_full`、`rounded_clip_fill`、
  `tree_full_redraw`、渐变的各档）在噪声内。
- 门禁：`ctest --preset ninja-test` 489/489 全绿（含 golden 与全部 `check_*`）；`format-check` 0 差异；
  改动 TU clang-tidy 0 告警；`aurora_api.json` 无差异。
