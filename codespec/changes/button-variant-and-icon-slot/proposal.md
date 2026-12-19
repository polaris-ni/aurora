# CHG-168 Button 内容模型与视觉档位：图标槽 / variant 轴 / 文字色换源 / 字重与尺寸档

| 字段 | 值 |
|:---|:---|
| 变更编号 | CHG-168 |
| 提出日期 | 2026-12-12 |
| 当前状态 | 已提议 |
| 关联需求 | 无 |
| 影响面 | `include/aurora/widget/button.h`（`ButtonProps` 新增五行：`variant` / `size_tier` / `font_weight` / `leading_icon` / `trailing_icon`；新增枚举 `ButtonVariant` / `ButtonSizeTier` 与值类型 `IconSlot`；`on_color` 行由值件改为来源件并新增 `set_on_color(ReadOnlyState<Color>)`；`color` / `on_color` / `disabled_color` / `padding` / `font_size` 五行的回落点改派生档）、`src/aurora/widget/widgets_paint.cpp`（`Button::on_paint` 拆出图标槽绘制与内容盒、`paint_border` 收生效色与线宽）、`include/aurora/widget/icon_widget.h`（`IconButton::accessibility_role()` 覆写）、`aurora_api.json`（`Button` 属性表与新枚举段）、`tools/include/known_enums.h` 与 `tests/integration/itest_known_enums.cpp`（两枚新枚举入登记表、`IconSlot` 归值对象档）；**不改** `Button` 的「叶控件 + 单行内容」模型（`children_policy` 仍为 `"none"`），不改 `Painter` / 布局 / 事件既有语义 |

## 动机

1. **缺口是内容模型与视觉档位，不是交互骨架**：`Button` 的点击 / 禁用 / 悬停 / 按下 / 焦点环 / 键盘激活 / UIA 角色与 `Invoke` 动作 / 序列化 / `describe` / Inspector 热回写都已具备，缺的只有两块——内容侧没有图标槽（`on_layout` 只算「文字实测 + padding」，`on_paint` 只有背景 / 描边 / 文字三段），视觉侧没有档位轴（只有单一 `color` 与 `border_*`，做 tonal / ghost 只能每个调用点 `set_color(常量)`，语义丢在调用点里，schema 与 `describe` 都表达不出来）。

2. **图标槽不必容器化**：`icon::paint_icon_data(p, box, data, color, optical_bias)` 已是公开绘制通道，`Icon::on_paint` 本身就只是这一行调用，叶控件直接调即可。容器化（`Button(child)`）会推翻「单行内容 + 叶控件」模型，牵动 `children_policy`、命中 / 焦点链、序列化树与 18 型双模 API 的既定形态，成本与收益不成比例。

3. **档位轴用枚举行走属性表原生面**：`props.h` 的 `EnumPropCodec` 使 `enum_names()` 自动进 schema，serialize / `describe` / Inspector / 反序列化校验全部免费。取名对齐 Material 3 的原生分档（`Filled` / `Tonal` / `Outlined` / `Text`），比项目自造的 tone 名更可移植；`Text` 即项目现有的 ghost 语义。

4. **文字色必须能换源**：本项目切明暗是「只重绘、不重建树」，`on_color` 一旦表态就会冻在构图时的色值；而 `color` 行早已是来源行。同一控件上两行不对称，对外一致性上必须补齐。

5. **尺寸档消除四连**：设计稿按钮是 32dp 高 / 14dp 左右内边距 / 8dp 圆角 / 500 字重，现状缺省是 `spacing.large/small` + `shapes.small`，每个调用点都得 `set_padding` + `set_corner_radius` + `set_min_height` + `set_font_size` 四连。给一枚 `size_tier` 行，回落点按档取主题档，调用点只表态一次。

## 变更内容

### 图标槽（`leading_icon` / `trailing_icon`）

1. 新增值类型 `IconSlot{name, data, size, gap}`：`name` 是 `IconRegistry` 的语义名，`data` 是代码侧 `IconData` 字面（优先），`size` = 0 时按字号高度兜底，`gap` = 0 时按 `theme.spacing.small` 兜底。两行都是常量档行（缺省空槽），`PropCodec<IconSlot>` 与类型同处一个头就地登记（`divider.h` 的 `Orientation` 是同一先例）；`data` 与 `Icon` 控件同口径**不入 JSON**（代码侧字面不可序列化）。
2. 度量计入图标：自然宽 = 文字实测 + 左右内边距 + 前槽（边长 + 有文字时的间距）+ 后槽；自然高 = max(文字高, 非空槽边长) + 上下内边距。
3. 绘制按「整组居中」：前槽 / 文字 / 后槽作为一个整体在盒内水平居中——无图标时组宽就等于文字宽，落点与迁移前逐位相同；空 `label` + 单槽即得「图标钮」形态（槽自身居中）。
4. 图标按装饰处理，不进 `accessibility_label()`（现状只回 label），着色取本帧生效文字色（含禁用档）。槽解析失败（语义名未注册）记 `AURORA_LOG_WARN` 并跳过该槽，不画占位、不崩溃。
5. `paint_label` 的首个 `Rect` 形参语义由「按钮区域」改为「标签盒」：无条件时传 `bounds`，有槽时传槽间剩余盒；文字仍在该盒内居中，故无图标档像素不变。`paint_border` 增两枚形参（本帧生效边框色与线宽），与 `paint_background` 收 `radius` 的理由同构——同帧只解一次，背景与描边不分叉。

### 档位轴（`variant`）

新增枚举 `ButtonVariant{Filled, Tonal, Outlined, Text}`，缺省 `Filled`，五行回落点随档派生：

| variant | 底色回退 | 文字色回退 | 描边 |
|:---|:---|:---|:---|
| `Filled` | `roles.primary` | `roles.on_primary` | 无 |
| `Tonal` | `roles.surface_container_high` | `roles.on_surface` | 无 |
| `Outlined` | 透明 | `roles.primary` | `roles.outline_variant`（线宽 1dp） |
| `Text` | 透明 | `roles.on_surface_variant` | 无 |

禁用档底色同规则：`Filled` / `Tonal` 取 `roles.surface_container_high`，`Outlined` / `Text` 取透明（无底可灰化）。`border_color` / `border_width` 仍是常量档行：`Outlined` 只在两行**均未表态**时回落主题描边，任一行表态即按用户值（表态优先的两态语义不因档位而破）。

### 文字色换源

`on_color` 行字段由 `std::optional<Color>` 改为 `std::optional<ReadOnlyState<Color>>`，新增 `set_on_color(ReadOnlyState<Color>)`；序列化 / 反序列化 / Inspector 热回写随之与 `color` 行同款（反序列化写穿当前源，不拆绑）。

### 收口项

1. `font_weight` 行 + `set_font_weight(FontWeight)`（另收 `int` 便捷重载，与 `Text` 同口径）；`effective_font` 把它折进 `Font::weight`。缺省 `Normal`，既有像素不变。
2. `size_tier` 行：`ButtonSizeTier{Small, Medium}`，缺省 `Medium`。`Medium` = 现状档（`spacing.large/small`、`type_scale.body_medium`）；`Small` = `spacing.medium/small`、`type_scale.body_small`。键名不取 `size`——`ButtonProps::size()` 会与 `Widget::size()` 在读件重载集里冲突。
3. `IconButton::accessibility_role()` 覆写为 `AccessibilityRole::Button`：AI-023 的根因是 `type_name()` 叫 `IconButton` 导致推断回落 `Generic`，一行覆写即让图标钮在 UIA 里成按钮而非 pane。

## 验收判据

- `utest_button` 补：图标计入自然宽 / 高（含 `gap` 只在有文字时加）、`variant` 四档底色与文字色取主题角色、`Outlined` 未表态时取 `roles.outline_variant` 且显式表态优先、`set_on_color(ReadOnlyState<Color>)` 换源后外部 `State` 推送即生效、空 `label` + 单槽的度量与绘制不崩、新行序列化键只在表态时出现且往返等价。
- 既有像素锚点不变：无图标、`Filled`、`Medium`、`Normal` 四缺省下 `utest_button` / `utest_widgets_paint` 全绿（默认圆角 6、内边距 12/6、字号 14、底色 blue、文字 white 逐项保持）。
- `cmake --build build --target aurora_api_json` 后 `check_api_schema_sync` 绿：`Button` 条目出现五行新属性、`variant` / `size_tier` 带 `enum` 列表、两枚新枚举进 `known_enums` 且 `itest_known_enums` 覆盖率腿不新增未登记类型。
- `check_code_doc_sync` / `check_doc_comments` / `check_naming_conventions` / `format-check` 绿。
- `IconButton` 的语义角色在 UIA 侧实测为 Button（结构断言：`accessibility_role() == AccessibilityRole::Button`）。

## 回写落点

- `codespec/specification/04-widget.md`：§3.2 的 `Button` 属性行（现表已过期：写 `corner_radius` 默认 6dp、setter 名 `background()` / `text_color()`，与头文件现状不符），以及 §4.1 主题回退表的 `Button` 行与 §4.3 绘制钩子表的 `paint_border` / `paint_label` 形参说明。
- `codespec/GUIDELINE.md`：自定义按钮的钩子速查段同步 `paint_border` 形参。
- 仓库根 CHANGELOG.md：`Unreleased / Added` 记新增能力，`Unreleased / Breaking` 记 `paint_border` / `paint_label` 形参变化与 `on_color` 行形状变化，并给迁移句子。
- `codespec/specification/07-environment-modifier.md`：`Button` 的 `default_value` 令牌串改由派生档发出后的描述口径（若该节有逐行清单）。
