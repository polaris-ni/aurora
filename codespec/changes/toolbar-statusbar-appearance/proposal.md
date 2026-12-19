# CHG-166 工具栏 / 状态栏迁移属性表并补外观表态（背景、描边、内边距）

| 字段 | 值 |
| :--- | :--- |
| 变更编号 | CHG-166 |
| 提出日期 | 2026-12-08 |
| 当前状态 | 已提议 |
| 关联需求 | 无 |
| 影响面 | `include/aurora/widget/toolbar.h`（新增 `ToolBarProps` / `StatusBarProps`，两者迁到属性单一声明形态：`bar_height` / `gap` / `padding` / `background_color` / `divider_thickness` / `divider_color` 六行，`padding` 由横向标量改 `EdgeInsets`；默认几何与外观改设计稿口径，绘制改读行、布局改读四边内边距）；`tests/unit/utest_toolbar.cpp`（属性表计数、默认值、四边内边距与内容带居中、链式写件、序列化「只写已表态」与三处像素断言）；`aurora_api.json`（两型各 +3 行、`padding` 类型与默认形态变化，需 `aurora_api_json` 目标刷新）；`codespec/specification/04-widget.md`（`ToolBar` / `StatusBar` 两行说明）；`CHANGELOG.md`（`Breaking` / `Changed` 各一条） |

## 动机

1. **两栏的外观在控件内部写死，库外无法表达**：`ToolBar::on_paint` 恒以 `roles.surface_container_low` 铺底、在底边画 1dp `roles.outline_variant`；`StatusBar::on_paint` 同形但在顶边画。调色、去线、加粗都没有入口——`Modifier{}.background()` 画在控件自己的盒里，先于（且被）`Container::on_paint` 的子项绘制覆盖，改变不了这两笔内部绘制。缺口复现即 `au::ToolBar{...}.set_bar_height(48)` 在任何主题下都带分隔线。
2. **内边距只有一半可表达，且纵向根本没入口**：`ToolBar` 的 `padding` 是「仅横向」的标量，只在 `describe_static` / `serialize_props` 里出现，**没有写件**（只能经 JSON 抵达）；`StatusBar` 的 `padding_` 连属性键都没有，`descriptor` 与序列化都不发它。设计稿的 `padding: 0 12px` / `2px 16px 10px` 因此无法从代码侧表达，状态栏上下不对称的 2/10 更是连模型都没有——旧实现一律整栏居中。
3. **与设计稿口径不符**：设计稿的 `.toolbar` 取 `var(--surface)`、`height: 48px`、`gap: 8px`、`padding: 0 12px`、无 border；`.statusbar` 取 `var(--surface)`、`height: 34px`、`gap: 16px`、`padding: 2px 16px 10px`、无 border。现默认值（`surface_container_low` + 1dp 描边 + 40/24 高 + 4/12 间距 + 6/8 横向内边距）在七处都与设计稿相反，且不是「差一个常量」——背景色与描边在绘制路径里是硬编码的两笔，不改绘制路径就无法对齐。
4. **顺带补齐两型的属性面形态**：两型今天都是手写 `describe_static` + 手写 `serialize_props` / `deserialize_props` 的非表形态，`bar_height` / `gap` / `padding` 三处读件分别散在成员函数里，新增四行会让「字段 / 描述符 / 序列化」三处手抄的漂移面继续扩大。按属性单一声明口径迁移后，六行只在表里声明一次，读件形状由回落点形态决定，序列化自动「只写必填行与已表态行」。

## 变更内容

1. **新增两个属性类**（`ToolBarProps` / `StatusBarProps`，均 `public AbstractProps<自身>`），六行同序：`bar_height`（布局 + 绘制）、`gap`（布局）、`padding`（布局）、`background_color`（绘制，回落 `roles.surface`）、`divider_thickness`（绘制，回落 0 = 不画）、`divider_color`（绘制，回落 `roles.outline_variant`，`requires_prop("divider_thickness")`）。常量档回落点分别给出 `bar_height_default` / `gap_default` / `padding_default` / `divider_thickness_default`，活令牌两行直接 `.fallback<&ColorRoles::surface>()` / `.fallback<&ColorRoles::outline_variant>()`。
2. **两栏默认几何与外观全改设计稿口径**：`bar_height` 40 → 48 / 24 → 34，`gap` 4 → 8 / 12 → 16；`padding` 由「横向标量 `float`」改为 `EdgeInsets`，默认 `ToolBar` `{left 12, top 0, right 12, bottom 0}`、`StatusBar` `{left 16, top 2, right 16, bottom 10}`（设计稿的 `0 12px` 与 `2px 16px 10px`）；背景回落由 `surface_container_low` 改 `surface`；边线由「恒画 1dp」改「`divider_thickness` 默认 0，不画」——要旧观感就 `.set_divider_thickness(1.0F)`。
3. **绘制改读行，布局改读四边**：`ToolBar::on_paint` 先 `fill_rect(bounds, background_color(ctx))`，再在 `divider_thickness() > 0` 时沿底边画该厚度的 `divider_color(ctx)` 条；`StatusBar` 同形，条贴顶边。厚度在绘制期夹到 `[0, bounds.height]`（栏高小于声明厚度时不越界）。布局期横向起点读 `padding().left`、尾项右对齐读 `padding().right`、子项间距读 `gap()`；**垂直居中改在「栏高 − 上下内边距」的内容带内进行**（`y = top + (band − 子高)/2`），子项测量上限同取 `band`——这是状态栏 2/10 不对称内边距能真正生效的判据。
4. **控件本体接线**：两型改 `class ToolBar : public Container, public ToolBarProps`（属性基类置末位），每个非转调构造尾部 `bind(*this)` 一次；`describe_static` 改 `props_descriptor("ToolBar")` 再补 `children_policy` / `examples`；`collect_signals` / `serialize_props` / `deserialize_props` 各一行转调 `collect_prop_sources` / `props_serialize` / `props_deserialize`。
5. **写件保留原降级语义**：`set_bar_height(<=0)` 仍落回默认栏高、`set_gap(<0)` 仍钳 0；新增 `set_padding(EdgeInsets)` 对四边各自负值钳 0（写入即生效，读件不回读越界值）、`set_divider_thickness(<0)` 钳 0。撤表态（回到主题 / 默认）走 `clear(ToolBarProps::background_color_row())` 一类行选择，不发 `reset_*` 具名件。
6. **不做**：不改 `Container` / `Widget` 的绘制与命中；不给两栏加圆角、投影或渐变（设计稿无此项）；不动 `recipes.h` 的 `toolbar()` 配方（它是 `Row` + `Modifier` 的组合，与框架控件语义无关）；不引入「按子项基线对齐」的新几何（设计稿未要求）。

## 验收判据

1. `ninja -C build aurora_test_runner` 通过；`utest_toolbar`、`utest_recipes`、`utest_containers`、`itest_default_construct`、`itest_api_json_integrity`、`itest_codegen_matrix`、`itest_to_code` 全绿；`utest_toolbar` 的几何断言按本批明写的设计稿默认值（48/34、8/16、四边内边距）更新，其余套件不需改。
2. 新增用例全绿：(a) `toolbar_appearance_follows_theme_and_dividers`——默认 `background_color(ctx)` 等于 `inherit_theme(ctx).roles.surface`（明暗两档互不相等）、`divider_thickness() == 0`、底边末行与底色同值；`.set_divider_thickness(1.0F)` 后该行为 `roles.outline_variant`，`StatusBar` 同形但取首行；(b) `toolbar_defaults_and_chained_setters`——两型默认 `48/8/{12,0,12,0}` 与 `34/16/{16,2,16,10}`，链式写件生效，非正值降级与四边负值钳 0；(c) `toolbar_json_roundtrip`——默认序列化不含 `padding` / `background_color` / `divider_thickness` / `divider_color`，写入后各键出现且往返读值不变；(d) `toolbar_padding_writer_moves_first_child`——`.set_padding({left 20, top 4, bottom 4})` 后首子项 `x == 20`、`y == 4 + (40 − 子高)/2`；(e) `statusbar_layout_tail_right_aligned` / `statusbar_single_child_left_aligned`——尾项右缘 `== w − 16`，`y == 2 + (22 − 子高)/2`；(f) `statusbar_padding_writer_restores_symmetric_centering`——四边全 0 后回到整栏居中。
3. `aurora_api.json` 由 `aurora_api_json` 目标刷新后 `check_api_schema_sync` 绿；两型的 `properties` 键序为 `bar_height` / `gap` / `padding` / `background_color` / `divider_thickness` / `divider_color`，`padding` 的 `type` 为 `EdgeInsets`、`json_type` 为 `object`、`default` 为四键对象，`background_color` / `divider_color` 的 `default_value` 为 `"theme.surface"` / `"theme.outline_variant"`。
4. `check_props_table_coverage`、`check_no_optional_in_public_signature`、`check_widget_bind_pattern`、`check_doc_comments`、`check_naming_conventions`、`check_api_budget`、`check_change_proposals`、`check_codespec_xref`、`check_code_doc_sync` 全绿；`check_no_theme_color_literals` 对 `toolbar.h` 零新增（两栏绘制不再出现数字色构造式）。
5. `clang-format` 对改动头文件零差异、增量 `clang-tidy` 零 findings。
6. 未测腿如实记：MSVC 与 wasm 两腿本机未跑（本批只动头文件与单测，风险限于模板实例化，仍按项目口径标未测）。

## 回写落点

- `codespec/specification/04-widget.md`（§3.6 控件表的 `ToolBar` / `MenuBar` / `TabBar` 行与 `StatusBar` 行：六行属性、默认外观口径、分隔线默认不画）
- 版本记录落仓库根的 CHANGELOG（`[Unreleased]` 的 `Breaking` 一条 + `Changed` 一条）；该文档不属 codespec 树，按 AGENTS.md 硬规则不列为回写落点。
- `codespec/specification/07-environment-modifier.md`（§5.1 消费面：`roles.surface` / `roles.outline_variant` 的消费点表若逐控件登记了工具栏，按本批改后的读点复核）
