# Aurora Demo 补全计划总纲（审查修订版）

> 状态：已审查修订，待审定
> 审查依据：逐项对照 `aurora_api.json`、公共头文件与 `src/aurora/` 源码、`tools/check/` 门禁脚本、`CMakePresets.json` 与 CI 工作流，以及 `codespec/manual-test/` 25 份人工测试文档交叉核对完成。

## 1 目标与范围

### 1.1 目标

为 Aurora 控件与框架使用者高频非控件能力提供可直接参考、可运行、可核验的独立 demo，统一采用三段式：

1. 默认设置的控件（`1 Default`）。
2. 该控件每个可调整、可设置的属性 / 项目的演示（`2 Properties`）。
3. 重要的多属性联动设置（`3 Linkages`，用真实 `State` 驱动并给出可见反馈）。

非控件 demo 采用同构三段：`1 Default`（最简可用形态）、`2 Options`（可配置项逐项演示）、`3 Combinations`（重要组合场景）。非控件纳入与否只按使用者视角判断：**使用 Aurora 的人会不会用到，用到时是否需要 demo 参考**，并逐项写明理由。

### 1.2 用户已确认的口径

- 范围：schema 78 个 widget 全纳入，另覆盖 schema 外重要控件 / 构件（见 `02` §3）与重要非控件能力（见 `03`）。schema 外与按第 6 条标准纳入的非控件逐项写明理由，不被 schema 清单遗漏。
- 展示形态：`1 Default` 与 `2 Properties` 以陈列为主，但陈列控件本身保持真实可交互（非贴图、非禁用摆设）；`3 Linkages` 必须是 `State` 驱动的可交互小舞台，操作一侧能看到另一侧或自身状态的明确变化。
- 载体：不做聚合 gallery；原则上一个控件一个独立可执行目标，新文件 `demo_<x>.cpp` 由 `cmake/AuroraDemos.cmake` 的 `file(GLOB ... CONFIGURE_DEPENDS)` 自动收编，不手改 CMake 文件列表。既有文件名不改、合组载体不拆（如 `demo_pickers`、`demo_radio_spin`、`demo_data_widgets` 等已合组多控件的载体在文件内按控件分节补齐三段）。
- 属性清单：以 `aurora_api.json` `props` 为主清单，排除通用基类属性（排除规则与同名消歧例外见 §2.3），并补充真正改变可见效果或行为的关键公开设置项（如 `set_spans`、`set_bitmap`、`set_size` 等）。不加属性覆盖静态扫描门禁，靠清单自检与人工审查保证完整。
- 属性出样细则：枚举全值出样；主题回落出双例（未显式设置回落环境 vs 显式设置）；事件回调与 hover、pressed、focus 等瞬时交互态放在第三节（第二节只陈列与说明，不伪造回调触发表象）；`props` 为字面空数组或仅含通用基类属性时，改演示构造参数、槽位内容与公开配置项。
- 联动口径：每个控件 1 至 3 条真正互相影响或制约的组合场景，不把互不相干的属性硬凑在一起。
- 推进节奏：计划文档放 `codespec/demo-plan/`（属日常文档补全，不写变更提案，不触及公共 API、分层、后端矩阵与性能门槛）。审定后先做样板 `demo_button.cpp` 与 `demo_text_input.cpp`（配套扩展 `demo_common.h` 共享辅助），样板验收通过后再按 `01` 到 `02` 到 `03` 顺序批量推进。

### 1.3 现状盘点与精确缺口口径

- 全仓库 `examples/demos/` 共 92 个 `demo_*.cpp` 源文件。
- `aurora_api.json` 共 78 个 widget。其中 64 个有同名或名称相近的 `demo_*` 载体；**14 个在文件名层面没有专属同名文件**，但其中 `Image`（C++ 类名 `ImageView`，经 `au::ui` 工厂名注册为 `Image`）等已由合组载体覆盖。此前按「文件名缺 14 个」机械新建同名文件会造成重复载体，修订后逐一核对归属：`01` 与 `02` 表格的「载体」列已逐个指定唯一落点（既有合组文件内分节，或确有必要时新建 `demo_<schema_type_snake>.cpp`）。
- 92 个 demo 中有 26 个未调用 `run_demo`（直装 `Application`、多窗口、控制台工具、无头自退出或自定义帧循环），不能笼统要求全部改走 `run_demo`，适用边界见 §2.1。
- `demo_*` 中已有大量按旧思路编写的示例（如计数器、SVG 图标、主题切换），但普遍缺少属性逐项清单、枚举全值、主题回落双例、非 `set_<key>` 写入方式说明以及真实多属性联动，这是本次补全的核心增量。

### 1.4 明确不做的事

- 不改 `aurora_api.json` 与其生成器逻辑（`BottomNavBar.events` 数组混入 `void(int)` 等描述串属于 schema 数据现状，demo 侧只消费以 `on_` 开头的事件名并在文档注记，不借机改 schema）。
- 不改任何控件的 `type_name()`、`describe()`、`WidgetDescriptor` 或 `WidgetRegistry` 组件注册表：`codespec/manual-test/11-widget.md` 的 `TC-WIDGET-001` 断言 `aurora_cli components` 输出的注册类型数为 73，且 `demo_lazy_list` 标题必须为 `LazyList · Aurora Demo`、启动 stderr 恰 1 行 `INF`。
- 不改 `examples/demos/scenes/` 下任何场景构建函数、`scene_registry.h` 的 4 个固定场景、`tests/e2e/etest_smoke_render.cpp` 的场景预算（`AURORA_SCENE_BUDGETS`）与 `tests/golden/e2e_*.png`。
- 不改 `codespec/manual-test/` 既有用例的测试步骤与预期断言（本计划首选「不动 manual-test 即可满足」方案，例外流程见 §4.3）。
- 不做聚合式控件总览 gallery，不新增公共 API，不为 demo 方便给控件补 setter（demo 遇到无 setter 的属性，用真实存在的构造参数、`select`/`set_value` 等方法、`State` 绑定或 `deserialize_props` 驱动，并在标签中如实标注写入方式）。

## 2 控件 demo 三段式模板

### 2.1 页面骨架、运行入口与分节回退截图

- 三段标题统一使用 ASCII 英文（字符串字面量禁中文，且终端与代码页安全）：`1 Default`、`2 Properties`、`3 Linkages`。第二节内每个属性样件上方配小标签，格式为 `<prop_name>: <value_or_case>`（如 `variant: Tonal`、`overflow: Ellipsis (max_lines=1)`），英文标签既自解释又方便人工与远程检视工具核对。
- 版面组织：交互窗口态把三节放在可滚动的竖向流中（外层 `Scroll` 包 `Column`，各节用分组卡片 `Card` 分区）。`Card` 自身 `Modifier` 内边距为 14，内部不要再叠无意义的嵌套 `Card`。
- 无头回退与「三节都在画面内」矛盾的处理：若只用一个固定尺寸 `Scene::render_to_png` 渲染含 `Scroll` 的整页，未滚入视口的部分在回退 PNG 里永远看不到，三节验收无法靠截图闭环。为此在 `demo_common.h` **新增**共享辅助（不改既有 `run_demo` 的行为与签名）：
  - 三段组装辅助 `make_demo_sections(default_node, props_node, linkages_node)`：返回 `Scroll` 包裹的三节 `Column` 根节点。
  - 三段运行与分区回退辅助 `run_sections_demo(default_node, props_node, linkages_node, title, w, h, slug, on_ready = nullptr)`：
    - 交互态走与 `run_demo` 相同的 `create_native_window` + `Application` 驱动与 `InspectorServer` opt-in；建窗成功启动日志与 `run_demo` **逐字一致**：`AURORA_LOG_INFO("demo", "[run_demo] window shown: ", title, "(close window to exit)")`，保证启动仅 1 行 `INF` 的既有契约不破。
    - 建窗失败进入无头回退时，对三节子树**各自独立构造 `Scene` 渲染一张完整 PNG**（不放进 `Scroll` 里截断），写入构建输出目录，文件名为 `<slug>_default.png`、`<slug>_properties.png`、`<slug>_linkages.png`。`slug` 必须全小写 ASCII 字母数字与下划线（如 `button`、`text_input`），禁止用含 `·` 的窗口标题直接拼分区文件名。
  - 保留型或强锚点载体（见 §4.2、§4.3）若回退 PNG 文件名已被 manual-test 写死（如 `Icon gallery - Aurora Demo.png`），继续用原 `run_demo` 与原文件名，不套用分区 PNG 改名。
- `run_demo` 适用边界与直装 `Application` 条件：92 个 demo 中 26 个未走 `run_demo`。允许直装 `Application` 的合理情形有且仅有四类：
  1. 自定义窗口参数（如无系统边框自绘标题栏的 `DecorationPolicy::Borderless`、指定 `WindowOptions` 其他非默认字段）。
  2. 需要 `app.set_on_frame` 每帧推进外部 `Animator`、手动帧统计或多窗口帧循环。
  3. 必须在 `app.run()` 之前接线的全局设施：快捷键与命令表（如 `demo_command_palette`）、多窗口创建、系统托盘、全局热键、通知激活回调。
  4. 纯控制台验收、无头自退出工具载体（如 `demo_core`、`demo_custom_surface`）。
  非保留载体直装 `Application` 时，必须保留建窗失败时的无头 `render_to_png` 回退路径并正常返回退出码 0，不得在没有窗口后端的环境直接崩溃或死循环。异步任务（`async` / `Resource`）发起要捕获 `MainQueue` 世代号，必须放在首帧回调（`run_demo` 的 `on_ready` 参数或上述 `run_sections_demo` 末尾的 `on_ready` 参数）里发起，不能在 `main` 建树阶段直接发起。

### 2.2 第一节 `1 Default`：最小必填参数加全默认

- 「默认设置」对 C++ 控件有精确含义：schema 里有 `bespoke` 或自定义构造的控件并非都能无参构造后得到有意义内容。`1 Default` 采用「构造所需的必填参数用最小合法默认值，其余可选属性一律不表态（走默认回落）」。
- 典型最小必填参数：
  - `Dismissible`：`Dismissible(child, axis = Horizontal, ...)` 必须给 `child`。
  - `Hero`：`Hero(tag, child)` 必须给 `tag` 与 `child`。
  - `Provider<T>` / `ThemeProvider` / `LocaleProvider` / `MediaQueryProvider`：必须给 `ReadOnlyState<T>` 载荷与 `child`（`Provider<T>` 本身是模板，载荷用 `std::make_shared<au::State<T>>(...)` 转成 `ReadOnlyState<T>`）。
  - `ReorderableList<T>`：必填 `State<vector<T>>` 与 `ItemBuilder` 闭包（有默认无参构造，但空数据源看不到列表项，`1 Default` 用默认数据源配最小 builder）。
  - `Repeater<T>`：**无默认构造函数**，必须传 `(State<vector<T>> items, ItemBuilder builder)`。
  - `Timer`：默认构造 `period` 为零时长，`1 Default` 传一个有代表性的默认周期（如 `std::chrono::milliseconds{500}`）加最小 `TickBuilder`（`TickBuilder` 类型为 `std::function<Node(ReadOnlyState<int>)>`）并标注周期值。
- 被 `codespec/manual-test/` 引用的扩充型载体：`1 Default` 原样保留既有首屏锚点块（原文案、原顺序、原数值、原尺寸参数），新增 `2 Properties` 与 `3 Linkages` 追加在其后，确保首屏被测元素坐标与文本不漂移（详见 §4.3 与 §6 样板约束）。

### 2.3 第二节 `2 Properties`：逐项覆盖规则与真实写入通道

这是本次审查发现错误最集中的部分。核心原则是：**`aurora_api.json` 的 prop 名不等于 C++ 里有同名 `set_<key>`，甚至不等于它是属性 setter 能改的；凭名字猜方法必编译失败或写不生效。** 每个属性样件必须按以下规则核对后落码。

#### 2.3.1 通用基类属性排除与三个同名消歧例外

- `codegen.h` 的 `is_base_key` 口径：`show` 恒为基类键（`set_show(bool)` / `set_show_source(ReadOnlyState<bool>)`）；`overflow` 除 `Text` 外均为基类键；`width`、`height` 除 `Skeleton.width`、`Skeleton.height` 与 `TitleBar.height` 外均为基类键。
- 必须出样的同名例外（漏掉即漏了自有属性）：
  - `Text.overflow`：自有枚举 `TextOverflow`（`Clip`、`Ellipsis`、`Fade`，默认 `Clip`，`set_overflow`）。
  - `Skeleton.width` 与 `Skeleton.height`：自有尺寸（默认 `0.0` 与 `16.0`），**没有 `set_width`/`set_height`，统一经 `set_size(Size{w, h})` 成对设置**。
  - `TitleBar.height`：自有 `float` 标题栏高度（默认 `36.0`，`set_height(float)`）。
- 基类四属性不混进每个控件的 Properties 节，但必须有自己的归属演示（修正初稿「交给 `demo_modifiers`/`demo_show` 顺带覆盖」的错误归属）：
  - `width`/`height`（`Length`：`WrapContent`/`Expand`/`Fixed`/`Fraction`）：改在新建的 `demo_modifier_layout.cpp`（见 `03` §4）中增设「Widget base properties」小节，用基类宽度/高度配置接口（如 `w.width(Length)`、`w.height(Length)`，实施前按 `widget.h` 核实方法名）演示（不要与 `Modifier::width` 混为一谈）。**不要在 `demo_modifiers.cpp` 增设此小节**：该文件被 `TC-MODIFIER-001` 锁定窗口内恰好 5 个示例控件，已列为硬保留（见 §3.2）。
  - `show`（基类 `set_show`）：`demo_show.cpp` 中与 `Show` 条件构件对照演示。
  - `overflow`（基类 `overflow_strategy` 接口）：`demo_overflow.cpp` 演示 `OverflowStrategy` 四值（`Visible`、`Hidden`、`Clip`、`Scroll`，定义在 `core/enums.h`）——该文件首屏原有四张卡片（`Visible`/`Hidden`/`Clip`/`Scroll` 标注与红蓝溢出块）被 `TC-LAYOUT-006`/`007` 锁定，**原样置顶保留不动**，四值扩充演示放在后两节（见 `03` §4）。
  - 基类无障碍键（`accessibility_label`、`stable_key`、`labelled_by` 等）：在无障碍专题载体（见 `03`）演示。

#### 2.3.2 写入通道六分类（每个属性必须先归类再写样件）

1. 同名 `set_<key>`（链式或普通返回）：仅对 18 个 `props_chain_writers` 类型（`BarChart`、`BottomNavBar`、`Button`、`Column`、`Divider`、`Grid`、`Image`、`LazyRow`、`LineChart`、`PieChart`、`PullToRefresh`、`Row`、`ScatterChart`、`Scroll`、`Sparkline`、`Text`、`TextInput`、`WebView`）可默认假定非基类 `props` 有链式 `set_<key>`（`Image` 映射到 C++ `ImageView`）；**即便如此也有例外语义**（见 `Image.source`）。其余类型的同名 `set_<key>` 必须已在 `01`/`02` 各行显式标出，未标的一律按非同名 setter 处理。
2. 换名 setter / 组合 setter / 动作方法（已逐一在 `01`/`02` 标注真实函数名）：
   - `Checkbox.checked` 与 `Switch.checked` → `set_value(bool)`。
   - `Slider.min`/`max` → `set_range(min, max)`（无 `set_min`/`set_max`）。
   - `Switch.track_width`/`track_height` → `set_track_size(w, h)`；`Switch.border_color`/`border_width` → `set_border(color, width = 1.5F)`。
   - `ColorPicker.color` → `select(Color)`（另有 `set_palette` 调色板公开设置项）。
   - `RadioGroup.selected_index` → `select(int)`（无 `set_selected_index`）。
   - `Dropdown.selected_index` → `select(int)`（另有 `set_open`、`set_search_query` 公开补充项）。
   - `TabBar.selected_index` → `select(int)`（无 `set_selected_index`）。
   - `SegmentedControl.selected` → `set_selected(int)`。
   - `SpinBox.min`/`max`/`step` → 无 setter，构造 `SpinBox(initial, min_v, max_v, step)` 或 `deserialize_props`。
   - `DatePicker.year/month/day` → `select(Date)` / `next_month()` / `prev_month()`（或构造 `DatePicker(Date)`）。
   - `TimePicker.hour/minute` → `select(TimeOfDay)` / `add_hours(int)` / `add_minutes(int)`（或构造 `TimePicker(TimeOfDay)`）。
   - `LazyRow.offset` → `set_scroll_offset(float)`（`LazyRow` 无 `set_offset`）。
   - `LazyList` / `GridView` 的 `snap_extent`/`snap_paging`/`snap_alignment` → `set_snap(ScrollSnap)`（`ScrollSnap` 在 `scroll_viewport.h`，字段 `paging`、`extent`、`alignment`，工厂 `ScrollSnap::page(align)`）。只有 `Scroll` 自身有 `set_snap_extent`/`set_snap_paging`/`set_snap_alignment`。
   - `GridView.count`/`columns`/`cell_extent` 与 `LazyList.item_extent` → 构造参数（`GridView(count, columns, builder, cell_extent)` / `LazyList(count, builder, item_extent)`）或 `deserialize_props`（`LazyList` 的 `count` 另有 `set_count`，`item_extent` 无 `set_item_extent`）。
   - `Stack.alignment` → 仅构造参数 `Stack(kids, align)`（无 `set_alignment`；`fit` 有 `set_fit`）。
   - `Spacer.expand` → 仅构造参数 `Spacer(bool expand = true)`（无 setter，出不同实例对照）。
   - `Splitter.orientation` → 构造参数或 `deserialize_props`（`deserialize_props` 只认小写 `"horizontal"`/`"vertical"` 字符串，直接写 C++ 代码优先用构造枚举 `SplitterOrientation`）；`min_first`/`min_second` → `set_min_sizes(a, b)`。
   - `Drawer.side`/`panel_width` 与 `ListView.items`/`multi_select` → 仅构造参数（或 `deserialize_props` 中对应支持的键），运行期实例操作用 `open`/`close`/`toggle`、`append`/`remove`/`select`/`clear_selection`。
   - `Dismissible.axis` → 构造参数或公有字段 `axis`（`DragAxis`），另有公有字段 `travel_distance`（默认 `200.0`）可一并演示公开配置。
   - `ExpansionPanel.header` → 构造参数 `ExpansionPanel(header, content, initially_expanded)` 或 `deserialize_props`（无 `set_header`）；`ExpansionPanel.header_height` → 无公开 setter，已核实 `deserialize_props` **消费** `header_height` 键（默认 `36.0F`，同时作为点击命中边界），故用 `deserialize_props` 出样。
   - `MenuBar.open_menu` → `open(int)` 与 `close()`；`MenuBar.menu_titles` → 由 `Menu` 列表构造或 `add_menu` 添加的菜单标题派生（不要写 `set_menu_titles`）。
   - `Popup.open`/`anchor_x`/`anchor_y` → `open_at(Point)` / `open_anchored(const Widget&, PopupAnchor, Point)` / `close()`（无 `set_open`/`set_anchor_x`/`set_anchor_y`）。
   - `ProgressDialog.open` → `show()` / `close()` / `is_open()`；`cancellable` 仅构造参数 `ProgressDialog(message, cancellable)`（无 setter，另有 `cancel()` 触发取消路径）；注意 `set_progress(float)` 与 `set_message(string)` 返回 `void`，`VideoPlayer.set_fit`/`set_show_controls` 也返回 `void`，不能链式续调。
   - `DataTable`：`columns` 构造参数（`vector<DataColumn>`）；`row_count` 由 `set_rows` 派生只读；`selected_row` 经 `select_row(int)`；`sort_column` 经 `sort_by(int)`（无 `set_column_widths`/`set_selected_row`/`set_sort_column`）。`selected_row()` 返回 `State<int>&` 也可用于绑定观察。
   - `TreeView`：`selected_row` 经 `select(int)`（无 `set_selected_row`）；`visible_count` 为随展开/收起变化的只读派生值，用 `toggle(int)` 改变并展示 `visible_count()` / `visible_label(int)`。
   - `Show.visible` → `set_condition(bool)` 或 `set_condition_source(ReadOnlyState<bool>)`（无 `set_visible`）。
   - `PageView.current` → `go_to(int)`（另有 `next()`/`prev()`）。
   - `TitleBar.snap_action_count` → 由 `add_snap_action(...)` 累计添加数派生只读（另 `add_action` 加普通动作）。
   - `Timer.period`/`on_tick` → 仅构造参数 `Timer(period, builder, on_tick)`（无 `set_period`；`on_tick` 是 `std::function<void(int)>` 回调参数，`events` 表为空；`ticks()` 返回 `ReadOnlyState<int>`）。`Timer` 挂载时若无 `Scheduler::current()` 会打 `Diagnostics::warn` 且不计时，联动舞台须在真实 `Application` 循环中观察。
3. `State` 源绑定 / 信号重载：如 `TextInput.set_value(State<string>)`、`Text.set_content(ReadOnlyState<LocalizedString>)`、`Text.set_color(ReadOnlyState<Color>)`、`ProgressIndicator.set_value_source(ReadOnlyState<double>)`、`RichText.set_spans(ReadOnlyState<vector<TextSpan>>)`、`Show.set_condition_source`。这类接口是第三节联动的首选驱动方式（改 `State` 自动刷新控件，无需手动 `set_` 重设）。
4. `deserialize_props` 兜底：对仅声明在描述符 / JSON 层的键或确无 setter 的属性，可用 `Widget::deserialize_props(Json)` 设置。使用前须核实该类 `deserialize_props` 确实消费该键（如 `ExpansionPanel` 消费 `header`、`expanded`、`header_height`；`Stack` 消费 `fit` 与 `children`；`Drawer` 消费小写字符串 `side`），禁止想当然认为所有 `props` 键都能被 `deserialize_props` 反解。
5. 派生只读项（无 setter，不许编 `set_`）：`Image.image_width`/`image_height`（随 `set_bitmap` 或加载结果变化）、`FormField.error_text`（由 `validate()` 校验结果产生）、`Stepper.step_count`（由构造 `vector<StepperStep>` 长度决定，改步数用不同 `steps` 构造实例对照）、`DataTable.row_count`、`TreeView.visible_count`、`MenuBar.menu_titles`、`TitleBar.snap_action_count`。第二节出样时用「值标签 + 控件真实呈现 + 驱动源」方式展示该值及其变化边界（例如 `FormField` 用会失败的 validator 和能通过的两个实例让 `error_text` 一有一无）。
6. 公开补充设置项（不在 `props` 里但使用者必调，括号注明为「公开补充」）：
   - `RichText`：`set_spans(vector<TextSpan>)`（真实富文本内容入口）。
   - `RichTextEdit`：`load_spans(vector<TextSpan>)`、`set_current_font`、`set_current_underline`、`toggle_bold`/`toggle_italic`/`toggle_underline`、`set_undo_stack`。
   - `Image`（`ImageView`）：`set_bitmap(Image)`（标脏更新画面）、`from_file`/`from_asset`/`from_url` 静态加载入口、`set_default_image_fetcher`（全局 fetcher 配置）。
   - `Text`：`font_size(float)`、`color(Color)`、`bold()`、`family(string)`、`text_aa(TextAAMode)` 等非链式或链式便捷接口（注意 `Text` 既有 `TextProps` 链式 `set_font_size`/`set_color`/`set_text_align`，也有 `Text` 上的 `font_size`/`color`/`set_align` 方法——同名 `set_<key>` 以 `TextProps` 链式族为准不会错，写 `set_text_align` 而非自造 `set_align` 在属性列混用）。
   - `Icon` / `IconButton`：`size` 支持 `float dp` 与 `IconSize`（`S16`、`S20`、`S24`、`S32`）双重重载，`set_color` 收 `std::optional<Color>`（`std::nullopt` 恢复默认色，出回落双例时用它恢复未表态态）。
   - `Chip`：`set_avatar_icon(icon::IconData)` 图标头像（与 `avatar` 文本头像互斥，设一个会清空另一个）。
   - `ColorPicker`：`set_palette(vector<Color>)`；`Form`：`validate_all()`/`submit()`/`clear_errors()`；`PullToRefresh`：`finish_refresh()`（结束刷新态，联动必需）；`ToastHost`：`show(text, duration_ms)`/`clear()`；`OverlayHost`：`add_overlay(Node)`/`remove_overlay(size_t)`/`handle_outside_click(Point)`；`ReorderableList`：`set_items`/`set_item_builder`/`set_gap`/`set_on_reorder`/`reorder`/`set_drag_handle`/`set_drag_slop`/`set_auto_scroll_threshold`/`set_spring`/`set_keyboard_reorder` 等；`Repeater`：`set_max_depth(size_t)`；`PerfOverlay`：`bind_frame_stats(const FrameStats*)`；`WebView`：`load_url`/`load_html`/`reload`/`go_back`/`go_forward`/`evaluate_script`/`set_on_web_message` 等；`BottomNavBar`：`set_items(vector<BottomNavItem>)`；`VideoControls`：构造 `VideoControls(VideoController*)` 绑定控制器。

#### 2.3.3 复合属性（struct 子字段）与聚合初始化顺序

- 以下 `props` 值是结构体而非标量，只给一个结构体实例不算「逐项演示可调项」。应在其下按子字段各出代表样例，标签写 `<prop>.<field>`，再给一个组合实例：
  - `IconSlot`（`leading_icon`/`trailing_icon`）：子字段 `name`（`IconRegistry` 语义名，空串表示无名字）、`data`（`optional<icon::IconData>`，优先于 `name`，不入 JSON 序列化）、`size`（默认 `0` = 按文字高度兜底，非「无图标」）、`gap`（默认 `0` = 按主题 `spacing.small` 兜底）。空槽判据是 `name.empty() && !data.has_value()`。出 `name` 通道、`data` 通道、`size` 显式、`gap` 显式四组，外加空槽对照。语义名先在 `au::icon::IconRegistry::register_icon` 注册（沿用 `demo_button.cpp` 现有 `plus`/`minus` SVG 注册法）。
  - `ChartAxisSpec`（`axis_x`/`axis_y`）：子字段 `visible`（默认 `true`）、`label`（轴标题）、`tick_count`（默认 `5`，刻度 nice 化后可能相差 1）、`min`/`max`（`optional<double>`，空 = 数据域自动 nice 化；给具体数值如 `0.0`/`100.0` 与 `std::nullopt` 对照）、`show_grid_lines`（默认 `true`）、`include_zero`（默认 `true`，柱图零基线依赖）。
  - `ChartLegendSpec`（`legend`）：子字段 `visible`（默认 `true`）、`position`（`LegendPosition` 三值 `Top`、`Bottom`、`Right` 全出）。
  - `ChartSeries` / `ScatterSeries` / `PieSection`（`series`/`sections`）：`ChartSeries` 字段 `name`、`values`（`vector<double>`）、`color`（`optional<Color>`，空 = 按索引取色板——出「空色取色板」与「显式指定色」双例）；`PieSection` 与 `ScatterSeries` 字段实施前读对应头文件确认，不凭印象写成员名。
  - `EdgeInsets`：`Button.padding`、`TextInput.padding`、`LazyRow.padding`（`set_padding` 收 `const EdgeInsets&`）、`ToolBar.padding`（默认 `{left:12, top:0, right:12, bottom:0}`）、`StatusBar.padding`（默认 `{left:16, top:2, right:16, bottom:10}`）、图表 `padding` 均为 `EdgeInsets`，演示对称 padding 与不对称四边 padding（如只加 left/right 观察文本偏移）。注意 `IconButton.padding` 与 `TabBar.tab_padding` 是 `float` 单值，不要写成 `EdgeInsets`。
- 聚合初始化指定初始化器必须严格按字段声明顺序书写（C++20 强制）：例如 `IconSlot` 声明顺序为 `name`、`data`、`size`、`gap`，写 `au::IconSlot{.name = "plus", .size = 16.0F}` 合法，写 `.size` 在前 `.name` 在后直接编译报错。

#### 2.3.4 前置可见条件（防止「属性设了但画面上根本没变化」的假覆盖）

很多属性只有在别的属性满足条件时才可见。单独给一个非默认值样件，画面可能与默认值一模一样，等于没演示。凡有前置依赖的属性，必须在样件标签中写 `with <prereq>` 并显式带上最小前置：

- `decoration_color` / `Text` 装饰线色：前置 `decoration` 非 `None`（如 `Underline`、`LineThrough`）。
- `border_color`（Button 等）与 `border_width`：互相前置，演示 `border_color` 时显式给 `border_width > 0`；演示 `border_width` 时显式给对比明显的 `border_color`。
- `Text.max_lines` / `Text.overflow`（`Ellipsis`、`Fade`）与 `soft_wrap`：前置**足够窄的固定宽度**和**足够长的 `content`**。宽窗内一行放得下的文字设 `Ellipsis` 完全看不出省略号。
- `Text.direction` / `TextInput.direction` / `RichTextEdit.direction`：三档出「未表态默认（继承环境）」「`TextDirection::LTR`」「`TextDirection::RTL`」；演示 `RTL` 时须配足够长文本或不对称文本使左右方向差异肉眼可辨。源码中 `Text`/`TextInput` 内部是 `std::optional<TextDirection> direction_` 表态位：`present(direction_row())` 为 false 即继承 Environment，表态后 `direction_default()` 为 `TextDirection::LTR`（枚举只有 `LTR`、`RTL` 两个值，`auto` 只是 schema 的未表态语义标签，C++ 里没有 `TextDirection::Auto` 枚举值！）。`RichTextEdit::set_direction` 收 `std::optional<TextDirection>`，传 `std::nullopt` 清除表态恢复继承。
- `TextInput.focused_background` / `focused_border_color` / `selection_color`：仅在聚焦 / 有选区时绘制。第二节陈列标签注明 `requires focus`，并配「一键聚焦」按钮（调 `FocusManager` 请求焦点）或并排「聚焦样件 + 未聚焦对照样件」；注意 `TextInput` 自带 Fluent 聚焦边框（`wants_focus_ring()` 为 `false`），它的焦点反馈走 `focused_border_color`/`focused_background` 而非系统焦点环。`selection_color` 默认跟随主题 `primary`（`default_expr` 为 `auto`，note 为 follows theme primary），要出「默认跟随」与「显式色」双例。
- `Divider` 竖直方向（`orientation: Vertical`）：前置父容器有确定高度，否则高度塌陷看不见。
- `ProgressIndicator.value`：默认 `0.0`（`double`），演示区间取 `0.0`、`0.5`、`1.0` 等明确值（不要把 `-1` 不确定态套到 `ProgressIndicator` 上，`-1` 默认不确定态是 `ProgressDialog.progress`）。`thickness` 默认 `6.0`，演示非零对比值。
- `Chip.corner_radius` 默认 `-1.0`：`-1` 是「回落主题形状」哨兵值，不是 bug；双例为 `-1`（回落）与显式值（如 `4`、`20`）。

#### 2.3.5 主题 / 环境 / 跨属性回落双例判定规则

初稿只把 `default_expr` 以 `theme.` 开头的颜色算作回落项，漏掉了一大批回落属性。修订后凡符合以下任一条件的属性，**第二节一律出两例并排：`inherited`（不设该属性）与 `explicit`（显式设置非默认代表色/值）**：

1. `default_expr` 以 `theme.` 或 `type_scale.` 开头（如 `font_size` 回落 `type_scale.body_medium` / `type_scale.body_small`，`Skeleton.color`/`highlight` 回落 `surface_variant`/`surface_container_lowest`，`Placeholder` 的 `background_color`/`border_color`/`text_color` 分别回落 `surface`/`error`/`on_surface_variant`，`ProgressIndicator` 的 `color`/`track_color` 回落 `primary`/`surface_variant` 等）。
2. `default_expr` 为 `"by_variant"`：`Button.color`/`on_color`/`disabled_color`（未表态时随 `variant` 取四组色板）。这类双例最好同时展示「切换 `variant` 时未表态色跟着变」与「显式色不随 `variant` 变」的对照。
3. 跨属性回落：`default_expr` 为另一个属性名，如 `Slider.thumb_color` 回落 `active_color`（未设 `thumb_color` 时改 `active_color` 滑块色跟着变，显式设了 `thumb_color` 则不变）。
4. `direction` 的 `auto` 未表态继承环境方向（同样按「继承 vs 显式 LTR/RTL」对照）。
5. `note` 文本含 `when unset`、`follows`、`fallback` 等回落说明的属性（如 `MenuBar.text_color` 回落 `theme.on_surface`、`RichText.text_color` 与 `RichTextEdit.current_color` 回落 `theme.on_surface`、`BottomNavBar` 背景与分隔线色等）。
6. `Icon.color` 与 `IconButton.color`：`set_color` 收 `std::optional<Color>`，用 `std::nullopt`（不设）与显式 `Color` 出双例。

「双例」在联动节进一步升级为「改环境（如切换 `ThemeProvider` 的 `Theme`）后看 `inherited` 样件是否跟随、`explicit` 样件是否保持不动」，这是证明主题回落机制真正生效的最强演示。

#### 2.3.6 事件回调与虚钩子（放第三节，但必须写对绑定通道）

- `events` 数组中只取以 `on_` 开头的字符串（`BottomNavBar.events` 里混有 `"void(int)"`、`"Callback..."` 等描述串，忽略它们，不改 json）。
- 事件回调与瞬时态（hover、pressed、focus）统一在第三节用真实交互或触发动作演示，第二节只在行清单里索引它们的名字与接线通道（标明「第三节演示」）。**`events` 里的名字是逻辑事件名，C++ 接线方式分四类，写错就编译不过或链接不到**：
  1. `std::function` 公有成员直接赋值或 `set_on_*` 皆可：`Button.on_click`（公有字段 `on_click` 与 `set_on_click` 并存，`activate()` 内调用 `on_click()`）、`IconButton.on_click`（同 `Button`）。注意 `Button` 无 `on_click` 时 `wants_click()` 为 false，演示点击行为必须挂上回调。
  2. 链式或 void `set_on_*` 方法：`Checkbox`/`Switch`/`Slider`（`set_on_changed`）、`Chip`（`set_on_delete`）、`ColorPicker`/`DatePicker`/`TimePicker`/`Dropdown`/`RadioGroup`/`SegmentedControl`/`SpinBox`（`set_on_change`）、`Form`（`set_on_submit`，注意返回 `void` 不能链式）、`BottomNavBar`（`set_on_select`）、`LazyRow`（`set_on_item_click`）、`ListTile` 及继承它的 `NavItem`（`set_on_selected_change`）、`ListView`（`set_on_select`/`set_on_remove`）、`DataTable`（`set_on_sort`/`set_on_select`）、`TreeView`（`set_on_select`/`set_on_toggle`）、`Drawer`/`ExpansionPanel`（`set_on_toggle`）、`Popup`（`set_on_close`）、`ProgressDialog`（`set_on_cancel`）、`Stepper`（`set_on_complete`/`set_on_cancel`）、`TabBar`（`set_on_change`/`set_on_close`）、`PageView`（`set_on_page_change`）、`TextInput`（`set_on_changed`/`set_on_submit`）、`Splitter`（`set_on_ratio_change`）、`VideoPlayer`（`set_on_tap`/`set_on_double_tap`，注意类上另有同名无参触发方法 `on_tap()`/`on_double_tap()`，不要混淆）、`WebView` 类内补充回调 `set_on_web_message`/`set_on_navigation`/`set_on_title_changed`/`set_on_process_failed`（属公开补充回调而非 `events` 表项，可在 `WebView` 联动里选用）。
  3. `on_*(cb)` 形式的注册方法（无 `set_` 前缀）：`Dismissible.on_dismissed(cb)`（返回 `void`）、`PullToRefresh.on_refresh(cb)`（返回 `PullToRefresh&`）。
  4. 虚函数事件钩子（**没有回调 setter**，须子类覆写或用管理器观察）：
     - `TextInput.on_focus_change(bool)`：覆写自 `Widget::on_focus_change`（`TextInput` 用它处理失焦取消组合输入）。演示时用自定义 `TextInput` 子类覆写 `on_focus_change` 追加计数/日志（调用基类实现保留原行为），或用 `FocusManager::set_on_change` 观察焦点切换。
     - `RichTextEdit.on_text_input(TextInputEvent&)` 与 `on_text_composition(TextCompositionEvent&)`：均为 `override` 虚方法，**不要写 `set_on_text_input`/`set_on_text_composition`**。演示用最小派生类覆写这两个钩子，在保留基类行为的前提下记录触发次数并更新外部 `State` 标签。
  5. 特殊声明项与公有回调字段：
     - `FormField.on_validate`：只出现在 `describe_static` 描述中，类内没有 `set_on_validate` 也没有同名公有成员。演示方式：把自定义 `Validator` lambda 传给 `set_validator`（或构造参数），在 lambda 内累加外部计数 `State` 并返回校验结果，配 `validate()` 调用按钮与 `clear_error()` 按钮，如实观察校验何时触发。
     - `BarChart.on_point_tapped` / `LineChart.on_point_tapped` / `ScatterChart.on_point_tapped`：公有 `std::function<void(int series_idx, int point_idx)>` 成员字段，直接赋值（无 `set_on_point_tapped`）。`PieChart.on_section_tapped`：公有 `std::function<void(int section_idx)>` 字段，直接赋值（无 `set_on_section_tapped`）。图表类 `series`/`sections` 的元素类型分别为 `ChartSeries`、`ScatterSeries`、`PieSection`。
     - 构造参数回调：`Timer.on_tick`（`props` 表内，签名 `std::function<void(int)>`，计数从 1 开始），在第二节作为构造配置演示其签名与接法，也可在第三节观察计数递增。

### 2.4 第三节 `3 Linkages`：联动场景设计规则

- 每控件 1 至 3 条，每条必须是「改变 A 属性/状态会真实影响 B 属性表现、布局约束、回调触发或环境解析」的场景；互不相干的并列按钮不算联动。
- 统一用 `State` 驱动舞台，并提供可见反馈：舞台旁固定放一个实时读数条（`Text` 绑定 `computed` 或直接绑定 `State<string>`，显示当前关键属性值、最近一次回调参数与触发次数），让人一眼看到状态变化，而不是只能靠肉眼盯着 1 像素的变化猜。
- 联动必须可操作：提供按钮、滑块、开关或输入框去改变状态；瞬时态联动（pressed/hover/focus）可用真实鼠标操作，同时提供等价的状态驱动演示按钮（如切换 `enabled`、`obscure_text`、`read_only` 时正在进行的交互态如何被清理或保持）。
- 时序类控件（`ToastHost` 自动消失、`Skeleton` 闪烁相位、`Timer` 周期滴答、`ProgressDialog` 进度推进）：交互窗口态由 `Application` 帧循环与 `Scheduler` 驱动真实时间演化；无头单帧 PNG 只验证初始静态可见态（例如 Toast 已弹出的初始帧、Skeleton 初始底色），不把时序中间帧当无头验收标准。
- 图表点击回调（`on_point_tapped`/`on_section_tapped`）联动：舞台显示最后一次命中的 `(series_idx, point_idx)` 或 `section_idx` 与该系列/扇区数据摘要，切 `stacked`、切 `center_space_ratio` 或增删数据后再点击，验证回调索引随数据映射同步变化。

### 2.5 `props` 为空的控件与槽位/构造参数模板

- 区分两种「看起来没属性」的情况（`props` 数组实际内容不同）：
  - `props` 字面为 `[]`：`Provider`、`ReorderableList`、`Repeater`、`Canvas`。演示重点转向**构造参数与公开配置方法**：
    - `Provider`：`props` 为空，演示 `Provider<T>` 模板载荷类型（用一个自定义小 struct 或 `int` 载荷注入子树，子节点通过 `BuildContext` 环境接口读取——`provider.h` 里 `ThemeProvider`/`LocaleProvider`/`MediaQueryProvider` 分别对应 `ctx.environment<Theme>()`、`ctx.environment<Locale>()`、`ctx.environment<MediaQuery>()` 读取方式，通用 `Provider<T>` 读取入口实施前读 `provider.h` 与 `BuildContext` 核实），以及嵌套同类型 `Provider` 就近覆盖（内层覆盖外层，内层外层的子树读到的值不同）联动。
    - `ReorderableList<T>`：演示构造参数 `gap`（同时 `set_gap` 可运行期改）、`items` State 数据源、`set_item_builder` 重建、公开补充项 `set_drag_handle`/`set_keyboard_reorder`/`set_auto_scroll_threshold` 等；事件与重排用 `set_on_reorder`（`void(int from, int to)`）与 `reorder(from, to)`。
    - `Repeater<T>`：无默认构造，演示 `items` State 驱动条目增删与顺序重排、`set_max_depth`（公开补充）限制递归/重复深度。
    - `Canvas`：无 setter，演示构造签名 `Canvas(float w, float h, PaintFn on_paint)`（固定逻辑尺寸）与 `Canvas(PaintFn on_paint)`（随父约束尺寸）及 `PaintFn` 绘制回调内 `Painter` 图元绘制。
  - `props` 仅含 4 个通用基类键（按 `is_base_key` 排除后为空）：`OverlayHost`、`StickyHeader`、`ThemeProvider`、`LocaleProvider`、`MediaQueryProvider`。演示槽位内容（`StickyHeader(child)` 与滚动容器吸顶配合；`OverlayHost(base)` 与 `add_overlay` 浮层叠加顺序）或注入载荷（`ThemeProvider`/`LocaleProvider`/`MediaQueryProvider` 注入不同 `Theme`/`Locale`/`MediaQuery` 后子树读数变化）。
  - `VideoControls`（`props` 为 `[]`）：演示默认构造 `VideoControls()`（不绑定控制器、不组装播放控制子件）与 `VideoControls(VideoController*)`（绑定控制器指针，组装默认叠层），以及与 `VideoPlayer` 组合的联动（详见 `02` 对应行）。

## 3 非控件能力 demo 模板与保留载体

### 3.1 非控件模板

- 三段固定为：`1 Default`（最简可用闭环，不看任何配置也能看到功能跑通）、`2 Options`（使用者最常调整的参数/开关逐项出样，标签写明选项名）、`3 Combinations`（2 至 4 个跨参数、跨模块或带失败恢复的组合场景）。
- 离线可复现原则：网络类（HTTP/SSE/WebSocket）默认连本地环回测试服务（`127.0.0.1` 临时端口夹具）或用注入假 fetcher/传输层，不依赖外网稳定性；文件/存储类写临时目录并在用例间隔离；原生文件对话框等 OS 面板在自动化截图时用框架提供的 headless 钩子固定返回，交互窗口态再演示真实面板。
- 能力边界如实展示：像 `Clipboard` 在非 Windows 平台图像通道不支持、无宿主窗口富格式报特定错误码、空文本写入为 no-op 等行为，demo 应当展示真实返回的 `Result`/`Error` 码与说明，不伪造「成功」。

### 3.2 保留载体与首节锁定扩充载体（锚点保护）

本节分两类管理保留型载体：第一类是下方「硬保留载体」总表，标记为**硬保留**后**一行代码都不改**；第二类在表后「首节保留扩充」总表，保留首屏锚点块原样置顶不动、在下方追加后两节。以下先列第一类硬保留载体——它们被 `codespec/manual-test/` 以精确结构、坐标、进程行为或文件路径绑定，标记为「保留」后**一行代码都不改**（除非另走 §4.3 的例外审批与同步改测试流程）：

| 载体 | 硬保留原因（已核实 manual-test / 测试引用） |
| --- | --- |
| `demo_core` | 纯控制台模块验收载体，不含 `demo_common.h`、不开窗，固定输出格式被 `codespec/manual-test/01-core.md` 与 `08-animation.md` 大量断言引用。错误处理与 JSON 能力另建新载体承接（见 `03`），绝不动本文件。 |
| `demo_env` | `codespec/manual-test/03-environment.md` 明写「零新增代码、无需补建」并 14 处引用。顶部横幅 `Environment`、说明行 `MediaQueryProvider injects scale factor`、白底细边框读数框内恰为 `scale_factor = 2.000000`（`MediaQueryProvider` 注入 `MediaQuery::of(2.0)`）、标题 `Environment · Aurora Demo`、尺寸 `520×380` 均被 `TC-ENVIRONMENT-001` 至 `005` 断言。环境与 `MediaQuery` 的三段式改放新建的 `demo_media_query.cpp`。 |
| `demo_inspector_server` | `codespec/manual-test/22-inspector.md` 31 处引用；根树刻意保持扁平，五个直接子节点的索引 `"0"` 至 `"4"` 恒定供 HTTP 接口读写与断言。严禁套三段容器改变树层级或子节点顺序。 |
| `demo_custom_surface` | `codespec/manual-test/10-window.md` `TC-WINDOW-001` 锁死：不进事件循环、运行后自行结束退出码 0；构建输出目录下产出非零字节 PNG `demo_custom_surface_headless.png`（方案 B：`HeadlessOptions` 经流式 `App` 组装，实测约 1.9 MB）；`err.txt` **恰 1 行 `INF`** 且消息逐字为 `[demo_custom_surface] custom Surface PNG: writePNG: invalid dimensions`——这是**方案 A**（自定义 `Surface` + `render_to_png`）在无头路径未设尺寸导致 PNG 写出失败但按 `INF` 记录且进程不中止的「降级不中止」契约证据，**切勿把它当 bug 去修复或删日志**（一旦修成无报错输出 0 行日志反而 FAIL）。 |
| `demo_i18n` | `codespec/manual-test/02-i18n.md` `TC-I18N-001` 至 `007` 全链路锁定：标题 `i18n · Aurora Demo`、渐变标题下方五条基准档文案、切换语言按钮与切回后画面复原、移走词表文件后缺译回退为空文本、无窗口会话静态出图的 stderr 行数与级别顺序。`LocaleProvider` 与 i18n 格式化三段演示另建新载体（`demo_locale_provider.cpp` 等），本文件完整不动。 |
| `demo_preferences` | `codespec/manual-test/20-preferences.md` `TC-PREFERENCES-001` 至 `005` 锁定：清点窗口内交互控件及其文本、顶层开关翻转立即落盘、重启恢复、顶层与分组同名键隔离、按钮 `Delete dark_mode config item` 文案与删除后重启不复活、固定配置文件名。Preferences 补充组合另建 `demo_preferences_scope.cpp`，本文件完整不动。 |
| `demo_timers` | `codespec/manual-test/19-app.md` `TC-APP-013` 等断言它在**不启动 `Scheduler`** 的特定条件下观察 `Timer` 降级为不触发并输出诊断日志。若在文件内补三段点亮 Timer 或加 `Scheduler` 会直接毁掉该降级契约。本文件完整不动，`Timer` 控件三段放新建 `demo_timer_widget.cpp`。 |
| `demo_scroll_restore` | `codespec/manual-test/18-storage.md` `TC-STORAGE-001` 至 `005` 锁定：清点可点击操作按钮及其文本、左右两列表固定布局、`save now`/`reset left` 按钮文案、固定配置文件名及外部改坏 JSON 后的降级行为。`ScrollStorage` 进阶组合另建 `demo_scroll_storage.cpp`，本文件完整不动。 |
| `demo_video_player` | `codespec/manual-test/16-media.md` `TC-MEDIA-001` 至 `005` 全部锁定：标题 `Video Player`、尺寸 `640×360`、启动恰 1 行 `INF`（含 `[run_demo] window shown: Video Player`）、播放器铺满客户区无黑边留白、源 48 帧按 24fps 推进约 2 秒一循环、子类覆写 `on_frame` 青色调滤镜（R 乘 0.6，G/B 乘 0.9）逐帧稳定、默认控件叠层播放/暂停立即可用。严禁改为 Card 包裹的三段式。`VideoPlayer` 与 `VideoControls` 的扩展演示分别放新建 `demo_video_player_modes.cpp` 与 `demo_video_controls.cpp`。 |
| `demo_cli` / `demo_test_controller` | CLI 参数与测试控制器协议载体，属命令行与自动化契约，非窗口陈列对象。 |
| `demo_frame_monitor` | 无窗控制台统计载体（跑完即输出 `snapshot_json` 并注销退出），原调用顺序与 stdout 输出文本/行格式必须原样保留，不强行开窗套三段。可视化帧指标三段另建 `demo_frame_metrics.cpp`（见 `03` §10）。 |
| `demo_inspector` | `codespec/manual-test/11-widget.md` `TC-WIDGET-009` 断言左树与检视树类型和层级完全一致、含 `TextInput` 合法属性键；`TC-WIDGET-014` 断言读屏角色/名称、`Submit` 按钮与 `Checkbox` 状态。往树里加节点即破坏用例。`InspectorPanel` 扩展三段放新建 `demo_inspector_panel.cpp`（见 `02` §3）。 |
| `demo_state` | `07-state.md` `TC-STATE-001`/`002`/`005`/`007`：标题 `State · Aurora Demo`、启动 stderr 恰 1 行 `INF`；首屏 `count = 3`/`frozen = 3`/`list size = 2` 与 `State +1`/`List append` 按钮；`TC-STATE-005` 要求两帧**唯一像素差异是 `count` 行数字 3→4 字形（实测差异区 `x∈[134,148]`、`y∈[186,206]`），其余所有区域逐像素一致**。`effect`/`Subscription` 生命周期、`ReadOnlyState` 与跨线程 `MainQueue` 投递等进阶三段另建 `demo_state_advanced.cpp`（见 `03` §2）。 |
| `demo_async` | `07-state.md` `TC-STATE-003`/`004`/`007`：5 秒后 `result = done`；stderr 分类 `coro` 的行**恰 1 行** `INF`、消息为 `computed = 42` 且位置字段指向 `examples/demos/demo_async.cpp`；退出码 0 无 `ERR`/`FTL`。异步任务/超时/取消/`Resource` 三段另建 `demo_async_tasks.cpp` 等（见 `03` §2）。 |
| `demo_modifiers` | `12-modifier.md` `TC-MODIFIER-001` 至 `006`：标题 `Modifier · Aurora Demo`、尺寸 `520×520`、**清点窗口恰有 5 个示例控件**且文本自上而下严格为 `padding + background + border`、`Long text clipped to 160x28`、`clickable (tap callback)`、`align(Center) + size(120,40)`、`fill_max_width`；点击第 3 个打 `[modifiers] clicked` 而启动 stderr 恰 1 行无点击日志。修饰符逐项陈列另建 `demo_modifier_layout.cpp` 等（见 `03` §4）。 |
| `demo_event` | `09-event.md` 的 `TC-EVENT-001`/`002`/`005`：标题 `Event · Aurora Demo`、启动 `err.txt` 恰 1 行 `INF` 无点击日志；点击 `clickable area` 恰新增 1 行 `INF` `[event] clicked (MouseEvent dispatched to this widget)`、点空白无新增、`KeyCode::Enter =` 值匹配；20 次高频点击不重复派发且丢失率 ≤10%。事件类型字段展示另建 `demo_event_types.cpp`（见 `03` §5）。 |
| `demo_multitouch` | `09-event.md` 的 `TC-EVENT-001`/`003`/`004`/`006`/`007`：标题 `Multi-Touch · Aurora Demo`、启动恰 1 行 `INF`；`Drag me A`/`Drag me B` 独立拖拽捕获打 `[drag] A`/`[drag] B`；`Raw stream listener` 打 `[multitouch] points=... active=...`；`TC-EVENT-007` 锁定 **Tab 顺序严格 `Drag me A`→`Drag me B`→`Raw stream listener` 且一轮可聚焦控件数固定**。新增任何可聚焦控件即 FAIL；多点触控补充展示放 `demo_gestures.cpp` 内独立小节（见 `03` §5）。 |
| `demo_animation` | `08-animation.md`（`TC-ANIMATION-001` 至 `012`）与 `12-modifier.md`（`TC-MODIFIER-007`）共 13 个用例强锁：标题 `Animation · Aurora Demo`、尺寸 `520×1000`、用 `au::App()` 自驱循环故 `out.txt`/`err.txt` **均 0 行**；固定舞台与文案（`color pulse`、`Ping-pong scaling`、舞台下方紧接的三行 `curve@0.5 = `/`spring value = `/`keyframe@0.5 = ` 跨运行逐字一致、三循环行文案、`repeat(3) completed fired: 1 (must stay 1)`、倍率芯片 `1.00x`/`0.35x`/`0.00x freeze`、关键帧 `per-stop shaped = X, all-linear = Y` 等）。**它本身就是使用者动画综合首选参考**；`CurveKind` 全枚举与 `SpringDescription` 参数速查另建 `demo_animation_curves.cpp`（见 `03` §6）。 |
| `demo_app` | `TC-APP-001`：`au::App().title(...).size(...).view(...).run()` 流式入口，标题 `au::App() fluent wrapper`、尺寸 `420×300`、两行文本 `au::App() demo` 与 `surface: <整数>`、`out.txt` 与 `err.txt` 均 0 行。`App` 流式其余公开配置（`on_frame`/`overlay`/`frames`/`strict_mode` 等）另建 `demo_app_builder.cpp`（见 `03` §7）。 |
| `demo_app_lifecycle` | `TC-APP-002`：标题 `App Lifecycle · Aurora Demo` 尺寸 `520×440`、启动 `err.txt` 为空；`WindowState`/`WindowMode`/`ticks` 三行读数约 200ms 递增且最小化暂停；每次 WindowMode 变化 stderr **恰新增 1 行** `INF` `[AppLifecycle] WindowMode -> ...`；最大化时 `WindowState` 仍 `Visible`。该文件完整不动，三段验收路径直接引用 `TC-APP-002` 步骤。 |
| `demo_multi_window` | `TC-WINDOW-002` 至 `012`、`TC-APP-003` 至 `005` 等大量用例锁死：标题 `Aurora multi-window (main)` 尺寸 `520×380`、启动恰 1 行特定 `INF` 与 `windows = 1`；`New auxiliary window`（辅窗 `Auxiliary #1` 等）、`Close last auxiliary window`、`Open modal dialog (blocks main window)`（模态窗标题与尺寸固定，开启模态时 stderr **不增行**）、`Broadcast to all windows (bus)`（`broadcast #1` 等回显格式）、`Move main window to next display`、`Quit app (Application::quit)` 等全部按钮文案与日志格式；以及关主窗留辅窗语义。它自身已覆盖多窗口交互全链路；跨窗事件过滤与几何持久化进阶另建 `demo_window_collab.cpp`（见 `03` §11）。 |
| `demo_system_tray` | `TC-APP-010`/`011`：标题 `System tray · Aurora Demo` 尺寸 `520×340`、启动恰 1 行 `INF`；窗口三按钮 `Show balloon`/`Hide tray icon`/`Show tray icon` 与初始回显 `(no balloon yet)`；气泡标题 `Aurora`；右键菜单精确顺序 `Show balloon`、分隔符、`Hide icon`、`Show icon`、分隔符、`Quit` 与全部交互日志文本。该文件完整不动（交互态观察真实系统托盘图标）。 |
| `demo_hot_reload` | `TC-APP-007` 至 `009`：标题 `Hot reload · Aurora Demo` 尺寸 `640×300`；首次自动生成 `ui.json` 的默认树（`Column` 含 `Text` 文案与未声明 `value` 的 `TextInput` 占位符原文）及精确 stderr `[hot_reload] wrote default ui.json -- edit it to trigger a reload`；每次保存恰 1 行 `[hot_reload] tree rebuilt from ui.json`；未声明属性按路径保留输入文本；非法 JSON 不重建且 stderr 行数不变无 `ERR`。它自身三步即三段式参考，完整不动。 |
| `demo_ui_factory` | `TC-UI-001` 至 `004`：标题 `UI Factory · Aurora Demo` 尺寸 `480×420`；stdout 富树 dump **恰 7 行**（含 `└─`/`├─`，1 根 + 6 直接子节点）且无时间戳/级别、stderr 恰 1 行 `INF`；**源码中对 `au::ui::` 工厂函数的调用被静态清点为恰 6 次**（2 `label`、1 `button`、1 `input`、1 `checkbox`、1 `slider`），子类型序列 `Text, Text, Button, TextInput, Checkbox, Slider`；根 `set_id("demo-root")`、每行六字段与 `listeners` 断言固定。**连源码里 `au::ui::` 字符串调用次数都不能多写一次（注释里也别写 `au::ui::`）**，本文件一个字符都不动；其余 `au::ui` 工厂函数放新建 `demo_ui_factory_more.cpp`（见 `03` §10）。 |
| `demo_navigation` | `TC-NAVIGATION-001`/`002`/`003`：标题 `Navigation · Aurora Demo`、stderr 恰 1 行 `INF`、初始 `Navigator depth = 2`、`current route = about`、`Router has 'home' = true`；用例注记该载体只装配读数文本不装 `NavigatorHost` 属刻意口径。为免使用者误以为导航器不上屏，本文件不动，真实上屏的路由/转场三段另建 `demo_router_stage.cpp`（见 `03` §6）。 |
| `demo_baseline` | `TC-LAYOUT-005` 锁定三组固定场景标签（含 `Mixed font sizes (12 / 18 / 28pt)`）、20×20 白方块无基线对照、`padded text` 与按钮基线共线以及底部 `Note:` 说明文字（含 Column 配 `Baseline` 回退 `Start` 与降级诊断说明）。它本身就是 `Row` 基线对齐的专项参考，完整不动。 |
| `demo_theme_styles` | `TC-THEMING-005` 至 `012` 全链路锁定：十格五风格×明暗同屏陈列、点击格放大令牌表、三档对话框按钮序实开、Linux 双外壳与无桌面回落 Material 等。自身已是高密度风格专题页，完整不动。 |
| `demo_csd_gallery` | `TC-WINDOW-016`（预览窗点击零漂移）与 `TC-WINDOW-022`（Borderless/Frameless 自绘窗控钮行为）锁定预览窗几何位置与窗控行为。自身已是五档装饰策略对照载体，完整不动。 |
| `demo_net_http` | `TC-NET-007`/`008` 极严密锁定：标题 `Net HTTP · Aurora Demo` 尺寸 `620×320`；本地环回桩精确文案 `loading… (reload again within this pause to cut the exchange mid-flight)`、`seq=1  status=200  the socket is the truth`、`failed: http-protocol-error - peer closed before the body was complete` 与按钮 `reload`、`stop / resume serving`、取消日志关键字；设 `AURORA_INSPECTOR_PORT` 时 `/api/network` 与 `/api/network/request` JSON 字段集合及 `/quote` 请求字段精确匹配。**换行或加前缀都会 FAIL**，本文件完整不动。通用 HTTP/流/SSE/WebSocket 三段另建 `demo_net_client.cpp` 与 `demo_net_streams.cpp`（见 `03` §9）。 |
| `demo_glfw_surface` / `demo_gpu` / `demo_tui` | 特定后端开关、GPU/WGPU 探针或终端渲染专项载体，保持原后端专项形态，不套窗口三段式（未开启对应后端时按既有方式跳过或说明）。 |

**首节保留扩充（原锚点块置顶不动，后两节在下方追加）的非控件载体总表**：以下载体与 `01`/`02` 中标注「首节保留 / 原块置顶」的控件载体规则一致——原有首屏被测块（文案、数值、相对顺序、尺寸参数）完整保留在顶部，新增三段内容追加在其下方；若原文件走 `run_demo` 则保持原窗口标题/尺寸与单帧回退 PNG 文件名（不套 `run_sections_demo` 改名），若直装 `Application` 则保留原入口驱动、原启动日志（包括 0 行日志的契约）与既有回退输出：

| 载体 | 首节必须原样锁定的锚点（已核实） |
| --- | --- |
| `demo_overflow` | `TC-LAYOUT-006`/`007`：首屏四张卡片标注依次 `Visible`/`Hidden`/`Clip`/`Scroll`、150×60 绿容器内 260×120 红块（及蓝块）与 Scroll 卡上方说明文字位置不动；`Scroll` 滚轮步长 16dp、最大夹取位移与 `Hidden` 不消费滚轮语义不改。基类 `overflow_strategy` 四值扩充放后两节（见 `03` §4）。 |
| `demo_visual_effects` | `TC-RENDER-008`/`009`：首屏 `blend_mode: Multiply + blue tint` 块与 `shader_mask: LinearFade` 块的文案、白底卡片、混合与遮罩参数及相邻独立块保持原样（`cache_layer` 相邻块亦保留），其余特效参数展开放后两节。 |
| `demo_tooltip_context` | `TC-RENDER-010`：首屏 `This text is blurred` 模糊块与其上方两行清晰文本的原文、字号、`blur` 参数与相对位置不动；`tooltip`/`context_menu` 三段在后两节展开。 |
| `demo_serialization` | `TC-WIDGET-005`：`patch ops =`（保持较小正整数，原 diff 两树仅第二行 `world`→`aurora` 差异）与 `WidgetRegistry type count =`（保持等于 `aurora_cli components` 的 73）两行读数原文与前缀不动；**严禁在扩充代码里向全局 `WidgetRegistry` 注册新类型**导致计数偏离 73。序列化/diff/校验三段追加在后。 |
| `demo_navigator` | `TC-NAVIGATION-001`/`004`（及相关用例）：保留 `Application` 自驱帧循环方式、stdout/stderr **0 行**（不得引入任何 `run_demo` 或业务启动日志）、首屏 `Home` 页面显示与按钮精确文案 `Open home/detail/settings (deep link)` 点击后一次直达 `Settings`（不闪中间 `Detail` 页）。后两节在其下方追加 URI 深链扩展演示（见 `03` §6）。 |
| `demo_notification` / `demo_os_hotkey` | 未被 `manual-test` 功能用例引用，但保留原文件 `Application` 建窗/事件泵入口与首屏原状态行、原按钮文案与触发逻辑不动（`demo_notification` 还含 `/api/tree` 无人值守取证说明与激活回调注册，保留原状）；后两节用独立状态标签追加非控件组合三段（见 `03` §7）。 |

`demo_asset_gallery` 已是完整资产管线专题陈列载体，保持原样作为使用者资产加载参考；滚动吸附参数已在 `02` 的 `Scroll`/`LazyList`/`GridView`/`LazyRow` 行完整演示，`demo_scroll_snap` 对应文件保持现状不强行套三段。

## 4 载体、E2E golden 与 manual-test 保护规则

### 4.1 载体命名与文件组织

- 原则 1 控件 1 独立可执行目标；既有合组文件（`demo_pickers` 等）不拆文件，在文件内用清晰的分节注释与界面标题按控件分块，每块各自完整呈现该控件的三段（或首节保留合组对照，随后每个控件各自小节展开三段）。
- 既有文件名全部保留不改（`CMake` 目标名与 `manual-test` 启动的构建输出目录下可执行文件名均依赖源文件 stem）。
- 新建文件命名：`demo_<snake_case_name>.cpp`（如 `demo_media_query.cpp`），由 `AuroraDemos.cmake` GLOB 自动收集，不改 CMake 列表。新增源文件后若构建系统未自动重跑 configure，手动执行一次 `cmake --preset ninja`。
- 文件头注释规范：用 `//` 写清该文件覆盖哪些控件与哪些三节场景；凡引用 `manual-test` 的载体，文件头写一行锚点提示注释，如 `// manual-test anchors: TC-RENDER-013, TC-EVENT-011 (keep default section text and coordinates)`，提醒后续维护者不要挪动首节锚点。普通注释用 `//`，不要在函数体内写 `///<`（见 §5）。

### 4.2 E2E golden 场景同源硬约束

- `examples/demos/scenes/scene_registry.h` 固定注册 4 个场景：
  - `solid_rect`（320×200，窗口标题 `""`）：`build_solid_rect()` 还被 `tests/unit/utest_e2e_harness.cpp` 和 `tests/e2e/etest_smoke_render.cpp` 直接调用。
  - `column`（560×560，标题 `"Column · Aurora Demo"`）：`build_column()`。
  - `scroll`（520×420，标题 `"Scroll · Aurora Demo"`）：`build_scroll()`，`requires_scale_one`。
  - `dismissible`（520×420，标题 `"Dismissible · Aurora Demo"`）：`build_dismissible()`。
- `tests/e2e/etest_smoke_render.cpp` 包含 `examples/demos/scenes/scene_registry.h`，用固定 `AURORA_SCENE_BUDGETS[]`（`column`/`scroll`/`dismissible` 像素差预算 4096）与 `tests/golden/e2e_*.png` 做像素比对。`ARCHITECTURE.md` 规定场景层与 demo 同源、禁止复制 demo UI 到测试里。
- 因此对 `demo_column.cpp`、`demo_scroll.cpp`、`demo_dismissible.cpp` 的唯一合法三段改造方式：
  - `scenes/scene_*.h` 与 `scene_registry.h` **完全不碰**，不在 `scene_registry.h` 里新增三段式场景条目。
  - 三个薄壳 `demo_*.cpp` 的 **`1 Default` 节直接调用并放置 `aurora::demo_scenes::build_<x>()` 返回的原节点**（复用，不是把构建代码抄一遍！注意 `demo_column` 与 `demo_scroll` 的 `build_<x>()` 本身包含窗口根容器，直接嵌入时保持其固有尺寸与默认内容不变）。原 `run_demo` 窗口标题、尺寸参数保持现值（`column` 与 `dismissible` 外层构造若经 `Application` 直装则保留原方式与参数）。
  - `2 Properties` 与 `3 Linkages` 另用新构造的控件实例放在 `Default` 之后；`demo_dismissible.cpp` 若用 `Application` 包根节点，改用 `run_sections_demo` 时须先确认其 manual-test 对该文件启动与窗口的断言（改前 grep `demo_dismissible` 于 `codespec/manual-test/`），有冲突就保留原入口方式把三节塞进根节点。

### 4.3 `manual-test` 人工用例锚点保护策略

- 事实规模：`codespec/manual-test/` 下 25 份文档中，`demo_` 前缀引用字面串去重共 66 个（含少量图片/路径名子串片段），覆盖约 60 个独立 `demo_*` 可执行目标（其中 `demo_multi_window` 被引 39 处、`demo_animation` 32 处、`demo_inspector_server` 31 处、`demo_core` 23 处、`demo_env` 与 `demo_async` 各 16 处等）。判定为「扩充」或「修改」的载体，**动手改码前第一步必须执行检索**：在 `codespec/manual-test/` 中 grep 该文件名，把命中的用例编号（`TC-<MODULE>-NNN`）与断言要点写进文件头 `manual-test anchors` 注释和提交说明。
- 不冲突扩充五原则（适用于所有非硬保留、但被 manual-test 引用的扩充型载体）：
  1. **首屏首节锚点块原样保留**：`1 Default` 直接放置原有的完整首屏根子树（原文案、原标签、原初始数值、原段落相对顺序），不往锚点上方插任何控件或说明行；新增 `2 Properties` 与 `3 Linkages` 追加在其下方。若原有内容加三节超出窗口高度需要 `Scroll` 承载，确保 `Scroll` 初始偏移为 0 且首节排版与未包 `Scroll` 时首屏完全一致，并在验收时实测锚点元素屏幕坐标未移动（如 `demo_button` 首行 `-1`/`+1`/`reset` 按钮的墨水带位置与 `corner_radius`/`padding`/`font_size` 数值）。
  2. **窗口标题与尺寸参数不改**：`run_demo` / `run_sections_demo` 的 `title`、`w`、`h` 保持原值（manual-test 常断言如 `TextInput · Aurora Demo`、`520×380` dp、`Event · Aurora Demo`、`State · Aurora Demo` 等）。
  3. **启动日志契约不破**：建窗成功路径启动仅输出 1 行 `INF`（保持 `[run_demo] window shown: <title>(close window to exit)` 原文），无 `ERR`/`FTL`，不额外增加启动 banner 或自检日志；点击、滑动等交互过程可以像 `demo_button` 现状一样打业务日志，但新增交互不制造非预期 `ERR`/`FTL`。直装 `Application` 的载体不新增任何启动期 `AURORA_LOG_*`。
  4. **既有快捷键、命令与回调文案不改**：如 `demo_command_palette` 用 `Application` 直装，保留既有命令、状态卡文案（`Executed: Say Hello`、`Executed: Invert Theme` 等）与 `⌘H`、`⌘T`、`⌘K`、Esc 行为，新增的三段内容只能作为不改快捷键路由的补充演示（若新增演示热键会占用或改变原热键映射，一律不用全局热键，改用按钮触发）。`demo_theme` 首屏保留 `TC-THEMING-001` 至 `004` 断言的浅色与深色两个 `ThemeProvider` 作用域并排呈现（首节直接用它），新增内容放在两作用域并排块之后且不改变并排块尺寸与位置。`demo_lazy_list` 除保留首节万行列表与行文本编号外，还须保留窗口标题 `LazyList · Aurora Demo` 与启动 stderr 恰 1 行 `INF`（`TC-WIDGET-001` 预期第 5 条写死）。`demo_icon_gallery` 完整保留亮/暗两段（各含 16/20/24/32 dp 图标与常态/禁用/边框三个 `IconButton`、`icon button` 文字与 toast 文案）与回退 PNG 裸文件名（`Icon gallery - Aurora Demo.png`，分隔符是 ` - `），Icon 与 IconButton 的三段小节追加在两段之后、不拆散原两段。
  5. **不改 `manual-test` 文档**：只有出现「旧断言与正确的新架构行为本身矛盾」且无法靠追加解决时才允许改 manual-test，且必须同批按 `tools/check/check_manual_test_format.py` 全规则改：标题 `#### TC-<MODULE>-<NNN>`（模块名由文件名推导，如 `06-render.md` 对应 `RENDER`）、编号首个 `001` 且严格递增唯一、六个固定字段按序非空（`用例编号`、`测试目的`、`前置条件`、`依赖用例`、`操作步骤`、`预期结果`）、`依赖用例` 为 `无` 或同模块前序升序 ID、`操作步骤` 从 1 连续编号且纯执行步尾注 `（纯执行，无预期结果）`、`预期结果` 编号为步骤号严格升序子集且恰好覆盖所有非纯执行步、第 3 节记录表每用例一行 8 列且结果域为 `PASS`/`FAIL`/`BLOCKED`/`SKIP`（禁 `-`/`TBD`/`N/A`）。改后必跑该检查脚本。

## 5 编码与门禁验收标准

### 5.1 代码规范与静态门禁陷阱（均已核实脚本实现）

1. 字符串字面量禁中文：`check_no_cjk_literals` 扫 `include`、`src`、`examples`、`tests`、`tools`、`cmake`。所有 UI 文案、标签、按钮字、日志消息一律写英文 ASCII（中文只允许出现在 `//` 注释和文档里）。不要用肉眼可见中文标签当 demo 标题。
2. 禁止直触标准输出：demo 日志走 `AURORA_LOG_*`（stderr），严禁 `printf`、`std::cout`、`std::cerr`（`check_no_stdout` 与规则 8）。需要把状态显示给用户看时，更新界面里的 `State` 文本或走 `AURORA_LOG_INFO`。
3. `clang-format` 与未跟踪新文件陷阱：`tools/check/run_clang_format.py` 默认用 `git ls-files` 枚举受控文件，只有 fallback 才走文件系统扫描，`--include` 也只是对 `git ls-files` 结果再过滤。因此**新建但未 `git add` 的 `demo_*.cpp` 不会被 format 门禁扫到，会造成「本地假绿、CI 挂红」**。提交前本地验收新文件必须二选一：
   - 执行 `git add -N <新文件路径>`（仅加入 intent-to-add，不暂存内容，之后 `git ls-files` 可见；用户要求不 `git add` 时改用下一项）；
   - 或直接显式运行 `clang-format --style=file:<仓库根>/.clang-format --dry-run --Werror <文件路径>` 与 `--fix` 检查每一个新文件（`run_clang_format.py` 钉死 `--style=file:` 仓库 `.clang-format`，不能用默认 LLVM 风格代替）。CMake 目标为 `format-check` 与 `format`。
4. `clang-tidy` 与 `.clang-tidy` 命名/行为约束：
   - `HeaderFilterRegex` 包含 `examples`，所以 `demo_common.h` 里的共享 helper 也同样被 tidy 检查（会被每个包含它的 TU 触发，头文件内非模板函数须 `inline` 或 `static`，避免多重定义链接错误）。
   - 命名规则强制：类/结构体 `CamelCase`；函数、方法、局部变量、参数、局部常量一律 `lower_case`（snake_case，变量名写 `text_input` 不写 `textInput`）；非静态成员尾部带 `_`；全局常量须 `AURORA_` 前缀全大写（或者直接放函数内当局部 `constexpr` 最省事）；宏 `AURORA_` 全大写。
   - 开启 `bugprone-*`、`modernize-*`、`performance-*`、`readability-*`、`cppcoreguidelines-*`、`clang-analyzer-*`（含 `bugprone-exception-escape`）。`main` 标准写法沿用现有 demo：
     `// NOLINTNEXTLINE(bugprone-exception-escape)` 紧邻下一行 `auto main() -> int {`。
   - `check_nolint_layout.py` 扫 `examples/`：转 `std::function` 的回调若抛 `bugprone-exception-escape` 等告警，NOLINT 必须带具体原因（或紧凑的单行说明放在该 NOLINT 行上方且不与代码隔开）；硬性布局规则：`NOLINTNEXTLINE` 与目标代码行之间**不能插任何注释或空行**、普通注释散文里不要包含 `NOLINT` 字样、`// NOLINT(...)` 的括号必须在单行闭合且该行不超过 120 列。
   - 本地 clang-tidy 权威口径按既定工程约束：**`--jobs 1`（必要时最多 2）**，禁止 `--jobs >= 4`（历史实测高并发下同一份输入告警数会波动造成假绿）。
5. 文档注释门禁 `check_doc_comments.py`：`DEFAULT_ROOTS` 包含 `examples`。`examples/` 非 `public_api` 不强制 `@param`/`@return` 全矩阵，但函数体内禁止写 `///<` 尾注（`DOC-R8`），`@example` 路径若写必须真实存在（`DOC-R7`）。demo 里的普通说明统一用 `//`，共享 helper 函数上方若写 `///` 块注释就按规范写完整。
6. 禁本机绝对路径与禁用编号：代码和文档都不得出现本机盘符路径，也不在 `codespec/` 文档里以路径形式引用构建目录（规则 11 禁引 `build*/` 目录路径；描述生成图片时统一写「构建输出目录下生成 `<slug>_default.png` 等三张分区图」或只写裸文件名 `` `<slug>_default.png` ``，执行构建命令时按 `AGENTS.md` 原样命令书写除外），也不写优先级代号、里程碑代号、英文阶段编号或带英文步骤序号的任务阶段词（代码注释同样遵守）。
7. 平台与特性分支宏规范（同源 `SPEC.PLATFORM.ZERO-IFDEF.001` / `check_platform_macros`）：demo 源码中判断平台与后端差异一律使用规范平台宏 `AURORA_PLATFORM_WINDOWS`、`AURORA_PLATFORM_MACOS`、`AURORA_PLATFORM_LINUX`、`AURORA_PLATFORM_WASM` 等 `AURORA_PLATFORM_*` 宏与 `AURORA_ENABLE_*` 特性开关（用 `#ifdef AURORA_ENABLE_AUDIO` 或 `#if defined(...)` 形式），**严禁写 `_WIN32`、`__linux__`、`__APPLE__`、`__x86_64__` 等原始平台/架构/位宽宏**。开启分支关闭时须提供不引用受限头文件/符号的降级说明页分支，保证目标始终可编译、可运行、退出码 0。

### 5.2 构建、测试与逐文件验收清单

每个载体改造或新建后，按以下清单逐项打勾（写入各批次进度核对表，不另起静态属性扫描门禁）：

1. 构建通过：在仓库根执行 `cmake --build build --target demo_<x>` 单目标通过；批次收尾执行全量 `cmake --build build --target demos`（CI `core(linux-gcc-release)` 会全量编译 `demos`）与 `cmake --build build --target demos-smoke`（固定 10 个：`demo_button`、`demo_text`、`demo_form`、`demo_line_chart`、`demo_animation`、`demo_i18n`、`demo_image_view`、`demo_multi_window`、`demo_command_palette`、`demo_inspector`——其中 `demo_button` 是本计划样板，改后必跑 smoke）。Windows/macOS CI 编 `demos-smoke`，Linux CI 全量编 `demos` 并跑 `format-check`。
2. 三段内容核验：人工或远程检视确认 `1 Default`、`2 Properties`、`3 Linkages` 三节存在且标题正确；第二节每个非基类 `props` 属性（含 `Text.overflow`、`Skeleton.width/height`、`TitleBar.height` 例外）都有对应标签样件，复合属性子字段已展开，回落属性有 `inherited`/`explicit` 双例，枚举值全覆盖；每个属性样件标签注明真实写入方式且该方式已在 `01`/`02` 核对；`props`/`events` 行清单自检 100% 覆盖。
3. 无头分区 PNG 核验（适用 `run_sections_demo` 载体）：在无窗口/回退模式下退出码为 0，输出目录生成非空的 `<slug>_default.png`、`<slug>_properties.png`、`<slug>_linkages.png` 三张图，且目视确认每张图内容完整未截断。保留型载体则确认其原有回退 PNG 文件名与退出码不变。
4. 交互与联动核验：点击、输入、切换开关能驱动第三节舞台反馈；涉及焦点/文本的联动在真实窗口下生效；涉及网络/存储/对话框的场景在隔离夹具下结果确定。
5. `manual-test` 零回归：所有标记为 `manual-test anchors` 的断言点（坐标、文本、快捷键、日志行数、窗口标题与尺寸）逐一比对未变；所有在 §3.2 标记为硬保留的载体 `git diff` 均为空（逐一核对改动文件列表不含这些路径）。
6. 静态与规范门禁通过：针对改动文件运行 `run_clang_format.py`（或显式 `clang-format --style=file:...` 覆盖未跟踪新文件）、本地 `--jobs 1` 的增量 clang-tidy、`check_nolint_layout.py`（经 `ctest` 或对应脚本）、`check_doc_comments.py`、`check_no_cjk_literals.py`、`check_no_hardcoded_paths.py` 以及 `ctest --preset ninja-test` 全量门禁。文档改动后跑 `check_codespec_xref.py`、`check_doc_budget.py`，并按 `tools/gen/gen_codespec_index.py` 与 `check_codespec_index.py` 实测规则处理/核对索引生成物（生成物只由脚本生成，不手改）。

## 6 推进方式与样板验收

### 6.1 样板先行（两个文件加共享头）

样板目标：用最少的载体把「manual-test 锚点保留 + 三段模板 + `run_sections_demo` 分区回退 + `demo_common.h` helper 过 tidy/format」这条链路全部验证一遍，再向 90 多个文件复制。

- `demo_common.h`：新增共享辅助（全部用 snake_case 自由函数名或局部 `constexpr`，遵循 `.clang-tidy` 与 `check_nolint_layout`），提供三段标题/属性标签小组件、最小分组容器、`make_demo_sections` 与 `run_sections_demo`（含无头三 PNG 独立渲染与逐字一致的 `[run_demo] window shown:` 启动日志），并提供属性样件封装 `demo_prop_specimen(label, node)` 与回落双例并排辅助。既有 `run_demo`、`Card`、`gap`、`pal` 等原函数保持原签名与行为，不影响其他未改造 demo。
- 样板一 `demo_button.cpp`：
  - 现状锚点（已核实）：标题 `"Button · Aurora Demo"`、尺寸 `520.0F, 440.0F`；首节根 `Card` 内原顺序为 `GradientTitle{"Button widget"}`、说明 `Text`、`-1`/`+1`/`reset` 三按钮 + 计数文本的 `btn_row`、`Filled`/`Tonal`/`Outlined`/`Text` 四档 `variant_row`、`Small tier` 行、SVG 说明与图标三按钮行。`manual-test` 在 `11-widget.md` 的视觉一致性用例中断言首组三按钮（`-1`/`+1`/`reset`）墨水带重合、同高且文字垂直居中，`corner_radius` 均 `6.0`、`padding` 均 `{top 6, left 12, right 12, bottom 6}`、`font_size` 均 `14`。
  - 改造方式：把上述现有 `btn_row`、`variant_row`、`metric_row`、`icon_row` 原样保留在 `1 Default` 顶部区域（连同 `GradientTitle` 与说明行顺序不动，不往它们上方加任何东西），`2 Properties` 与 `3 Linkages` 接在其后。外层加 `Scroll` 时验证首屏三按钮客户区位置与 `corner_radius`/`padding`/`font_size` 不变。`Button` 的 20 个非基类属性按 `01` 对应行逐项出全（含 `IconSlot` 子字段展开、`EdgeInsets` 双例、`by_variant` 色双例与主题回落双例、事件 `on_click` 在第三节演示）。
- 样板二 `demo_text_input.cpp`：
  - 现状锚点（已核实 16 行原文）：标题 `"TextInput · Aurora Demo"`、尺寸 `520.0F, 380.0F`、启动恰 1 行 `INF` 且无 `ERR`/`FTL`；`1 Default` 原根内容严格保留：依次为 `GradientTitle{"TextInput widget"}`、`gap(12)`、`Text{"Single-line text input"}`、空值输入框（`placeholder="Type your name…"`）、`gap(8)`、`Text{"Pre-filled value example"}`、预填值输入框（`value="Ada Lovelace"`、`placeholder="placeholder"`）。
  - 被断言点：`TC-RENDER-013` 点击 `Pre-filled value example` 下方输入框后 Ctrl+A 全选高亮覆盖 `Ada Lovelace`；`TC-EVENT-011` 点击预填 `Ada Lovelace` 的第二个输入框后 ⌘A/⌘C 剪贴板恰为 `Ada Lovelace`；`11-widget.md` 输入法清空输入用例（`TC-WIDGET-013`）也用本载体。
  - 改造方式：`1 Default` 完全保留上述原始子项顺序与文本（不改动原有两框内容），新增 `2 Properties`（20 个非基类属性全出，聚焦/选区类配可见性前置说明与聚焦按钮，`direction` 出未表态/LTR/RTL 三档）和 `3 Linkages`（含 `on_focus_change` 虚钩子观察、组合输入与 `max_length`/`obscure_text`/`read_only` 联动等）追加在下方。若外层加 `Scroll` 必须保证原两个输入框首屏屏幕位置完全不变，验收时实测 Ctrl+A 与剪贴板步骤可用。

### 6.2 批量推进顺序

- 样板验收（构建、`demos-smoke`、上述两条 manual-test 用例步骤人工复核、format/tidy/静态门禁全过）通过后再批量展开。
- 顺序：先 `01-widgets-input.md`（17 个输入控件），再 `02-widgets-layout-display.md`（61 个 schema 控件加 §3 schema 外构件），最后 `03-features.md`（非控件能力）。每完成一批在对应表「载体」列或批次清单标注已完成状态（标注在单独进度小节，不改表格四列结构以免破坏自检脚本），按用户指令再决定是否 git 提交或推送（本计划不含自动提交/推送）。

## 7 文档索引

- `codespec/demo-plan/00-overview.md`：总纲、属性写入与回落规则、门禁与保护策略（本文件）。
- `codespec/demo-plan/01-widgets-input.md`：17 个输入类 schema 控件的三段清单与逐属性真实写入方式。
- `codespec/demo-plan/02-widgets-layout-display.md`：61 个布局 / 显示 / 数据 / 媒体类 schema 控件（与 `01` 合计恰好覆盖 schema 78 个 widget）及 §3 的 7 个 schema 外控件与构件（`Dialog`、`CommandPalette`、`InspectorPanel`、`LayoutBuilder`、`Lifecycle`、`NavigatorHost`、`WindowResizeGrip`）和 `recipes` 配方。
- `codespec/demo-plan/03-features.md`：非控件能力逐项纳入 / 不纳入判断、载体归属与计划内容。
