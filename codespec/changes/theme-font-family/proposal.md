# CHG-180 文本族名跟随主题 TypeScale：消除全 GUI 默认 sans-serif 的混排偏差

| 字段 | 值 |
|:---|:---|
| 变更编号 | CHG-180 |
| 提出日期 | 2026-12-22 |
| 当前状态 | 实施中 |
| 关联需求 | 无 |
| 影响面 | `include/aurora/theming/theme_scope.h`（新增 `inherit_font_family(ctx)` 统一族名读取）、`include/aurora/widget/text.h`（`font_family_` 改可空，未表态随主题）、`include/aurora/widget/` 与 `src/aurora/widget/` 下约二十个控件的 `Font` 拼装点接入主题族名，无上下文命中/事件路径配套缓存；**不改** `Font` 值类型、`aurora_api.json`（族名不入属性表、不参与序列化）、显式 `.family()` 覆盖语义 |

## 动机

1. **风格轴的族名标定是死值**：`Theme::from_style` 按风格档把 15 档 `TypeScale` 的 `Font::family` 全部改写成平台族（Windows 档 `"Segoe UI Variable Text"`、macOS 档 `"SF Pro Text"`、Gnome 档 `"Adwaita Sans"`、KDE 档 `"Noto Sans"`，`tests/unit/utest_theme_presets.cpp` 逐档断言），但控件侧几乎没有一处读取它。
2. **默认族名硬落 `sans-serif`**：`Font` 的默认族名是伪族名 `"sans-serif"`，`init_font_discovery` 把它解析成「内置 Noto Sans（latin）→ 系统 CJK 回退（微软雅黑 / PingFang 等）」的进程级固定链。于是无论主题档是什么，GUI 的拉丁字符恒为 Noto Sans、中文恒回退系统 CJK 族，中英混排的字重与基线会略不一致；Windows 档下更与系统原生控件字体不符。
3. **只修 `Text` 会制造新的不一致**：`Text` 是主要文本载体，但 `Button` / `Chip` / `TextInput` / `ListTile` / `TitleBar` 等数十处 `Font` 拼装同样留空族名。仅让 `Text` 跟随主题，会让相邻标签与按钮文字落在不同族上，反而放大混排偏差。
4. **与既有字号回落口径对称**：`TextProps::font_size` 未表态时经 `inherit_theme(ctx).type_scale.body_medium.size_pt` 取字号，显式表态压过主题；族名沿用同一「未表态随主题、显式覆盖」语义即可，且不动属性表与序列化（族名本就从不入盘）。

## 变更内容

### 统一族名读取

1. `theming/theme_scope.h` 新增 `inherit_font_family(const BuildContext &ctx) -> const std::string &`，返回 `inherit_theme(ctx).type_scale.body_medium.family`（`const` 引用，与 `inherit_theme` 同有效期约束；`retarget_type_scale` 改写全部 15 档为同一族，故 `body_medium` 代表整档族名）。无主题注入时回落 Material 基线档的 `"sans-serif"`，与既有默认渲染逐位相同。
2. 控件拼装 `Font` 时显式写 `.family = inherit_font_family(ctx)`（或 `f.family = inherit_font_family(ctx)`），不再依赖 `Font` 默认族名。

### `Text` 的可空族名

1. `Text::font_family_` 由 `std::string` 改为 `std::optional<std::string>`，默认空（未表态）。
2. `Text::current_font(ctx)` 取 `font_family_.value_or(inherit_font_family(ctx))`；显式 `.family(std::string)` 仍压过主题，`mark_needs_layout` / `mark_needs_paint` 行为不变。
3. 族名仍不入属性表、不参与序列化，`font_size` / `font_weight` 行与 `aurora_api.json` 零变化。

### 无上下文路径同源

1. 既有 `layout_font_size_` 缓存的控件（`TextInput` / `RadioSpin` / `SegmentedControl` / `TabBar`）配套 `layout_font_family_` 缓存，在 `on_layout` / `on_paint` 主写入点与字号同步赋值；命中测试、键盘事件、IME 候选窗、无障碍字符盒等无 `BuildContext` 路径据此拼装 `Font`，保证度量与绘制同源。
2. 带 `BuildContext` 的私有绘制辅助（`TitleBar::paint_snap_flyout`）透传 `ctx` 取族名。

## 验收判据

- `tests/unit/utest_text.cpp` 补：默认族名随 `ThemeScope` 切换（Windows 档 → `"Segoe UI Variable Text"`、基线档 → `"sans-serif"`）；显式 `.family()` 压过主题且换肤不变；`font_size` / `font_weight` 与序列化输出不变。
- `tests/unit/utest_theme_presets.cpp` 各风格档族名断言保持全绿。
- 全量 `ctest` 中所有 `check_*` 门禁通过、格式与 lint 无新增 finding；无头 Linux 基线档（Material，`sans-serif`）下渲染逐位不变，golden 不回归。
- 无上下文路径的字号/族名同源由既有命中测试与绘制用例覆盖，无新增错位。

## 回写落点

- `codespec/specification/04-widget.md`：补记 `Text` 族名的「未表态随主题、显式覆盖」口径。
- `codespec/specification/07-environment-modifier.md`：补记 `inherit_font_family(ctx)` 作为主题族名读取入口与 `TypeScale` 消费面。
- `codespec/ARCHITECTURE.md`：主题消费面补记族名经 `inherit_font_family` 流入控件 `Font` 拼装。
