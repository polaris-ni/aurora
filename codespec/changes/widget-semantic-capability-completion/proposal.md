# CHG-169 控件语义能力补齐：角色自声明、本地化展示属性、列表原语与浮层交互

| 字段 | 值 |
|:---|:---|
| 变更编号 | CHG-169 |
| 提出日期 | 2026-12-12 |
| 当前状态 | 已提议 |
| 关联需求 | SPEC.FEAT.APP.NATIVE-MENU-BAR.001 |
| 影响面 | `include/aurora/core/accessibility.h`（`default_actions` 不变、不扩角色枚举）、`include/aurora/core/a11y_types.h`（`selected` 从预留位转有生产者）、`include/aurora/widget/a11y_tree.h`（模态子树内部裁剪、动作钩子优先、labelled_by 引用降级）、`include/aurora/widget/widget.h` 与 `src/aurora/widget/widget.cpp`（角色/动作/状态钩子、模态声明、tooltip 声明态、统一焦点环）、`include/aurora/widget/dialog.h`、`include/aurora/widget/popup.h`、`include/aurora/widget/dropdown.h`、`include/aurora/modifier/modifier.h`（tooltip 声明态读取口 + 词条重载）、`include/aurora/theming/control_metrics.h`、`include/aurora/app/menu.h` 与 `include/aurora/app/native_menu_bar.h` 及两座原生桥实现与 `src/aurora/window/detail/menu_bar_translate.{h,cpp}`（菜单标题词条投影）、`include/aurora/widget/tab_bar.h`、`include/aurora/widget/menu_bar.h`、`include/aurora/widget/toast.h`、`include/aurora/widget/chip.h`、`include/aurora/widget/stepper.h`、`include/aurora/widget/radio_spin.h`、`include/aurora/widget/segmented_control.h`、`include/aurora/widget/expansion_panel.h`、`include/aurora/widget/command_palette.h`、`include/aurora/widget/text_input.h`、`include/aurora/widget/form.h`、`include/aurora/widget/button.h`、`include/aurora/widget/icon_widget.h`、`src/aurora/widget/icon_widget.cpp`、`codespec/specification/04-widget.md`；新增公共头 `list_tile.h` / `nav_item.h`（置于 `include/aurora/widget/` 下）与对应 unit/integration 用例、schema 刷新。不改 `Painter`、栅格后端、事件派发快捷键匹配主链；CHG-167 的 locale 注入面与 CHG-168 的 Button 内容模型不重复实现 |

## 动机

1. **角色与焦点仍靠类型名猜。** `Widget::accessibility_role()` 默认走 `infer_accessibility_role(type_name())` 白名单；当前仅五张图表与 `IconButton` 自声明角色，另有 12 型控件落 `Generic`。`Dialog` / `Popup` 虽已压焦点作用域，但语义树没有模态边界，读屏仍可遍历遮罩后内容。`IconButton` 自绘焦点环而基类统一环默认开启：键盘到达时双环；指针到达时基类按 `focus_arrival` 抑制、只剩自绘环。
2. **展示文字在设置/构造时刻冻结。** `Icon` / `IconButton` 的词条语义标签、`RadioGroup` / `SegmentedControl` / `ExpansionPanel` / `TextInputProps` 的词条文本均当场用 `default_catalog()` + `Locale{}` 解析成 `std::string`。CHG-167 已提供 locale 协商与词表注入，但控件侧仍缺「持有词条、布局/绘制期解析、无障碍名与展示同源」的属性形态。`Form::LocalizedValidator` 的缺口不同：它本就返回 `LocalizedString` 并在 `validate()` 时解析，问题是固定用默认目录与 `Locale{}`、且语言切换后不自动重验。
3. **缺列表行原语与稳定的选项语义。** 侧栏 / 列表行由下游自绘（图标 + 主文 + 次文 + 尾部 + 选中态），无障碍角色与布局规则无法复用；选项控件只回下标，词表化选项无法把 key 交回业务层。`AccessibilityState::selected` 明写「预留位、当前无生产者」，选中态无法被读屏感知。
4. **浮层仍要调用方手算屏幕坐标。** `Popup::open_at(Point)` 只收全局点，没有相对控件锚点与离屏翻转 / 夹取；打开时也不默认聚焦子件（框架已有四向 `move_focus` 与派发器转交，缺的只是「打开即聚焦首个可聚焦子件」）。`tooltip(text)` 只产生浮层文本，且对外只有 `active_tooltip()`——首个**已可见**提示；读屏用户不悬停则永远无名。
5. **度量令牌空转与文档漂移。** `ControlMetrics::control_height` 在三套主题预设里被赋值，却无控件读取；`04-widget.md` 的双模清单仍写 18 型，漏已用 `props_descriptor` 的 `ToolBar` / `StatusBar`，头部与表格的「75 / 76 个 widget」也会随两个新原语失真。

CHG-167 与 CHG-168 已落地的 locale 协商、词表注入、Button 图标槽 / variant / 字重 / 尺寸档 / 文字色换源与 `IconButton` 角色覆写属于已完成项；`CommandPalette` 的占位符三档优先级与 `refresh_localized_texts(ctx)` 亦已完成。本提案只引用其机制，不重复实现。关联需求限于菜单标题词条外溢到原生桥的部分（须守 `SPEC.FEAT.APP.NATIVE-MENU-BAR.001` 的单一真源契约）；其余补齐项无对应单列需求，按命名一致性与合理默认值两条既有口径兑现，不新造需求 ID。

## 变更内容

### 角色、动作、焦点与模态

1. **不扩 `AccessibilityRole`（保持现有 13 值）。** 由控件覆写 `accessibility_role()` 自声明，逐控件映射与理由：`TabBar` → `List`（同层页签，子项经 `ListItem`）、`MenuBar` → `List`、`BottomNavBar` → `List`、`SegmentedControl` → `List`、`Chip` → `Button`、`ExpansionPanel` → `Button`、`Dropdown` → `Button`、`Stepper` → `Button`、`ToastHost` → `Text`、`CommandPalette` → `Dialog`、`ListTile` / `NavItem` → `ListItem`、`Skeleton` 与 `Dismissible` **保持 `Generic` 且覆写 `accessibility_is_semantic()` 返回 false**（前者纯装饰占位，后者是手势包装、语义在子件，裁掉包装节点不裁子树）。`IconButton` 已有 `Button` 覆写，保留。映射取「已有枚举中最接近者」，不引入 `Tab` / `Menu` / `Alert` / `ComboBox` / `Disclosure` 等新值，`04-widget.md` 记录降级理由；如将来确需新枚举，另案同步 `default_actions` 的 `default:` 兜底与四桥/ARIA 映射，不在本案。
2. **焦点环只删自绘、不增覆写。** `IconButton` 删除 `icon_widget.cpp` 中的自绘 `draw_rect(... roles.focus_ring)`，不覆写 `wants_focus_ring()`（基类恒 true），统一走基类环。**行为变更**：指针到达获焦时基类按 `focus_arrival != Pointer` 抑制环，故不再画环；键盘 / 程序化到达仍画环，双环消失。因未新增覆写者，`05-event-navigation.md` 中「当前唯一覆写者是 `TextInput` 与 `RichTextEdit`」保持成立，在该处补记本次行为变更。
3. **模态语义走建树期内部裁剪，不新增公共字段。** `Widget` 增 `set_accessibility_modal(bool)` / `is_accessibility_modal()`（仅影响语义树投影，不改命中与焦点规则）；`a11y_tree.h` 用文件内谓词递归判断子树是否含模态节点，`Dialog::show()` 置位、`close()` 清位，建树时含模态节点的子树按既有 `apply_semantic_pruning` 同构方式裁去模态节点之外的兄弟分支。`AccessibilityNode` **不增** `modal` 字段，四套桥（win32_ua / macos_ax / atspi / aria）零改动。被裁子树中的 `labelled_by` 引用在整树建好后的 `apply_labelled_by_relations` 阶段按现有缺失目标路径降级并出诊断，不静默产出空名。
4. **动作与状态有生产链。** `Widget` 增虚钩子 `accessibility_actions() const -> AccessibilityAction`（默认回落 `default_actions(accessibility_role())`），`build_accessibility_node` 改以该钩子填 `node.actions`；`ListTile` / `NavItem` 覆写为 `Focus | Click | Select`，覆写 `accessibility_state()` 填 `selected`，覆写 `perform_accessibility_action()` 消费 `Select` 并切换选中；同步把 `a11y_types.h` 中 `selected` 的「预留位、无生产者」注释改为生产者清单。AT-SPI / UIA / AX / ARIA 四桥对 `Select` 的既有消费路径保持不变、四桥本身零改动；新钩子的唯一调用点在 `build_accessibility_node`。
5. **无障碍名与展示同源。** 词条型展示属性在布局与绘制期把 `resolved_xxx(ctx)` 落进缓存；`accessibility_label()` 等无 ctx 钩子优先读缓存，未布局时按默认目录与 `Locale{}` 现场解析（沿用 `Button` 的既有口径）。`TextInput::accessibility_label()` 现直接返回 `placeholder()`，改读同一份缓存，避免无障碍名退回默认 locale。
6. **tooltip 有声明态读取口。** `Modifier` 增 `declared_tooltip()` 返回 `tooltip()` 写件时的原文（不依赖可见计时），并补 `tooltip(LocalizedString)` 重载；`Widget::accessibility_label()` 在无显式标签时回落到声明态 tooltip（而非 `active_tooltip()`），tooltip 仍保持独立浮层语义且词条随 locale 重解析。`Icon` / `IconButton` 的 `accessibility_is_semantic()` 判定须同时考虑显式标签与声明态 tooltip，避免兜底名命中却被剪枝。

**Dialog 键盘分工**：`set_on_close` 是关闭通知、`close()` 末尾调用，语义不变；新增 `set_on_dismiss(std::function<void()>)` 表达「用户取消」。Esc 调 dismiss 回调后**自动** `close()`（后者仍触发 on_close），无 dismiss 回调时直接 `close()`；遮罩点击保持「吸收但不关闭」，宿主显式接线才关闭。全库无「默认按钮」标记，故不自动推断「首个默认动作按钮」：新增 `set_default_action(std::function<void()>)` 由宿主显式登记，Enter 仅在显式登记后触发一次并标记消费。

### 本地化展示属性与选项键

1. **统一机制**：展示属性由 `LocalizedString` 持有，布局/绘制期经 CHG-167 的 `MessageCatalogProvider` 与 `Locale` 解析，按上节缓存口径供无 ctx 钩子复用；保留既有 `std::string` / `const char*` 便利重载，写入时转成字面 `LocalizedString`，调用点源码不变。涉及 `Tab::label`、`Menu::title`、`ToastHost` 文本、`Chip` 标签、`StepperStep` 文案、`Dialog` 标题与消息、`Dropdown` 选项与占位符、`CommandPalette` **仅补占位符的 ctx 解析缺口**（三档优先级与 `set_placeholder_key` / `refresh_localized_texts` 保留，不重复建设）、`TextInputProps::placeholder`、`Icon` / `IconButton` 语义标签、`Form` 验证器消息（改为按注入 provider/Locale 解析，并在 locale 变化时由宿主触发重验）。
2. **菜单标题的词条化须贯通单一真源**：`Menu` / `MenuItem` 被自绘 MenuBar、上下文菜单、SystemTray 与 `MenuModel` 投影共用，并经 Win32 `HMENU` / macOS `NSMenu` 桥渲染。词条在 `Menu` 数据层持有，投影到 `MenuModel` 时按当前 locale 解析，两座原生桥与自绘路径读同一份解析结果；遵守 `SPEC.FEAT.APP.NATIVE-MENU-BAR.001` 的「不建平行菜单 API」，`06-app-platform.md` §8.4 补词条投影口径。
3. **选项控件按真实入口逐个补 key**（不虚构统一回调）：`TabBar::set_on_change(int)`、`RadioGroup::set_on_change(int)`、`SegmentedControl::set_on_change(int)`、`Dropdown::set_on_change(int)` 之外各增 `set_option_keys(vector<string>)` 与 `set_on_change_key(fn(key, index))`；`BottomNavBar::set_on_select(int)` 增对应 `set_on_select_key(fn(key, index))`；`MenuBar` 无统一 `on_change(int)`，点击经 `MenuItem::on_click` 逐项派发，故改为给 `MenuItem` 增稳定 key 字段并把 key 传入其点击回调，不新增菜单级回调。未显式给 key 时回落到词条规范名，字面文本退化为原串；旧回调签名与顺序保持不变，语言切换只改展示文本、回调 key 不变。
4. 序列化仍只写可序列化的字面 / 词条形态，代码侧图标数据与回调不入 JSON；locale 切换后由绘制 / 无障碍路径重新解析，不整树重建。

### 列表原语与浮层交互

1. 新增 `ListTile` 与 `NavItem`：图标、主文、次文、尾部文本、选中态五个语义槽；角色、动作、状态按上文第 1/4 条自声明。两者只做布局与语义，不做数据源与选择算法。二者提供 `describe_static` / `serialize_props` 并进控件注册表与 schema，但用私有字段 + setter 形态（与 `Dropdown` / `Chip` 同类），**不进继承式 `*Props` 双模清单**。
2. `Popup` 增 `open_anchored(const Widget *anchor, PopupAnchor edge, Point offset)` 与四值 `PopupAnchor` 枚举（上下 × 起止边）：锚点身份不存裸指针：锚点控件经 `Node` 的 `shared_ptr` 共享所有权持有，以 `std::weak_ptr<Widget>` 记录身份，Expired 时退化为打开时求得的全局点、不悬垂；`window_bounds()` 返回 `std::optional<Rect>` 且以 `has_measured_` 区分「从未布局」，未测量时退化为不翻不夹，已测量才在布局期按 `MediaQuery` 视口做优先方向 / 离屏翻转 / 夹取。锚点关系只影响本次打开时的坐标求值，不逐帧跟随，从而避免「内部算全局坐标」与「布局期翻转」互相覆盖；JSON 仍只存 `anchor_x` / `anchor_y`，锚点关系不入序列化，反序列化后为普通全局点。`open_at` / `open_anchored` 统一改用 `resolve_focus_manager(*this)` 取宿主实例（与 `Dialog` 一致）。两者都把首个可聚焦子件设为默认焦点；方向键迁移复用既有 `FocusDirection` / `move_focus` / 派发器转交，不新增派发主链。
3. `Dropdown` 在现有单选面旁增三个正交开关 `set_multi_select(bool)` / `set_searchable(bool)` / `set_row_builder(fn)` 与 `selected_keys()`：三者缺省关闭时行为逐位不变。多选时 `on_change(int)` 仍按既有语义回传最近一次点选的下标，`selected_index` 与新增的 `selected_keys` 序列化键并存（单选时两键一致，多选时 `selected_index` 仅作最近项且不再要求 < 选项数，原不变量收窄到单选分支）；搜索只过滤显示行、回调下标仍为数据源下标；`row_builder` 只提供行内容绘制，行盒几何、命中与焦点链仍由 Popup / 列表自身决定，回调改行尺寸的能力不开放。

### 度量令牌与文档

1. `ButtonProps::min_height` 派生回落按 `size_tier` 读 `controls.control_height` / `controls.control_height_small`；`TextInput` / `Dropdown` / `SegmentedControl` 的盒高常量改读同一令牌。注意 `min_height` 现为无 ctx 静态回落、读件无参，改读主题令牌后读件须带 ctx、描述符 `type` / `default` 与 schema golden 随之变化，属显式 API 形态变更；显式表态仍优先。
2. `04-widget.md` 双模清单补 `ToolBar` / `StatusBar`（共 18 → 20 型），注明 `ListTile` / `NavItem` 走注册表但非双模形态；同步头部头文件计数（75 → 77）与 §表格中「第 75 / 76 个 widget」编号；补角色降级映射、浮层锚点 / 放置 / 默认焦点、选项 key 回调、本地化展示属性与 tooltip 声明态的契约；`05-event-navigation.md` 补焦点环行为变更与浮层默认焦点 / 模态对话框键盘口径；`06-app-platform.md` §8.4 补菜单词条投影。

## 验收判据

1. 构件与门禁：LLVM 构建目录下增量构建通过；`check_change_proposals`、`check_codespec_xref`、`check_code_doc_sync`、`check_naming_conventions`、`check_api_budget`、`check_platform_macros`、`check_doc_comments`、`check_manual_test_format`、`check_api_schema_sync`、`check_gen_api_merge`、`check_umbrella_header`、`check_arch_module_map`、`check_core_layer_boundary` 全绿；新公共头进伞头清单；`PopupAnchor` 作为公共可枚举 API 入 `known_enums.h` 唯一登记表并在 `itest_known_enums.cpp::enum_anchors()` 补编译期锚点（该文件已是单表 SSOT，四消费方共用，不存在四处手抄表）；新属性进 schema 与 golden，刷新 `aurora_api.json` 后比对无漂移。
2. 角色与焦点：语义树用例按逐控件映射表断言 12 型不再落 `Generic`，并断言 `Skeleton` / `Dismissible` 仍非语义；`IconButton` 键盘到达帧有且只有基类环（`focus_ring_shown()` 为真、无自绘），指针到达帧无环；`Dialog` 打开后语义树只含模态子树，被裁子树的 `labelled_by` 目标产生一条可预期降级诊断，Esc 触发一次 dismiss 且自动 close（on_close 一次）、Enter 仅在显式登记后触发一次、遮罩点击不触发 dismiss。
3. 动作与状态：`ListTile` / `NavItem` 节点 `actions` 含 `Select` 且 `selected` 位随选中变化，调用 `perform_accessibility_action(Select)` 后状态翻转；无 ctx 钩子读到的无障碍名与注入 locale 的展示文本一致，未布局时按默认 locale；至少一处变异自证：把展示解析点改回设置时刻求值，对应用例必须转红。
4. i18n：对每类展示属性注入两种 locale 的目录，切换后不重建控件即可读到新文案；选项回调在切换前后返回同一 key；`Menu` 标题经 `MenuModel` 投影到自绘与两座原生桥后三处文本一致；`CommandPalette` 占位符三档优先级不回归。
5. 浮层与列表：`Popup` 在靠近窗口右下角打开时断言投影盒完全落在 `MediaQuery` 视口内且出现在锚点上方 / 左侧；未提供 `MediaQuery` 时断言不翻不夹；销毁锚点后调用不崩溃；用例断言默认焦点落在首个可聚焦子件、方向键迁移复用既有 `move_focus`。`ListTile` / `NavItem` 断言主文为无障碍名、选中态映射 `Select`。`Dropdown` 多选 / 搜索 / 自定义行各自有独立用例，搜索回调下标为数据源下标，关闭三档能力时旧用例逐位不变。
6. 度量与文档：改主题 `control_height` 后 `Button` 派生 `min_height` 与 `TextInput` / `Dropdown` / `SegmentedControl` 自然高均按令牌变化，显式 `min_height` 不受影响；`04-widget.md` 双模清单条目与继承式 `*Props` 形态双向一致（20 型），`ListTile` / `NavItem` 则出现在控件注册表与 schema（78 型）中。
7. 增量 tidy：只扫改动 TU，零 finding；`format-check` 输出 `non-conforming : 0`。

## 回写落点

- `codespec/specification/04-widget.md`：双模清单补 `ToolBar` / `StatusBar` / `ListTile` / `NavItem` 并改计数与 widget 编号；补角色降级映射、选项 key 回调、本地化展示属性、tooltip 声明态与 Dropdown 三开关契约。
- `codespec/specification/05-event-navigation.md`：补焦点环行为变更（指针到达不再画环）、浮层默认焦点与模态对话框 Esc / Enter 口径、动作钩子与 `Select` 消费路径。
- `codespec/ARCHITECTURE.md`：补语义树模态裁剪与动作/状态钩子归属，明确不扩角色枚举与四桥零改动的边界。
- `codespec/specification/07-environment-modifier.md`：补 `control_height` 被四控件消费的落点、读件带 ctx 的形态变更与显式表态优先规则。
- `codespec/specification/03-layout-render.md`：补 Popup 相对锚点求全局坐标与离屏翻转 / 夹取的几何口径、弱句柄与未测量退化规则。
- `codespec/specification/06-app-platform.md` §8.4：补 `Menu` 词条经 `MenuModel` 投影到自绘与 Win32 / macOS 原生桥的单一真源口径（关联 `SPEC.FEAT.APP.NATIVE-MENU-BAR.001`）。
