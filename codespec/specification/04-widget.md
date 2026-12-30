# 控件（widget）

> 覆盖 `include/aurora/widget/`（77 个头文件）、`include/aurora/ui/` 与根级 `todo.h`。
> 本文件是控件清单、`Props` 约定、自描述契约与可定制性契约的**唯一权威**。
> 绘制与文本内核见 [`03-layout-render.md`](03-layout-render.md#8-渲染核心) §8；序列化契约见 [`08-tooling.md`](08-tooling.md)；响应式属性见 [`02-state.md`](02-state.md#22-三档名字) §2.2。

---

## 1 模块范围

| 关注点 | 头文件 |
|:---|:---|
| 基类与容器 | `widget.h`、`containers.h`、`stack.h` |
| 自描述与属性 IO | `descriptor.h`、`props_io.h` |
| 序列化 / 代码生成 / YAML | `serialization.h`、`codegen.h`、`yaml.h` |
| 文本 | `text.h`、`rich_text.h`、`text_span.h`、`rich_text_edit.h`、`text_input.h` |
| 输入与选择 | `button.h`、`checkbox.h`、`switch.h`、`slider.h`、`dropdown.h`、`radio_spin.h`、`segmented_control.h`、`pickers.h` |
| 布局与滚动 | `grid.h`、`grid_view.h`、`lazy_list.h`、`lazy_row.h`、`scroll.h`、`spacer.h`、`divider.h`、`splitter.h`、`layout_builder.h`、`layout_query.h` |
| 结构控制 | `show.h`、`repeater.h`、`lifecycle.h`、`timer.h`、`provider.h` |
| 无障碍语义树 | `a11y_tree.h`（几何盒 / Name 回退链 / 递归节点与整树构建：`build_accessibility_tree`）、`a11y_diff.h`（`TreeSnapshot` / `NodeSnapshot` / `TreeDiff` / `build_tree_snapshot`）。二者需 `Widget` 完整定义，故归本层；纯类型与桥抽象留在 [`01-core.md`](01-core.md#72-无障碍基础a11y) §7.2 |
| 容器与导航壳 | `drawer.h`、`tab_bar.h`、`menu_bar.h`、`toolbar.h`、`title_bar.h`、`dialog.h`、`popup.h`、`toast.h`、`expansion_panel.h`、`stepper.h`、`bottom_nav_bar.h` |
| 绘制与占位 | `canvas.h`、`placeholder.h`、`skeleton.h`、`progress.h`、`image_widget.h`、`chip.h`、`form.h` |
| 图标 | `icon_widget.h`（`Icon` / `IconButton`）；值类型与注册表在 `icon/icon.h`、SVG 光栅缓存在 `icon/icon_svg.h`（绘制通道契约见 [`03-layout-render.md`](03-layout-render.md#82-fontengine) §8.2「图标绘制通道」） |
| 数据展示与跨域控件 | `data_widgets.h`（`DataTable`/`TreeView`/`ListView`）；另散布于 `media/video_player.h`、`media/video_controls.h`、`navigation/hero.h`、`app/perf_overlay.h` |
| 工厂与配方 | `recipes.h`、根级 `include/aurora/ui/` |
| 调试 | `inspect.h`、`inspector_panel.h` |

---

## 2 控件基类契约

`Widget`（`widget/widget.h`）是所有控件的基类。继承层级 **≤ 3 层**：叶控件统一继承中间基类 `LeafWidget`（`Widget → LeafWidget → Xxx`，`LeafWidget` 定义于 `widget.h`），多子容器继承 `Container`，单子容器继承 `SingleChild`，两者均最终继承 `Widget`。

### 2.1 类型标识与自描述

| 成员 | 签名 | 位置 |
|:---|:---|:---|
| `type_name()` | `[[nodiscard]] virtual auto type_name() const -> const char *` —— 纯虚 | `widget.h` |
| `describe()` | `[[nodiscard]] virtual auto describe() const -> WidgetDescriptor` | `widget.h` |
| `collect_signals(out)` | `virtual auto collect_signals(StateSink&) -> void` | `widget.h` |
| `child_nodes()` | `[[nodiscard]] virtual auto child_nodes() const -> const std::vector<Node>&` | `widget.h` |

各具体控件另提供**静态** `describe_static()`（例如 `au::Button::describe_static()`，见 `button.h`），便于无需实例即可查询元数据。`describe_static()` 不是 `Widget` 的虚成员。

**自描述结构**（`widget/descriptor.h`）：

```cpp
struct WidgetDescriptor {
    std::string name;                        // 控件类型名，如 "Button"
    std::string ns = "aurora";               // 命名空间
    std::vector<PropDescriptor> properties;  // 属性列表
    std::vector<std::string> events;         // 事件 / 回调名，如 ["on_click"]
    std::string children_policy;             // "none" | "single" | "multiple"
    std::vector<std::string> allowed_child_types;  // 合法子类型（空 = 任意）
    std::vector<std::string> invariants;           // 控件级不变量描述
    std::vector<std::string> examples;             // 构造示例代码
};
```

**属性元数据**（`descriptor.h`）：

```cpp
struct PropDescriptor {
    std::string name;                    // 序列化键名，如 "label"
    std::string type;                    // C++ 类型名，如 "LocalizedString"
    std::string default_value;           // 字符串化默认值，如 "\"\""
    bool required = false;
    std::string note;
    // JSON Schema 约束字段（编译期零开销，仅 Schema 生成时读取）
    std::string json_type;
    std::vector<std::string> enum_values;
    std::string min_value, max_value, pattern, constraint;
    std::vector<std::string> requires_props;   // 属性依赖
    std::vector<std::string> conflicts_with;   // 属性互斥
    std::string enum_cpp;                      // 枚举 C++ 相对 aurora 限定路径（如 "DrawerSide"、"webview::WebViewMode"）；非枚举为空
    bool flags = false;                        // 是否位掩码 flags 枚举（JSON 值为成员名数组）；仅 flags 属性为 true
};
```

**批量发现**：`serialization::component_schema(name) -> Json`（`widget/serialization.h`，属 `aurora::serialization`）与 `list_all_schemas() -> std::vector<Json>`（`serialization.h`，属 `aurora` 命名空间）。`aurora::Inspector` 门面（`inspector/inspector_api.h`）另提供静态 `Inspector::component_schema(std::string_view)`（`inspector_api.h`）。

**schema 缓存与注册失效联动**：`component_schema` 按类型名缓存构建结果（限 UI 线程，非线程安全），`WidgetRegistry::register_factory` 同名重注册时会失效该类型的缓存项——重注册后再取必为新工厂实例的属性面，杜绝反射面返回陈旧 schema。新类型注册不污染既有键；未注册类型不入缓存。

`descriptor_to_json(...)` 把描述符序列化为 JSON（两个重载），供 `component_schema` 与 `gen_api` 消费；枚举描述行稀疏输出 `enum` 数组、`enum_cpp`（非空）与 `flags`（仅在为 `true` 时）。`build_component_schema` 对公共布局键 `overflow` 赋 `type = "OverflowStrategy"`、`enum_cpp = "OverflowStrategy"` 与 `enum = ["Visible","Hidden","Clip","Scroll"]`，`default` 为控件当前成员名（默认 `"Visible"`）。

```cpp
auto info = au::Button::describe_static();
// info.name == "Button"
// info.properties[0].name == "label", .type == "LocalizedString", .required == true
// info.events == ["on_click"]
// info.children_policy == "none"
```

### 2.2 属性值验证

`validate_prop<T>(json, desc) -> Result<T>`（`descriptor.h`）按 `PropDescriptor` 的约束校验 JSON 值；枚举属性经 `PropCodec<E>`（`EnumPropCodec<E>` 基座，`AURORA_PROP_ENUM_CODEC` 共 22 个特化）的 `validate` 严格校验：普通枚举只收成员名 JSON 字符串（非字符串同样失败），flags 收非空成员名数组（`None` 单值、污位/重复/混合非法形态拒绝），失败统一返回 `ErrorCode::GeneralInvalidEnumValue` 与静态候选 hint；`prop_bare_checked` 以 `Diagnostics::degraded(checked.error(), {.where = entry.name})` 上报并拒写、保持原值，不再静默回落默认值。`18` 对公开枚举 JSON 函数（`props_io.h` 13 对、`button.h` 2 对、`divider.h` 1 对、`web_view.h` 1 对、`chart_common.h` 1 对）已删除；`ChartLegendSpec` 值对象读侧仍以 `from_string<LegendPosition>` 的 `value_or(LegendPosition::Top)` 回退。

手写控件枚举序列化统一按成员名读写并保留拒写诊断：`Widget` 基类 `overflow` 与 `Text` 的 `text_overflow` 是两个独立键（`Text` 默认只落基类 `"overflow": "Visible"`，`"text_overflow"` 仅在表态后出现且缺省为 `"Clip"` 而非 `default_expr`）；`Drawer.side` / `Splitter.orientation` / `ToastHost.position` / `Stack.alignment` / `Stack.fit` / `Dismissible.axis` 等行与描述符同步对齐；`ToastHost` 补齐 `deserialize_props` 枚举拒绝路径；`Grid` / `LazyList` 的 `snap_alignment` 描述行补 `enum_cpp: "ScrollSnapAlignment"`。硬编码的 `validate_enum_string` 与宽容 `json_to_*` 写路径均已移除。

`validate_or_default<T>(json, desc, fallback)`（`descriptor.h`）是反序列化侧的降级助手：校验非法时经 `Diagnostics::degraded` 上报并回退默认值；严格模式下 `degraded` 升级为硬失败。

约束串解析（`parse_constraint_float` / `parse_constraint_int`）在遇到坏串时**降级为跳过该约束**，绝不终止进程。

### 2.3 生命周期与虚拟回调

| 回调 | 签名 | 位置 |
|:---|:---|:---|
| `on_layout(const Constraints&, const BuildContext&) -> Size` | 纯虚 | `widget.h` |
| `on_paint(Painter&, const Rect& bounds, const BuildContext&) -> void` | 纯虚 | `widget.h` |
| `on_hit_test(const Point& local, const Rect& bounds, const BuildContext&) -> Widget*` | 默认返回 `nullptr`（叶控件无子可下探）；后代命中由 `on_hit_test_chain` 递归提供，容器覆写 | `widget.h` |
| `on_mount(const BuildContext&) -> void` | 挂载后恰好一次。`Widget::mount` 递归下发，见 §2.3.1 | `widget.h` |
| `on_unmount(const BuildContext&) -> void` | 卸载时恰好一次，与 `on_mount` 对称（protected，缺省空实现）。拿到的 `ctx` 是**当初挂载的那一份**，不是发起卸载的那份 | `widget.h` |
| `tick(time_point) -> void` | 框架容器基类可覆写的公开入口（见下） | `widget.h` |
| `tick_gestures(time_point) -> void` | 手势推进 | `widget.h` |
| `on_scroll(ScrollEvent&) -> void` | 滚轮入口：默认按 `overflow_` 的内建滑窗夹取滚动并写 `remaining_y` 余量；真实滚动控件覆写（路由见 [`05-event-navigation.md` §3.3](05-event-navigation.md#33-嵌套滚动协调滚轮余量上冒)） | `widget.h` |
| `wants_scroll() -> bool` | 是否参与滚轮命中链路由。默认 = 声明了 `OverflowStrategy::Scroll`；`Scroll` / `LazyList` / `LazyRow` / `GridView` / `PullToRefresh` 覆写为 `true`，保证嵌套时**最深滚动者优先** | `widget.h` |
| `is_sticky_header() -> bool` | 是否为吸顶头部（`StickyHeader` 覆写为 `true`），供滚动宿主在 blit 后以覆盖层按 pin 位重绘 | `widget.h` |
| `extra_hit_box(ctx, ancestor_offset = {0,0}) -> std::optional<Rect>` | 追加命中盒：**覆盖绘制**（面板画在自身布局盒之外）的控件在此声明那段区域（本地坐标），祖先下降闸据此并入判定；缺省 `std::nullopt` = 不追加（可命中区 == 自身布局盒）。位于 **public 区**：祖先要跨对象查询子控件的声明。`ancestor_offset` 是本控件原点在视口坐标系中的 y（祖先下降时累加、带默认值），**只在需要按「离视口多远」决定几何时**用（如面板翻转），纯本地几何的覆写方忽略即可。详见 [`05-event-navigation.md` §3.2.1](05-event-navigation.md#321-覆盖绘制与命中链追加命中盒) / §3.2.2 | `widget.h` |
| `covers_extra_hit_box(local, ctx, ancestor_offset = {0,0}) -> bool` | 追加盒**聚合**判定入口（非虚）：祖先的下降闸调它，问的是「以本控件为根的**子树**是否覆盖此局部点」（自身申报 ∪ 逐子节点折算递归），故孙辈申报能穿过不申报的中间层上达；无任何覆写时恒 `false`，与改动前逐位等价。详见 [`05-event-navigation.md` §3.2.2](05-event-navigation.md#322-追加命中盒的聚合深度子树上报) | `widget.h` |
| `covers_own_extra_hit_box(local, ctx, ancestor_offset = {0,0}) -> bool` | 只问**本控件自身**申报的追加盒（非虚，恒 O(1)）：`hit_test_chain` 判定自身是否入链用此入口，避免把中间容器一并拽进命中链 | `widget.h` |
| `covers_descendant_extra_hit_box(local, ctx, ancestor_offset) -> bool` | 聚合的递归下降段（**protected virtual**，不含自身）：缺省遍历 `child_nodes()` 折算下探。仅两类控件覆写——子节点来源/坐标系与布局盒不一致者（`LazyList` / `GridView` 走 `live_`、`Popup` 按 `anchor_` 返回 `false`）、带视口裁剪者（`Scroll` / `LazyList` / `GridView` 必须加视口钳位，否则不可见区域变得可点） | `widget.h` |
| `may_declare_extra_hit_box() -> bool` | 子树申报位（public 非虚，转发 protected virtual `may_declare_extra_hit_box_at`，缺省 `true`）：聚合入口据此整段跳过「注定全假」的子树扫描。`LeafWidget` 覆写 `false`（无子树），`Container` / `SingleChild` 按任一直接子节点聚合，**不缓存**（子表可被派生容器直接增删，失效点收不全）。⚠️ 覆写 `extra_hit_box` 的类**必须**返回 `true`，否则其追加盒会被祖先闸静默跳过 | `widget.h` |

**可见性约定**：布局 / 绘制 / 命中测试类内部虚回调 `on_layout` / `on_paint` / `on_hit_test` / `on_mount` / `tick_gestures` 位于 `protected` 区（`widget.h` 起）；指针事件入口 `on_pointer_event` 的两个重载（`MouseEvent`，`widget.h`；`TouchEvent`，`widget.h`）与 `on_hover_change` / `wants_click` 位于 **public 区**且为虚函数——派发器与外部工具直接调用，子类按需要覆写；业务控件覆写 `tick_gestures` 以推进手势，框架容器基类（`Container` / `SingleChild`）可覆写公开 `tick` 以递归子树（见 `widget.h` / `widget.h`），而非经 NVI 模板方法。

`on_paint` 收到的 `bounds` 是**全局坐标**（相对窗口客户区）；绘制原语必须基于 `bounds.origin` 计算。

**布局父链的生命周期契约（`Node` 所有权）**：布局父链（`layout_parent_`）是脏标记上溯与缓存向上失效的共同前提，其完整性由两条**父侧**不变量保证，`Node::~Node` **不参与**：

1. **句柄析构不得清活控件的父链**——`Node` 是可共享句柄（`shared_ptr` 语义），拷贝 / 临时（如 `SingleChild` 的视图缓存、`set_children` 的初始化列表）/ `std::move` 后的旧对象析构时，控件仍在世、仍挂在那一只父下面。`~Node` 无从区分「临时句柄没了」与「控件真脱离」（`use_count()` 对这两种情形取值相同），故**一律不碰** `layout_parent_`。
2. **真摘除与父先亡都由父侧清零**——「该控件确实脱离那一只父」走 `Widget::detach_child_layout_parent`（经 `Container::remove_child` / `set_children` / `adopt_children` / `SingleChild::set_child`）；「那一只父先亡、子控件仍被外部 `shared_ptr` 持有」走 `Widget::detach_all_children_layout_parent`（`~Container` / `~SingleChild` 首行）。两者是**同一份真值源**——父容器明确知道「这些子节点要脱离我了」，而子控件析构时猜不出来。

**断链必须可见，但只在异常时**：`detach_child_layout_parent` 清父指针后发一条 `AURORA_LOG_WARN`（category `widget`，文案经 `log_concat` 折叠拼接、被摘控件类型名作为独立参数进入正文——该宏**不是** printf，`%s` 会原样输出），供消费方把「控件已脱离树却仍被标脏」与「忘记标脏」区分开。

告警**分两档**，分野是「被摘子节点是否在容器之外仍被持有」：

- **随容器销毁＝正常，不告警**：容器持最后一份时子节点随容器即刻销毁，这是每一次正常树销毁都会经过的路径。逐子发 WARN 会把一次真断链埋进噪声（实测「反复重建 widget 子树」的集成套件单套件即可刷出数千行），故这一档静默清指针——该清的照旧清，只是不再当成异常。
- **活在容器之外被摘走＝异常，告警**：子节点脱离本容器后还要继续活（外部 `shared_ptr` 仍持有），脏标记将无处上溯。

判别式为「容器自身持有份数」口径：`detach_all_children_layout_parent` 遍历 `child_nodes_mut()`，把 `Node::use_count() <= child_owned_ref_count()`（各容器报出自己持有了几份；`Container` 的 `children_` 每子一份故为 1，`SingleChild` 还要算上 `child_view_mut_` / `child_view_` 两个视图副本）判为「无外部持有者」。**不可**直接写 `use_count()==1`——`child_nodes_mut()` 对 `SingleChild` 返回的是拷贝副本，其基线为 2/3 而非 1，那样会让所有 `Show` / `Provider` / `Badge` 类包装件的正常销毁继续被误报。判别与 a11y 结构事件的唯一所有权判定同口径，且为**父侧在析构时刻**即可得的读数，不依赖「延迟到子控件析构再判」。`StrictMode` 另有影子断言（`request_frame` 内），但它在本仓多数构建档关闭，**不能**当作唯一防线。

**新增容器的义务**：持有子节点的类须在析构体首行调 `detach_all_children_layout_parent()`。该函数虚分派 `child_nodes_mut()`，故**不能**放在 `~Widget` 基类里——那时派生部分已析构，会分派到基类空实现、静默漏清。另须注意 `SingleChild::child_nodes()` 返回的是**缓存副本**（`child_view_`），对它取可写引用会把清父链的副作用落在副本上，故 `SingleChild` 单独覆写 `child_nodes_mut()` 返回与 `child_` 同步的可写表。

**验收**：`utest_layout_parent_chain` 共 8 条——①（原有三条）拷贝 / 进 `vector` 后丢弃 / `std::move` 后旧对象析构后，父链仍在且 `mark_needs_layout()` 仍抵达根侧汇聚回调；② `remove_child` 后 `layout_parent()` 为空、此后标脏不崩不悬垂；③ 父容器析构后仍存活的子控件 `layout_parent()` 为空；④（告警分档）`Column` 与 `SingleChild` 各自「随容器正常销毁」时日志里**没有** detach 告警；⑤「子件被外部持有后 `remove_child`」与「被外部持有后 `adopt_children` 换子」两次**都有**告警（两条判据分别守 `detach_child_layout_parent` 直调与 `detach_all` 两条独立路径，互不遮蔽）；⑥ 告警正文含被摘控件类型名且不再残留 `%s`。判据用「`on_dirty` 命中而根侧 `on_subtree_dirty` 不命中」区分「控件知道自己脏了」与「脏抵达了根」——只钉前者等于没钉病灶。变异自证：只在应用侧「顺手多标一层祖先脏」而不清断链 ⇒ ①②转红（补标是掩盖，不是修复）；去掉 `use_count` 判别改无条件告警 ⇒ ④的两条转红；连真摘除也静默（抑制扩大过头）⇒ ⑤的 `adopt_children` 那条转红；级别降成 `DEBUG` ⇒ ④⑤仍全绿（判据按消息内容判定，不按级别，降级藏不住分档）；保留 `%s` ⇒ ⑥的占位符断言转红。

### 2.3.1 挂载与卸载的对称契约

`Widget::mount(ctx)` 负责注册响应式依赖（经 `wire_signals` 把 `collect_signals` 收来的来源连同基类自身仍持有的 `modifier` / `show` 来源经 `StateSink::watch` 挂进 `signal_subscriptions_`，任一来源提交即按 `on_signal_dirty()` 标脏）并递归下发子树，`Widget::unmount()` 是它的镜像：置 `mounted_ = false`、清空订阅（真正退订）、复位手势 tick 位，并派发 `on_unmount(ctx)`。挂载后换源的入口（`set_xxx_source`）调 `resubscribe_signals()` 重建订阅；未挂载时为空操作，下次 `mount` 重新采集。

**同一性判据是宿主身份，不是「是否已挂载」这一个布尔。** `BuildContext::host_id`（`std::uint64_t`，`build_context.h`）由 `Window` 构造期取进程内唯一值（`detail::next_host_id`）、在 `prepare_context` 每帧写入，并沿 `Provider` 子环境、转场层、容器逐层透传**不变**。判别式：

| 挂载前状态 | 传入 ctx | 行为 |
|:---|:---|:---|
| 未挂载 | 任意 | 正常挂载（订阅 + `on_mount`） |
| 已挂载 | `host_id` 相同 | **跳过**（转场复用同一实例这一既有保护，不得移除） |
| 已挂载 | `host_id` 不同（两侧均非 0） | 先 `unmount()` 再挂载——否则新 ctx 永远拿不到，旧订阅一直活着 |
| 已挂载 | 任一侧 `host_id == 0` | 跳过（0 = 未声明宿主，不作为换宿主的证据） |

**为什么不用 `ctx.env` 指针**：`NavigatorHost::rebuild_display` 每次换页都用**新建的** `Provider` 重新包裹页面，而 `Provider::on_mount` 是拿自己的 `child_env_` 挂子树的 ⇒ 环境地址每轮都变，比指针会把「转场复用同一页实例」误判成换宿主，`on_mount` 反复重触发。**为什么不用值相等**（`scale_factor` / 主题）：值相等不等于同一宿主，两窗口完全可以同 DPI 同主题。`0` 这一档还兼带守住无头渲染：`render_to_png` / `render_to_logical_snapshot` 走 `constexpr BuildContext{}`，若把它们当成换宿主，一次无头截图就会把窗口里已挂载的树重挂一遍。

**运行期追加的子树由父侧补挂，时机是下一次布局。** `Container::add` / `set_children` / `adopt_children`、`OverlayHost::add_overlay`、`TabBar::add_tab` 只调 `note_pending_mount()` 置位；真正的 `mount(ctx)` 由 `Widget::layout` 入口（**在 `show` 判定与布局缓存判定之前**）调 `flush_pending_mounts(ctx)` 完成。这与 `LayoutBuilder` / `LazyList` / `GridView` 既有的「父侧持有 `on_layout` 的那份 ctx，新增子树即时挂载」是同一条时机，调用方**不自带 `BuildContext`、也不自行 `mount`**——生命周期责任不外推给应用侧。补挂放在缓存判定之前是必需的：否则「当前不可见」或「本帧无需重排」会让子树一直挂不上，表现为浮层不跟主题。`TabBar` 的补挂覆盖**全部**标签内容而非仅选中项，故未选中的动态 tab 同样是挂载的。

**卸载只由持有者显式发起，或由换宿主重挂路径内部发起；容器不得在移除子项时代调 `unmount`。** 摘除时刻容器无从判断这只子件是否「活在容器之外仍被持有」（`SingleChild::child_nodes_mut()` 返回 `child_view_mut_` 即 `child_` 的拷贝副本；实测无外部持有时 `Container` 报 `use_count() == 1`、`SingleChild` 报 2），任何按引用计数自动退订的写法都会误伤仍存活的子树。`on_unmount` 与既有 `on_mount` **逐处对称**：`Container` / `SingleChild` / `TabBar` / `Provider` / `Splitter` / `Drawer` / `TransitionLayer` / `NavigatorHost` 递归各自持有的子树；`Timer` 取消挂载期注册的 interval 句柄（否则摘下的 Timer 留在 `Scheduler` 任务表里继续触发，闭包持 `this`）；`LayoutBuilder` / `BreakpointBuilder` 释放挂载期建的 builder effect；`Dropdown` 清缓存的 `env` 指针。`Lifecycle` 的 `on_unmount` 回调是**析构回调**，与控件级钩子各自独立，契约不变。

**验收**：`utest_overlay_host`（判据 1 与负向判据）、`utest_tab_bar`（判据 2）、`itest_widget_lifetime`（判据 3/4/6）共 8 条。变异自证：去掉 `add_overlay` / `add_tab` 的补挂登记 ⇒ 判据 1/2 转红；保留补挂但去掉重挂前的 `unmount` ⇒ 判据 3 的「净订阅数不增长」转红（订阅条数是唯一可判量——`mount` 的幂等保护**本来就**让重复挂载不重复订阅，只看挂载次数区分不出「旧宿主已退订」与「只是没重复挂」）；把同一性判据改成值相等 ⇒ 判据 3 在两宿主 `scale` 相同的构造下转红（用例刻意让两宿主除 `host_id` 外逐位相同）；让 `remove_overlay` 代调 `unmount` ⇒ 负向判据转红。

### 2.4 脏标记与缓存

| 成员 | 说明 | 位置 |
|:---|:---|:---|
| `mark_needs_layout()` | 标记需要重排 | `widget.h` |
| `mark_needs_paint()` | 标记需要重绘 | `widget.h` |
| `can_cache_display_list()` | 虚，返回是否允许缓存显示列表，默认 `true`（`overflow_ == OverflowStrategy::Scroll` 时为 `false`） | `widget.h` |
| `request_frame(bool layout = false)` | 在不击穿祖先缓存的前提下请求重绘 / 重排 | `widget.h` |
| `width(Length)` / `height(Length)` | 虚，返回 `Widget&` 以支持链式 | `widget.h` |

> **自驱动动画**：在 `on_paint` 末尾调用 `mark_needs_paint()` 自调度下一帧的控件，必须覆写 `can_cache_display_list()` 返回 `false`，否则开启显示列表缓存后动画被冻结。

### 2.5 双模 API 与 Props 约定

**部分控件**（布局 / 文本 / 图片 / 滚动 / 导航 / 图表 / 下拉刷新 / 输入 / Web 嵌入类）采用**继承式双模 API**：`class Xxx : public XxxProps`，属性声明只有 `XxxProps` 这一处，控件不再用私有 `m_*` 重复声明同一属性；`XxxProps` 的字段收为私有，公共面只留读件与链式写件（见下句）。采用此模式的控件（共 20 个）：`BarChart` / `BottomNavBar` / `Button` / `Column` / `Divider` / `Grid` / `ImageView` / `LazyRow` / `LineChart` / `PieChart` / `PullToRefresh` / `Row` / `ScatterChart` / `Scroll` / `Sparkline` / `StatusBar` / `Text` / `TextInput` / `ToolBar` / `WebView`（真身 `au::webview::WebView`，见各自头声明）。**迁移已收口到「私有字段 + 权威表 + 链式写件」**：这 20 型对应的 `*Props` 类没有任何可直写的公有成员，属性只经 `set_<键>()` 装入，生效值只经读件读取（无参 `x()` 或带上下文 `x(const BuildContext &)`，逐行由其回落点决定，见 §4.1）；库内已不存在「有聚合却仍可指定初始化」的中间形态。例外——`Checkbox` / `Switch` / `Slider` / `ProgressIndicator` / `Dropdown` / `RadioGroup` / `SpinBox` / `SegmentedControl` / `Chip` / `ListTile` / `NavItem` 等仍使用私有 `*_` 成员 + setter，未采用双模；其中 `ListTile` / `NavItem` 提供 `describe_static` / `serialize_props` 并进控件注册表与 schema，但不属继承式双模。

```cpp
// 形态一：*Props 具名聚合（推荐，可分块生成）
auto btn = au::Button(au::ButtonProps().set_label("OK"));

// 形态二：对已构造对象逐行赋值
auto btn2 = au::Button();
btn2.set_label(au::LocalizedString{ "OK" });
btn2.set_on_click(fn);

// 形态三：链式 setter（setter 返回引用）
au::Text("Welcome").font_size(24).bold();
```

**关键约束：**

- **控件类不是聚合类型**，不能用 `au::Button{ .label = ... }` 这类指定初始化器构造控件（编译失败）。指定初始化器**只适用于 `Theme` / `ChartSeries` 这类纯数据聚合**（库内已没有仍可直写字段的 `*Props`），其中字段顺序无关，遗漏字段回退默认值；已迁到链式形态的 `BarChart` / `BottomNavBar` / `Button` / `Column` / `Divider` / `Grid` / `ImageView` / `LazyRow` / `LineChart` / `PieChart` / `PullToRefresh` / `Row` / `ScatterChart` / `Scroll` / `Sparkline` / `Text` / `TextInput` / `WebView` 不在此列（`au::ButtonProps{ .label = ... }`、`au::SparklineProps{ .values = {...} }`、`au::LineChartProps{ .series = {...} }`、`au::ColumnProps{ .gap = ... }`、`au::GridProps{ .children = {...}, .columns = ... }`、`au::ImageViewProps{ .bitmap = ..., .source = ... }`、`au::PullToRefreshProps{ .child = ..., .threshold = ... }`、`au::ScrollProps{ .child = ..., .snap = ... }`、`au::TextProps{ .content = ... }`、`au::TextInputProps{ .placeholder = ... }`、`au::webview::WebViewProps{ .mode = ... }` 编译红，须写 `au::ButtonProps().set_label(...)`、`au::SparklineProps().set_values({...})`、`au::LineChartProps().set_series({...})`、`au::ColumnProps().set_gap(...)`、`au::Grid({ ... }, au::GridProps().set_columns(...))`、`au::ImageViewProps().set_source(...)`、`au::PullToRefresh(子节点, au::PullToRefreshProps().set_threshold(...))`、`au::ScrollProps().set_snap_paging(true)`、`au::TextProps().set_content(...)`、`au::TextInputProps().set_placeholder(...)`、`au::webview::WebViewProps().set_mode(au::webview::WebViewMode::Snapshot)`）。但**数组与结构体实参内部的指定初始化器仍可用**（`au::LineChartProps().set_series({{ .name = "A", .values = {1, 3, 2} }})`）——那是 `ChartSeries` 这类纯数据聚合的写法，链式形态只约束 `*Props` 本体的字段。
- 初始化列表形式 `au::Column{ au::Text("A"), au::Text("B") }` 可用——`Column` / `Row` / `Grid` 接受 `std::initializer_list<Node>`；要同时给属性时写 `au::Column({ au::Text("A"), au::Text("B") }, au::ColumnProps().set_gap(8.0F))` 或 `au::Grid({ au::Text("A"), au::Text("B") }, au::GridProps().set_columns(2))`——子节点是构造首参、不入属性表（§3.3）。
- 链式 setter 返回引用；作为子节点放入 `children` 时必须用 `std::move` 包裹（`Widget` 拷贝构造被删除，`Node` 仅移动派生对象）。
- `Widget::defaults()` 不是虚成员；18 型迁到链式形态的控件**各**提供一枚静态 `defaults()`（如 `au::Button::defaults() -> ButtonProps`、`au::Column::defaults() -> ColumnProps`，逐型见各头声明），返回该控件的默认 `Props`（全部非必填行未表态，生效值即各行回落点）。其余 58 型没有 `*Props` 聚合（`au::StackProps` 这类类型根本不存在），默认值就是控件自身字段的初值，没有快照入口——这是形态差异，不是待补项。
- 别把控件的 `defaults()` 与 `Theme::defaults()` 混用：前者出**该控件的属性快照**（`ButtonProps`），后者出**本机风格档的整套标定主题**（`Theme`，只定风格轴、不定明暗档，见 [`07-environment-modifier.md`](07-environment-modifier.md#51-主题值对象与角色集) §5.1）。两族同名不同主，返回类型也不同。

`Node(W&&)` 是非 explicit 转换构造函数，值类型控件可隐式转为 `Node`。仅在两分支类型不同的 `?:` 三元、或需要连续两次用户转换的场景才显式包 `Node{...}`。

**二层属性划分**：固有属性（`XxxProps` 字段）描述控件身份并随控件序列化；`Modifier` 承载跨切面装饰。重叠能力以**固有属性优先**；绘制时 `Modifier` 在外、固有属性在内（详见 [`03-layout-render.md`](03-layout-render.md#74-二层属性划分) §7.4）。

### 2.5.1 响应式属性与句柄权限

属性分两类句柄，类型即权限（详见 [`02-state.md`](02-state.md#2-能力选型与信号原语) §2）：

| 属性角色 | 句柄类型 | 例子 |
|:---|:---|:---|
| 展示属性（控件只读、不代写上游） | `ReadOnlyState<T>` | `TextProps::content`、`Show` 的条件、`ProgressIndicator` 的进度 |
| 可编辑模型（控件按交互写回） | `State<T>` | `Checkbox` / `Switch` / `Slider` 的值、`Repeater` / `ReorderableList` 的数据源 |

两类句柄都**按值交接**：复制共享同一来源，控件与宿主持有同一份值；`State<T>` 单向隐式降级为 `ReadOnlyState<T>`，反向不成立。

- **值 / 来源两种 setter**：`set_xxx(T)`（或 `set_xxx(State<T>)`）安装/写入值；`set_xxx_source(ReadOnlyState<T>)` 换源。换源一律**退订旧源、订阅新源**——即使新旧值相等也必须重订阅（旧订阅固定旧源，不重建就会「换源后不跟随」），随后标脏布局 / 绘制（如 `Widget::set_modifier_source` / `set_show_source`、`ProgressIndicator::set_value_source`）。
- **来源行的字段形状推导来源性**：属性表里一行是来源行，当且仅当其字段是句柄——只读来源 `ReadOnlyState<T>` 或可写来源 `State<T>`（机制层 `PropIsHandle` 的两条特化，门禁按同一口径判定，行上不写 `.source(...)` 之类的旁注）。已迁到链式形态的 `*Props` 里**换源走同名重载**而非 `set_xxx_source` 具名件：`TextInputProps::set_value(const std::string &)` 写入**当前来源的现值**（不换源、不重绑、同值短路），`TextInputProps::set_value(State<std::string>)` 才是换源。可写来源行是库里第一枚**双向绑定**面：控件本体的逐字符编辑落进换入的那只 `State`，外部同一只句柄上的其它订阅照常收到每一轮；反序列化同样写穿当前源而非拆绑。必填行没有回落点，描述符里它的 `required` 因此是 `true`——`validate_ui_tree` 会要求 JSON 显式给出该键（`TextInput` 的 `value` 可为空串、`Text` 的 `content` 同理），而 `from_json` 对缺键仍保持现值。**来源性同样是机器可读事实**：描述符条目带布尔位 `source`，它由上述字段形状推导、发射面自行判定，行上不写也不允许写旁注；覆盖面严格等于「已上权威表的行」，今天全库 5 枚（`Button` 的 `label` / `color`、`Text` 的 `content` / `color`、`TextInput` 的 `value`）。仍在手写描述符上的换源写件（`BreakpointBuilder` / `LayoutBuilder` / `ProgressIndicator` / `Show` 的 `set_*_source`）**不带该位**——它们不是表行，形状推导没有对象；`Widget` 基类的修饰件与 `set_show` 转发、`Surface` 侧的 `set_extra_event_source` 同理，都不在属性面账内。读侧的签名规则连同这批名字口径一起登记进 `aurora_api.json` 顶层的 `accessor_rules` 非条目块，见 [`08-tooling.md`](08-tooling.md#103-specfeattoolingapi-schema001-机器可读-api-schema) §10.3。
- **展示件不代写上游**：`ProgressIndicator` 绑定外部只读来源时，`set_value(v)` 不写上游，而是**换源到自有常量来源**再写值；要改进度请直接写原 `State<double>`。
- **采集协议**：控件经 `collect_signals(StateSink&)` 把自身句柄 `out.push(member_)` 登记给框架。`StateSink` 按来源身份去重、只登记来源不附带属性名、不触发用户回调；`sources()` 给出已登记来源，`watch(fn)` 为每个来源各建一条固定来源订阅（回调内只登记该来源），并在建立后首跑一次。`Widget::mount` 用 `watch` 把采集结果挂进自身 `effects_`，`unmount` 整体退订——自定义控件**只需覆写 `collect_signals`**，不要自行 `subscribe`。
- **序列化只还原值**：JSON 往返写回标量属性（经 `set_xxx` / `set_value`），句柄来源、回调与条目工厂不在序列化范围内，宿主须在 `from_json` 后重新接线（见 [`08-tooling.md`](08-tooling.md)）。

### 2.6 无障碍虚钩子

控件通过一组**虚钩子**自述无障碍语义；语义树构建（`a11y_tree.h`，见 §1）与平台桥只读这些钩子，不探控件内部。全部为虚函数且**基类默认值即合法**：基类 `accessibility_role()` 恒返回 `AccessibilityRole::Generic`（不按 `type_name()` 推断），具非通用语义的控件覆写自声明，派生控件未覆写时沿虚继承链继承父控件角色；注册表全部类型的角色由测试内冻结表全量对账（新增注册类型未表态即红灯）。

**身份与角色**

| 钩子 | 默认 | 说明 |
|:---|:---|:---|
| `runtime_id() const -> std::uint64_t` | 基类构造时分配的进程级原子自增值（从 1 起） | 节点稳定身份；**非虚**，生命周期内恒定，直接进入 `AccessibilityNode::id` |
| `stable_key()` / `set_stable_key(std::string)` | 空串（未设） | **非虚**，宿主命名的跨重建稳定键（对标 HTML `id`），入 `AccessibilityNode::stable_key`；`set_labelled_by` 只认它，不认 `runtime_id`。不动名字故不上报事件 |
| `labelled_by_key()` / `set_labelled_by(std::string)` | 空串（未声明） | **非虚**，引用式标签关联（对标 `aria-labelledby`）：名字取同树内该键控件之名，Name 回退链最高优先级；变化上报 `NameChanged`。解析与降级判据见 [`01-core.md`](01-core.md#72-无障碍基础a11y) §7.2 |
| `accessibility_role() const -> AccessibilityRole` | `AccessibilityRole::Generic` | 控件覆写自声明（如图表族五控件统一返回 `Image`，`Button` 返回 `Button`）；派生未覆写继承父角色 |
| `accessibility_label() const -> std::string` | 空串 | 可访问名首选来源 |
| `accessibility_value() const -> std::string` | 空串 | 平台 Value 属性来源 |
| `accessibility_hint() const -> std::string` | 空串 | HelpText 来源 |

**状态 / 取值域 / 层级**（结构化，供平台映射为位属性）

| 钩子 | 默认 | 典型覆写 |
|:---|:---|:---|
| `accessibility_state() const -> AccessibilityState` | 只填 `focused` | `Checkbox` / `Switch` 补 `checkable` + `checked`；`Slider` / `Progress` 补 `read_only`；`TextInput` 补 `read_only` / `password` / `multiline` |
| `accessibility_range() const -> std::optional<AccessibilityRange>` | `nullopt` | `Slider`（min/max/step/value）、`Progress`（0–1） |
| `accessibility_level() const -> std::optional<int>` | `nullopt` | 标题层级（`Header` 角色用于文档结构导航） |
| `accessibility_scroll() const -> std::optional<AccessibilityScrollRange>` | `nullopt` | `Scroll` / `LazyList` / `GridView`（填 `min/max/position` + `viewport`/`content` 两量；UIA `get_VerticalViewSize` = `compute_vertical_view_size(range)` = `viewport/content×100`，即「可见内容占全部内容的百分比」）。`LazyRow` 为横轴专用、纵轴不可滚 ⇒ 报 `viewport = content`（纵轴 100% 可见）。无滚动语义 ⇒ 桥侧直接报 100 |
| `accessibility_is_semantic() const -> bool` | `true` | 声明「不参与语义树」的纯装饰控件返回 `false`（该控件及其标记含义被平台完全忽略） |

**可编辑文本（TextPattern 支撑）**

| 钩子 | 默认 | 典型覆写 |
|:---|:---|:---|
| `accessibility_text() const -> std::string_view` | 空 | `TextInput`（原文）/ `RichTextEdit` |
| `accessibility_selection() const -> std::optional<AccessibilityTextSelection>` | `nullopt` | 同上；UTF-8 **字节**半开区间 |
| `accessibility_set_selection(std::size_t start, std::size_t end) -> void` | no-op | 同上 |
| `accessibility_char_bounds(std::size_t utf8_index) const -> std::optional<Rect>` | `nullopt` | 同上；须经 `FontEngine` 度量，**无头环境不加载字体**故只能返回 `nullopt` |
| `accessibility_replace_text(std::size_t start, std::size_t end, std::string_view) -> void` | no-op | 同上；以 UTF-8 偏移表达 |

**动作通道**

| 钩子 | 说明 |
|:---|:---|
| `perform_accessibility_action(const AccessibilityActionRequest&) -> bool` | 读屏反向操作控件的**唯一**入口。基类默认实现把动作**路由到真实事件路径**（聚焦 / 点击 / 调用 / 滚动经 `EventDispatcher` 与 `resolve_focus_manager`），不另造旁路；控件可覆写定制语义（如 `Toggle` → `set_value`、`Value` → `set_value`）；无法处理返回 `false`。滚动控件（`Scroll` / `LazyList` / `GridView`）额外覆写 `ScrollDown` / `ScrollUp` 为整视口翻页（基类无对应事件路径 ⇒ 否则静默 no-op）；`ScrollUp` 落到顶、`ScrollDown` 落到底时返回 `true`（动作已消费，不误报失败） |
| `accessibility_scroll_to(double offset) -> void` | 默认 no-op；`Scroll` 覆写为「语义滚动到指定偏移」（平台 `ScrollIntoView` 的落点） |
| `announce(const std::string&) const -> void` | 动态播报（Live Region）：上抛 `AccessibilityEventKind::Announcement`，不经语义树 diff。无控件归属的播报走自由函数 `notify_accessibility_announcement(text, nullptr)` |

> **只读钩子必须无副作用**：`accessibility_*` 查询会被桥在**任意平台查询时刻**调用，链路是「平台回调 → 快照重投影 → 构建节点 → 读钩子」，其间不允许改控件状态、发布局请求或触发事件。唯一的例外是 `announce()`——它是动作而非查询，且经独立事件通道。

---

## 3 控件清单

全部控件位于 `au::` 扁平命名空间，命名遵循 snake_case 属性 + CamelCase 类型。

### 3.1 文本

| 控件 | 关键属性 |
|:---|:---|
| `Text` | `content`、`font_size`（未表态即取主题正文档 `type_scale.body_medium`，见 §4.1）、`color`、`bold()`、`set_font_weight(FontWeight)`（字重写件只收 `FontWeight` 枚举，无 `int` 重载）、`family()`（未表态时随主题 `type_scale.body_medium.family`，显式设值压过主题；斜体经 `font_style=Italic` 设置，由 FontEngine 施加合成斜体实现，见 `text.h`）。支持指针拖选、键盘扩选与复制 |
| `RichText` / `TextSpan` | 富文本片段组合。片段来源是只读句柄 `ReadOnlyState<std::vector<TextSpan>>`（可由 `State<std::vector<TextSpan>>` 隐式降级或字面量自有来源承载） |
| `RichTextEdit` | 富文本编辑器（`widget/rich_text_edit.h`）；序列化键 `text`（纯文本内容），回调 `on_text_input` |
| `TextInput` | 全部 20 枚序列化键进 `TextInputProps` 权威表（`text_input.h`）：`value`（**必填可写来源行**，字段形状 `State<std::string>`）、`placeholder`、`font_size`、`corner_radius`、`padding`、`box_height`、`cursor_color`、`enabled`、`text_color`、`placeholder_color`、`background`、`focused_background`、`border_color`、`focused_border_color`、`border_width`、`selection_color`、`max_length`、`read_only`、`obscure_text`、`direction`。八枚色行与 `border_width` / `box_height` 未表态时回落主题令牌（`roles.on_surface` / `on_surface_variant` / `surface_container` / `surface_bright` / `outline` / `primary` 与 `controls.border_thickness` / `controls.control_height`），`selection_color` 走派生档（`roles.primary` 加 90 透明度）。回调 `on_changed`（每次编辑）/`on_submit`（Enter） |

`TextInput` 点击经 `FocusManager` 获焦；读当前文本用 `value()`（`text_input.h`），程序化改值用 `set_value()`（写穿当前来源，不换源）；换绑整只来源用同名的 `set_value(State<std::string>)` 重载——本库第一枚双向绑定面，见 §2.5.1；无 `.text()` 方法。

**撤销 / 重做**：`TextInput` 自带一枚 `UndoStack` 并默认使用它（单行框的撤销是编辑固有语义，不要求宿主先接线）；宿主可经 `set_undo_stack(UndoStack *)` 换成自己的栈（不转移所有权，传 `nullptr` 回落内置），`undo_stack()` 读当前生效的那一只。键位与 `RichTextEdit` 同口径：主修饰键 + Z 撤销、主修饰键 + Shift + Z 或主修饰键 + Y 重做。记录粒度按**编辑动作**而非按键：连续的普通单字符输入合并为一条（一次撤销退掉整串输入），而 IME 上屏 / 粘贴这类多字符插入、退格、删选区各自独立成条；方向键 / Home / End 或点击把光标移走后，下一笔输入自动另起一条（判据是「光标仍在上一串的落点」，故无需在每个移动分支显式收尾）。选区替换算**一次**编辑——撤销点取在删除之前，不会拆成「删一条 + 插一条」。撤销/重做自身不记录撤销点；`max_length` 满额且无选区时的键入整次吞掉，也不留下空撤销条目。断言在 `utest_text_input`（合并粒度、多字符插入独立、光标移动断串、退格独立、外部栈注入、撤销重做不自嵌套）。

窄盒 + 长文本：内容（选区 / 组合串 / 正文 / 光标）绘制时裁进自身盒，圆角盒按 `corner_radius` 走圆角裁剪；水平视口 `view_x_` 由 `ensure_caret_visible()` 随光标推进（键入、粘贴、删除、方向键、`Home` / `End`、点选与拖选、IME、无障碍选区与替换均收口于此），`Home` / `End` 各一次即把视口带回文本两端。绘制、指针命中、IME 候选窗与 `accessibility_char_bounds` 共用 `text_origin_offset`；RTL 未超宽仍右对齐，超宽由视口接管。

### 3.2 按钮与选择

| 控件 | 关键属性 |
|:---|:---|
| `Button` | `variant`（`Filled` / `Tonal` / `Outlined` / `Text`，缺省 `Filled`：底色 / 文字色 / 描边按档取回落点）、`size_tier`（`Small` / `Medium`，缺省 `Medium`：内边距与字号按档取主题规则）、`label`、`leading_icon` / `trailing_icon`（图标槽 `{name,size,gap}`，`data` 为代码侧字面不入 JSON）、`on_click`、`color` / `on_color`（两行都是来源行，可 `set_color(ReadOnlyState<Color>)` / `set_on_color(ReadOnlyState<Color>)` 换源）、`font_size`（未表态取字阶）、`font_weight`（`set_font_weight(FontWeight)`，无 `int` 重载）、`corner_radius`（未表态取 `theme.shapes.small`）、`padding`（未表态取 `theme.spacing`）、`enabled`；状态样式 `hover_color` / `pressed_color`（缺省取主题 `roles.hover` / `roles.pressed` 的半透明叠层）、`border_color` + `border_width`（表态优先；`Outlined` 档两行都未表态时取 `roles.outline_variant` 与 1dp）、`disabled_color` / `disabled_text_color`、`min_width` / `min_height`。写件一律 `set_<键>()`（`set_variant` / `set_size_tier` / `set_leading_icon` / `set_font_weight` …） |
| `Checkbox` | `checked`、`on_changed`、`active_color`（缺省跟随主题 primary）、`border_color`、`check_color`、`size`、`corner_radius`（<0 自动 = 边长 ×0.2）、`border_width`、`enabled` |
| `Switch` | `checked`、`on_changed`、`active_color`（缺省 = primary）、`inactive_color`、`thumb_color`、`track_width`、`track_height`、`thumb_inset`、`enabled` |
| `Slider` | `value`、`min`、`max`、`on_changed`、`active_color`（缺省 = primary）、`inactive_color`、`thumb_color`、`track_height`、`thumb_size`（<0 自动）、`step`（>0 步进吸附）、`enabled` |
| `ProgressIndicator` | 0..1 进度；`color`（主题回退）、`track_color`、`thickness`（决定自然高度）、`corner_radius`（<0 自动 = 厚度一半胶囊） |
| `RadioGroup` | `active_color`（主题回退）、`border_color`、`text_color`、`dot_size`、`row_height`、`font_size`、`enabled` |
| `SpinBox` | `background`、`border_color`、`text_color`、`arrow_color`、`corner_radius`、`font_size`、`enabled`；获焦后 ArrowUp / ArrowDown 调节 |
| `Dropdown` | `accent_color`（主题回退）、`box_color`、`border_color`、`text_color`、`arrow_color`、`box_height`、`item_height`、`font_size`、`corner_radius`、`placeholder`、`enabled` |
| `SegmentedControl` | `active_color`（主题回退）、`text_color`、`selected_text_color`、`border_color`、`font_size`、`box_height`（未表态回落主题 `controls.control_height`）、`corner_radius`、`enabled`、`segments`（已序列化，支持完整重建） |
| `Chip` | 胶囊圆角（`corner_radius` <0 自动）、`text_color`、`delete_color`、`font_size` |
| `Badge` | 胶囊徽章；`badge_color`、`text_color` |
| `DatePicker` | `year`、`month`（1..12）、`day`（1..31）；回调 `on_change`（`widget/pickers.h`） |
| `TimePicker` | `hour`（0..23）、`minute`（0..59）；回调 `on_change` |
| `ColorPicker` | `color`（选中颜色）；回调 `on_change` |
| `Form` | `gap`（字段垂直间距）；回调 `on_submit`；仅允许 `FormField` 子节点；`validate_all()` 递归验证（`widget/form.h`） |
| `FormField` | 单子字段包装；`error_text`（空 = 通过）；回调 `on_validate`；`validate()` / `clear_error()` |

**`Button` 标签的 i18n 契约（绘制 / 无障碍 / 自然宽同源）**：`ButtonProps::label` 是 `LocalizedString`，经
`tr(MessageId)` 构造时 `text` 恒空、只带词条 Id（Id 来自构建期生成头的 `constexpr` 常量）。故三处消费标签的路径一律经 `Button::resolved_label(ctx)` 查
`MessageCatalog`（`Environment` 注入了 `Locale` 就按它解析，否则回落 `Locale{}` 走 `default_catalog()`
的缺省档）——**不得直读 `label.get().text`**，否则 `tr()` 出的词条会被画成空白：

- `on_layout`：以解析后的显示串量宽，自然宽 = 量宽 + 左右内边距（`min_width` 不足时）；
- `on_paint`：本帧只解析一次，`paint_label` 收到的是该串的**同一份副本**（按 const 引用传入），量宽与
  `draw_text` 必然同值，不会因同帧内 locale 变化而分叉；子类覆写 `paint_label` 应直接用该串，不要再自行解析 `label`；
- `accessibility_label()`：与绘制同源——优先复用布局 / 绘制期落在 `cached_display_text_` 的解析结果，尚未布局
  或绘制时按默认 locale 现场解析（口径同 `Text::resolved_text`）。

字面档（`set_label("Save")`）不受影响：非本地化的 `LocalizedString` 经 `resolve()` 原样返回 `text`，与查表路径
输出等价。宽度缓存按「上次测量所用的显示串」比对失效：显示串变化即重测，不复用另一 locale 下的旧宽。

**词条入参的统一口径（属性面收 `LocalizedString` 的边界）**：`Text` / `Button` 的正文与标签以 `LocalizedString`
入行、由控件在布局 / 绘制期按当前 locale 解析；其余属性面此前只收 `std::string`，调用点只能自行 `resolve()`。
现已补齐同形重载：`TextInputProps::set_placeholder`、`Icon` / `IconButton::set_semantic_label`、
`FormField` 的 `LocalizedValidator`（`std::function<LocalizedString(const std::string &)>`）、
`SegmentedControl` / `RadioGroup` / `Dropdown` 的选项列表、`ExpansionPanel` 的标题，均可直接交词条。

其中 `SegmentedControl` / `RadioGroup` / `Dropdown` 的选项列表与 `ExpansionPanel` 的标题**保留词条源**，
在布局 / 绘制期按当前作用域重新解析（`resolve_display_text`），运行期切换 locale 无需重建控件；
选项类控件的默认稳定 key 取词条 Id（`stable_key_of`），不随语言变化。`TextInputProps::set_placeholder`、
`Icon` / `IconButton::set_semantic_label`、`FormField` 的 `LocalizedValidator` 仍在设置 / 验证当时按
`default_catalog()` 与 `Locale{}` 解析成字面文本或校验消息，语言热切换需重建控件或重新 `validate()`。
为避免花括号初始化在 `std::vector<std::string>` 与 `std::vector<LocalizedString>` 两个构造间产生歧义，
同批补了 `const char *` 精确匹配重载（`SegmentedControl` / `RadioGroup` / `Dropdown` 用
`std::initializer_list<const char *>`，`ExpansionPanel` / `set_placeholder` / `set_semantic_label` 用 `const char *`）。

### 3.3 布局容器

| 控件 | 关键属性 |
|:---|:---|
| `Row` / `Column` | 子节点是**构造首参**（`Row(std::vector<Node>, RowProps = {})`，或 `Row{ a, b }`），不入属性表；四枚属性键 `main_axis_alignment` / `cross_axis_alignment` / `main_axis_size` / `gap` 已迁到属性单一声明形态（§2.5）：字段私有，写入 `set_gap(8.0F)` 一类链式写件，取值走无参读件（四行回落点都是库内常量，故没有 `x(ctx)` 读件），撤表态走 `clear(ColumnProps::gap_row())`。反向排布是**控件级开关** `set_reverse(bool = true)` / `reverse()`（沿主轴镜像子项顺序与 `Start/End` 语义），既不是属性行也不序列化——与迁移前 `flex.direction` 的可达面一致。`cross_axis_alignment` 的 `Baseline` 取值仅对水平主轴（`Row`）有语义（[`03-layout-render.md` §3.8](03-layout-render.md#38-交叉轴对齐)）；`main_axis_alignment` 的 `SpaceBetween` 等分档仅当主轴有剩余空间时可见（`main_axis_size = Max` 或父约束更大）。`modifier` 属 `Widget` 基类，不在此列 |
| `Stack` | 层叠，`children` 叠加 |
| `Grid` | 子节点是**构造首参**（`Grid(std::vector<Node>, GridProps = {})`，或 `Grid{ a, b }`），不入属性表；两枚属性键 `columns` / `gap` 已迁到属性单一声明形态（§2.5）：字段私有，写入走 `set_columns(2)` / `set_gap(8.0F)` 链式写件，取值走无参读件（两行回落点都是库内常量，故没有 `x(ctx)` 读件），撤表态走 `clear(GridProps::columns_row())`。写件原样存值、不做钳制：`columns < 1` 在布局入口按 1 保底，`gap < 0` 由反序列化通道按描述不变量拒写；序列化只写已表态行 |
| `Grid` 虚拟化版 `GridView` | `count`、`columns`、`cell_extent`、`cache_extent`、`scroll_offset`、`restore_key`、`snap_extent` / `snap_paging` / `snap_alignment`（吸附三属性，见下「滚动增强契约」）；辅助 API `set_scroll_offset` / `scroll_to` / `set_snap` / `offset_signal` / `is_gliding` / `visible_row_range` / `live_item_count` / `set_item_builder`（JSON 重建后挂单元格） |
| `Scroll` | 可滚动容器（`widget/scroll.h`）：内容子节点是**构造首参**（`Scroll(Node, ScrollProps = {})`，或 `Scroll{ Column{...} }`），不入属性表；六枚属性键已迁到属性单一声明形态（§2.5）——`step`（每单位滚轮增量的滚动像素，默认 16）、`restore_key`（空 = 不参与位置保存）与吸附三件套 `snap_extent` / `snap_paging` / `snap_alignment` 的回落点都是库内常量、且只在滚轮夹取 / 偏移写回 / 收位裁决时读取，故全为零脏档行：取值走无参读件、写入 `set_step(24.0F)` 一类链式写件、撤表态走 `clear(ScrollProps::step_row())`；`overscan`（视口上下各留几屏缓冲，默认 1）决定离屏缓冲的逻辑高度，是本型唯一的**绘制档**行，写入即标绘制脏。运行时偏移经表外键 `offset` 恒输出、读写走 `set_offset()` / `offset_y()`；程序化跳转 `set_offset(offset) -> bool`（纯夹取）、`scroll_to(offset, animate = true) -> bool`；滚动驱动动画原语 `offset_signal()`；观测点 `is_gliding()` |
| `PullToRefresh` | 下拉刷新容器（`widget/pull_to_refresh.h`）：子树是**构造首参**（`PullToRefresh(Node, PullToRefreshProps = {})`），不入属性表；五枚属性键已迁到属性单一声明形态（§2.5）——`threshold`（触发距离 64dp）与 `max_pull`（橡皮筋上限 128dp）回落点是库内常量，取无参读件、撤表态走 `clear(PullToRefreshProps::threshold_row())`；`indicator_color` / `band_color` / `refreshing_text_color` 三枚回落点是主题活令牌（`primary` / `surface` / `on_surface_variant`），取带上下文读件 `x(const BuildContext &)`、不表态即跟随主题。回调 `on_refresh`；API `finish_refresh()` / `state()` / `pull_distance()` / `progress()` |
| `StickyHeader` | 吸顶头部包装（`widget/sticky_header.h`），单子节点、无自有属性；正常参与布局，滚动经过视口顶部时由宿主以覆盖层钉驻 |
| `Spacer` / `Divider` | 弹性空间 / 分隔线 |
| `Splitter` | 可拖拽分隔 |
| `LayoutBuilder` | 按布局约束动态构建子树 |
| `Drawer` / `ExpansionPanel` / `Stepper` | 折叠面板 / 展开面板 / 步骤条 |
| `PageView` | 分页容器（`widget/drawer.h`）；`current`（当前页码）、`show_indicator`（圆点指示器）；回调 `on_page_change`；仅布局当前页 |
| `BreakpointBuilder` | 响应式布局构建器（`widget/breakpoint_builder.h`）：按宽度断点（`medium_max_width` / `expanded_min_width`）切换 Compact / Medium / Expanded，经 `builder` 闭包重建子树；仅断点档位变化或闭包替换时重建 |

`GridView` / `LazyList` / `LazyRow` 是虚拟化容器，仅实例化可见窗口加 `cache_extent` 缓冲内的子项，复杂度 O(可见单元数)。三者的 `on_paint` 内均含 `push_clip(bounds)` / `pop_clip()` 配对，被圆角裁剪容器包裹时不越界。

**三者的 JSON 重建契约**：五个占位/容器控件（`LazyList` / `LazyRow` / `GridView` / `Skeleton` / `BottomNavBar`）都已接入 `register_core_widgets()`，`from_json` 可还原。差别在**条目**：`ItemBuilder` 是运行时回调、不入 JSON，故三个虚拟化容器重建后「标量属性齐备而暂无条目」，宿主须随后调 `set_item_builder(...)` 挂上构建器（赋值即标布局脏，下一帧按当前窗口建条目）；`Skeleton` 与 `BottomNavBar` 无回调成员，属性可完整往返。构造期默认工厂以占位入参建实例再回填属性，`ReorderableList<T>` 因条目由 `State<std::vector<T>>` 驱动而**不**注册（`Rebuildable: no`）。注册表与逐控件的可重建性标注见 [`CONCEPTS.md` §1.1](../CONCEPTS.md#11-序列化工厂注册状态)。

**对齐原语**：容器与 `Stack` 的子项落点由 `widget/alignment.h` 统一提供——`enum class Alignment`（`TopLeft` / `TopCenter` / … / `BottomRight` 九宫格取值）配自由函数 `align_origin(Alignment, child_size, container_size) -> Point`（返回子项左上角相对容器的对齐落点）。该枚举同时被 `StackProps::align`、`Modifier::align(Alignment)`（`AlignNode`）与 flex 布局消费，是「子项在容器内如何对齐」的**单一类型来源**。

`Scroll` 把内容录进**滑窗**离屏缓冲 `content_`（尺寸 = 视口高 ×(1 + 2 × `overscan`)，`buffer_origin_y_` 为缓冲锚点）：短内容（`max_origin == 0`）滚动帧仅一次 blit 平移合成；长内容（`max_origin > 0`）在滚动帧按增量条带重录（`scrolling_` 触发重锚，`shift_pixels` memmove + 重绘新暴露带，见 `scroll.h`），非纯 blit。

**滚动的两套坐标系（不可混用）**：几何权威在 `Node::bounds_`，而各滚动宿主写子节点 bounds 时取的坐标系不同，命中链的换算方式随之不同——这是两类滚动容器**不可互相参照实现**的根因。

- **`Scroll`：内容坐标**。`children_[0].bounds()` 的原点恒为 (0,0)、不含滚动偏移，且该原点必须在每次 `on_layout` 落定（否则内容子树停在默认零盒，既不落笔也不可命中）。三条路径共用这一基准：绘制按 `bounds.origin.y + buffer_origin_y_ - offset_y_` 平移合成；命中把局部命中点 **加上** `offset_y_` 换算回内容坐标再下降；吸顶由 `collect_stickies` 沿内容子树累加 `bounds().origin.y` 得 `natural_y`、以 `natural_y >= offset_y_` 判钉驻——若 bounds 烘焙了偏移，该判据即失配。命中另受**可视区裁剪**：先按视口盒显式钳位（点在视口外一律不命中，含被 `offset_y_` 推出的那段），再逐层由内容子树各自的 `bounds.contains` 收紧。容器自身仍在命中链上（滚轮/拖拽需要它）且排在内容之后，故内容先收事件、不被容器吞掉。
- **`LazyList` / `LazyRow` / `GridView`：视口坐标**。偏移参与子布局，条目 bounds 直接写 `y = index * extent - offset`（LazyList 固定行高）/ 等价折算（LazyRow 横向、GridView 二维），故命中链可原样复用 `Container::on_hit_test_chain`，无需自行换算。

**运行期改条目数（`LazyList::set_count`）**：`LazyList` 的虚拟化窗口此前只能在构造或反序列化时定条目数，运行期变化只能重建整个列表或重挂 `ItemBuilder`。`set_count(int)` 补上这条入口，口径三条：负值按 0 处理（与带参构造、`deserialize_props` 同一口径，不分叉）；下标仍在新范围内的**存活条目不重建**（其展开态、输入内容、子控件身份原样保留），只有滚出窗口或越界的条目被回收、下次进入窗口时由 `ItemBuilder` 重建；条目数减少后当前偏移按新的 `max_scroll_offset()` 夹取（否则列表停在内容末尾之外的空白处）。焦点落在被回收条目上时随之失效（`FocusManager` 持弱引用）——宿主若需保留焦点应先把焦点移到仍在范围内的条目上。

**运行期刷新条目内容（`LazyList::invalidate_items`）**：与上面那枚的分工是**动总数 vs 动内容**——`on_layout` 只对可见窗口内**缺失的下标**跑 `ItemBuilder`，已有实例一律复用，故换了数据（或换了 builder）后已在窗口里的行仍显示旧内容，`set_count` 刻意不承担刷新（它的价值正是范围内条目保值）。`invalidate_items()` 就是那句「数据变了，让存活实例重吃一遍当前 builder」的显式失效：置失效位并标布局/绘制脏，**下一帧** `on_layout` 在算可见窗口之前整表回收 `live_`、随后按当前窗口与当前 builder 重建。时机口径是硬约束：**调用栈内不销毁任何控件**——条目刷新常在数据回调里发生，而同一栈里可能正在向被回收的条目派发事件，当场回收正是本仓库既有那一族 use-after-free 的形状，故一律推迟到布局。`count` / 滚动偏移 / `restore_key` / 吸附配置全部原样（刷新的是内容不是位置），焦点处置与 `set_count` 的回收同口径。

**滚动位置保存/恢复**：四个滚动控件（`Scroll` / `LazyList` / `LazyRow` / `GridView`）都有 `restore_key`（空 = 不参与）。控件在**首次可滚动布局**时按 `app::ScrollStorage` 恢复偏移（由 `deserialize_props` 显式给入的偏移优先），此后位置变化（滚轮 / 拖拽 / `set_scroll_offset`）即写回（仅内存，落盘由 App 决定）；恢复只生效一次，用户主动滚动不会再被回拉。契约与多窗口作用域隔离见 [`09-preferences-storage.md` §9.3](06-app-platform/09-preferences-storage.md#93-scrollstorage)。

**末尾锚定（`LazyList::scroll_to_end`）**：「行只增不减、视图跟尾」的日志 / 终端 / 监视卡形态需要一条「落到末尾」的入口，而**布局前它无法用 `scroll_to(max_scroll_offset())` 表达**——`max_scroll_offset()` 含视口高，首次布局前为 0，算出来的是整个内容高而非末尾（差一个视口高）。故 `scroll_to_end(bool animate = false)` 在尚未布局时把「末尾」记进既有的显式待定偏移单槽（与 `deserialize_props` 的 `scroll_offset` 同一枚槽、同一条应用路径、同一优先级：显式意图优先于 `restore_key` 恢复），由**首次可滚动布局**按当时的真实范围夹取落地；走同一条路径的收益是「与 `restore_key` 同时存在时谁赢」不需要重新定义，且意图**不落进序列化属性**（借 JSON 键表达运行期意图是要被替换的代偿形态）。已布局时等价于 `scroll_to(max_scroll_offset(), animate)`，夹取与 `reduce_motion` 分支全部沿用既有实现，不另造滑动时序。空表 / 零行高 / 零视口夹取结果为 0，不产生伪变化也不发通知。本方法是一次性意图，持续贴底（跟尾与冻结的判定）属显示状态机、不归控件。

**滚动增强契约**（吸附 / 下拉刷新 / 吸顶 / 余量上冒 / 偏移信号）：

- **吸附的单一实现**：`snap_extent`（吸附周期 dp，`<= 0` = 关闭）、`snap_paging`（以视口高为周期，此时 `snap_extent` 被忽略）、`snap_alignment`（`Start` / `Center` / `End`，条目对齐点相对视口顶部的取法）三属性由 `ScrollSnap` 承载，对齐点计算集中于 `ScrollViewport::snap_target`（`widget/scroll_viewport.h`），`Scroll` / `LazyList` / `GridView` 三个宿主共用（`LazyRow` 暂无吸附）；三键 `snap_extent` / `snap_paging` / `snap_alignment` 在三个宿主下一致往返，运行时偏移键仍各自沿用既有的 `offset`（`Scroll` / `LazyRow`）与 `scroll_offset`（`LazyList` / `GridView`）。收位周期内不做整除假设：末段不足一格时结果夹到 `max_scroll_offset`，故分页末尾停在最后一个**整页**对齐点。
- **收位是短滑动，不是跳变**：滚轮 / 拖拽落点后由 `begin_snap_glide()` 启动 `ScrollGlide`（150ms easeOutCubic）逐帧推进，自驱动 `tick_gestures`（不占 `Animator`，同 `ReorderableList`；步长在控件自己的 `tick_gestures` 入口经 `scaled_frame_dt` 折算一次，故应用内全局缩放与冻结同样覆盖它，见 [`05-event-navigation.md`](05-event-navigation.md#62-animator-与生命周期) §6.2）。`set_offset` / `set_scroll_offset` 这类**外部程序化跳转作废进行中的滑动**；滑动帧自身走私有 `apply_offset(offset, cancel_glide)` 且传 `cancel_glide = false`——否则收位只推进一帧即冻结在中途。`scroll_to(offset, animate)` 是公开的程序化滚动入口：`animate = false` 即时落位，`true` 时经同一条滑动时序（`reduce_motion` 下仍直落）。观测点 `is_gliding()`。
- **`reduce_motion` 短路**：`current_accessibility_settings().reduce_motion` 为真时，snap 收位与 `scroll_to(…, true)` 一律直落端点、不产生中间帧（状态与「走完」一致），对齐 `AnimationController::tick` / `Dismissible` / `ReorderableList` 的既有短路语义。
- **`PullToRefresh` 的双输入通道**：仅当滚动子树**已在顶部**才积累下拉距离——顶部判定取最近可滚动后代的 `accessibility_scroll()` 区间（`position <= min + 0.5`；无可滚动后代视为在顶部，静态内容可整体下拉）。① `DragRecognizer` 判定主轴为垂直（`|dy| ≥ |dx|`）且正在向下拖时劫持手势，位移经**双曲橡皮筋**映射 `raw·max_pull/(raw+max_pull)`：起段近 1:1 跟手、渐近 `max_pull` 且恒不越界（拖满 `max_pull` 恰达半上限，与缺省 `threshold = max_pull/2` 对齐保证可触发）；② 嵌套滚动协调下，子级到顶后未消费的滚轮余量经 `ScrollEvent::remaining_y` 上冒给本容器（本容器在命中链上位于子滚动控件的更浅层，路由见 [`05-event-navigation.md` §3.3](05-event-navigation.md#33-嵌套滚动协调滚轮余量上冒)），余量按 16dp / 增量单位折算后同样走橡皮筋（与 `ScrollProps::step_default()` 缺省同值）；门控不通过（刷新中 / 子树不在顶部 / 增量方向相反）时**原样回传 `remaining_y`** 交还更浅层，而非静默吞掉。三态 `Idle` / `Pulling` / `Refreshing`：松手时 `pull >= threshold` 且已注册 `on_refresh` 才触发一次回调并回弹到驻留高度（约 `threshold/2`，spinner 持续旋转），否则直接回弹归零；数据加载完成后由宿主调 `finish_refresh()` 收拢——不回调解散回调则 spinner 常驻。指示器是**覆盖层**（顶部半透明带 + 弧线 spinner）——不动布局盒、不推挤内容（[`05-event-navigation.md` §6.5](05-event-navigation.md#65-设计约束)「动画不改布局」），回弹走同一 `ScrollGlide`，`progress()`（`pull/threshold`，可 >1）供宿主联动。
- **`StickyHeader` 是纯绘制层语义**：控件正常参与布局（占据自身高度、随内容滚动被录入内容缓冲），宿主在内容 blit 合成之后把「已滚过头顶」的头部按 pin 位重绘于视口顶部——内容缓冲不因此逐帧重录（否则滑窗模型破产）。宿主识别钩子是 `Widget::is_sticky_header()`（默认 `false`）。**顶出规则**同 CSS `position: sticky` / `RecyclerView`：下一条头部的视口顶部逼近时把本条向上顶出，最后一条钉到底。`Scroll` 经 `child_nodes()` 递归累加 y 收集多个头部（多段堆叠），`LazyList` 的 `child_nodes()` 为空、粘性项作为普通行实例化，故各条目自管其 sticky。
- **偏移信号驱动滚动动画**：`offset_signal()` 懒创建 `State<float>` 并返回其只读句柄 `ReadOnlyState<float>`，任何滚动通道（滚轮、拖拽、收位滑动帧、程序化跳转）落位即发布；发布侧用镜像值比较而非 `State::get()` 回读（后者在 `effect` / `computed` 作用域会自订阅本控件而闭环）。宿主由此把偏移映射为视差、透明度、进度条——无需轮询，也无需子类化。
- **偏移变更回调是命令式旁听口**（`LazyList::set_on_scroll_changed`）：偏移信号那半只对响应式树有效——`LazyList::collect_signals` 不向控件树暴露该来源，故不在 `effect` 作用域内的宿主想知道「用户滚到底了没有」只能逐帧轮询 `scroll_offset()` 与 `max_scroll_offset()` 自比。回调挂在**仅有的两条落位路径**（`apply_offset` / `apply_restored_offset`）末端，因此来源不限（滚轮、收位滑动每帧、`set_scroll_offset`、无障碍滚动、拖入滚边、待定偏移与按键恢复落地）都通知，去重则免费来自两条路径开头的「夹取后同值即返回」：同值重复设置、已到底再请求更大偏移都不产生回调。参数与回调内的 `scroll_offset()` 同源（通知排在偏移与脏标记都落定之后）；传空 `std::function` 即注销，回调是本控件成员故随控件销毁自然失效、无需注销句柄。与 `offset_signal()` 并存、同一次落位各驱动一次。

### 3.4 列表与虚拟化

| 控件 | 关键属性 |
|:---|:---|
| `LazyList` | `count`、`item_extent`（固定行高，默认 48dp）、`scroll_offset`、`cache_extent`（可见区外预取缓冲）、`restore_key`、`snap_extent` / `snap_paging` / `snap_alignment`（`0` 表示无吸附）；辅助 API `set_scroll_offset` / `scroll_to_item` / `scroll_to` / `scroll_to_end`（末尾锚定，布局前即为意图，口径见 §3.3）/ `set_snap` / `offset_signal` / `set_on_scroll_changed`（偏移变更回调）/ `is_gliding` / `visible_range` / `live_item_count` / `set_cache_extent` / `set_restore_key` / `set_item_builder`（JSON 重建后挂条目）/ `invalidate_items`（刷新条目内容，下一帧生效）；滚轮滚动经 `on_scroll` 覆写处理（`widget/lazy_list.h`） |
| `LazyRow` | 主轴为水平；五枚属性 `item_count`、`item_extent`（子项固定宽度，默认 96）、`cache_extent`、`restore_key`、`padding`（表尾追加，schema 顺序即此序）已迁到属性单一声明形态（§2.5）：字段私有，写入 `set_item_count(...)` 一类链式写件，取值走无参读件（五行回落点都是库内常量提供者，故本型没有 `x(ctx)` 读件），撤表态走 `clear(LazyRowProps::item_extent_row())`；序列化只写已表态行，而运行时偏移键 `offset` 是**表外键**、不属任何行、恒输出（与 §4.1 的「未表态不序列化」不同源，见 `widget/lazy_row.h`）；条目构建器 `item_builder` 同样出表，是控件面的公有槽位（回调是运行时对象、不入 JSON，同 `Button::on_click` 的处置）；辅助 API `scroll_offset` / `max_scroll_offset` / `set_scroll_offset`（仅标绘制脏——可见窗口在 `on_paint` 现算，与 `LazyList` 需标布局脏不同）/ `set_item_builder`（JSON 重建后挂条目）/ `set_on_item_click`（`on_item_click` 事件，参数为索引）属本控件，`set_item_count` 在控件面被同名覆写一次以追加「清空已建条目」（转调属性面写件，值只有一份存储，§2.5）（`widget/lazy_row.h`） |
| `Repeater` | `items`（信号驱动），按模板渲染每个元素 |
| `ListView` | `items`（行数据）、`multi_select`（多选模式）；回调 `on_select` / `on_remove`（`widget/data_widgets.h`） |
| `DataTable` | `columns`（列描述）、`row_count`（只读）、`selected_row`（-1 = 无）、`sort_column`（-1 = 无）；回调 `on_sort` / `on_select`。**列宽收口**：声明列宽之和超过父级可用宽度时按同一比例收口（`on_layout` 算出本帧生效列宽，绘制与表头命中同取这一份），盒子再 `constrain` 到父约束；绘制一律裁到自身 `bounds`，行数多于可达高度时同样不外溢 |
| `TreeView` | 树形数据展示；`selected_row`（选中可见行，-1 = 无）；回调 `on_select` / `on_toggle` |
| `ReorderableList<T>` | 可拖拽重排列表（全量实例化、可变行高、内建垂直滚动）：`gap`、`scroll_offset`、`restore_key`、`drag_handle`（是否限定右侧手柄带起拖）、`auto_scroll_threshold`、`keyboard_reorder`（键盘重排路径开关，默认 `true`）；回调 `on_reorder(from, new_index)`；辅助 API `reorder` / `slot_for_center` / `item_top` / `drag_index` / `drop_slot` / `is_dragging` / `is_settling`，键盘通道 `set_keyboard_reorder` / `set_keyboard_index` / `keyboard_index` / `is_keyboard_grabbed` / `keyboard_grab_index` / `grab_keyboard_item` / `drop_keyboard_item` / `cancel_keyboard_grab`（`widget/reorderable_list.h`） |

**拖拽重排的数据契约与交互边界**：

- **控件直接改写数据**：构造注入 `State<std::vector<T>>` + `ItemBuilder`；松手落位后**控件自己**改写该 vector（`std::rotate` 语义）并重建子项，`on_reorder(from, new_index)` 在数据已改写之后触发（供宿主持久化）——避免「UI 动了数据没动」。`reorder(from, to)` 可程序化重排，`to` 为**落位后的最终下标**（与 `drop_slot()` 同语义）。
- **手柄带边界**：条目若自带点击（`Clickable` / `Button`），其 Press 被子项消费（冒泡 stop-on-handled），列表收不到按下事件 ⇒ 必须 `set_drag_handle(true)`：右侧 48dp 手柄带内命中链**不下降给子项**，由列表自己起拖；纯展示型条目（无点击）则整项可拖。
- **让位是绘制期偏移**：跟手 1:1；其余条目按「移除被拖项后的目标序」在 `on_paint` 位移、`on_hit_test_chain` 同步补偿 —— `Node::bounds` 保持不动（几何权威在 Node，逐帧改会击穿子控件 Display List 缓存）。换位判定取相邻项中点并带 **±2dp 滞回**（防边界抖动）。
- **落位动画**：松手后 spring 收敛到目标槽位（初速度按帧间差分估计），静止才提交数据；`reduce_motion` 下直接落位（同 `Dismissible` / `AnimationController` 的短路语义）。自驱动 `tick_gestures`，不使用 `Animator`。落位位移是 `State<double>` 句柄、弹簧驱动复用公共 `SpringAnimation`（不另持求解器与收敛判定，同 `DragToDismiss` 的收口口径）；该句柄不进信号采集面，逐帧写位移不触发重建。
- **近边缘自动滚动**：被拖项进入视口上下 48dp（`auto_scroll_threshold`）带内时按侵入深度比例滚动；滚动量吃进跟手位移（被拖项**屏幕位置守恒**）。拖拽期间滚轮被吞（同轴冲突）。虚拟化列表的重排**不做**（`LazyList` 保持只读滚动）。
- **键盘替代路径**（`keyboard_reorder`，默认开）：指针拖拽不是唯一取径，键盘操作者可经「移动光标 → 抓取 → 落位」完成同一次重排。获焦落在**首个可见项**（不是第 0 项，也不触发滚动——恢复滚动位置的控件获焦后位置不变），`↑` / `↓` 移光标、`Home` / `End` 跳首尾（越界自动 `scroll_to_item` 拉回可视），`Space` / `Enter` 抓取与落位（落位即走与拖拽同一条 `reorder(from, to)` 提交通道），`Esc` 取消。抓取项以「抬起态」重绘，光标环仅在该列表**持有焦点**时绘制（`inherit_theme(ctx).primary`，抓取时加粗）。鼠标拖拽进行中键盘路径整体让位（`drag_state_ != Idle`），两条通道不会互相踩。
- **键盘路径的可访问性与可定制性**：光标移动 / 抓取 / 落位 / 取消四类节点各播报一次（`Widget::announce` → `AccessibilityEventKind::Announcement`，词条 Id `msg::AURORA_REORDER_POSITION` / `.GRABBED` / `.DROPPED` / `.DROPPED_IN_PLACE` / `.CANCELLED`，对应规范名 `aurora.reorder.position` 等五条，经 `default_catalog()` 按 Id 解析、缺失时回落控件内声明的英文串，故宿主可整表登记译文）；落位项与原位相同时播报「未移动」而非静默。方向键之所以能到达列表，依赖 `Widget::wants_navigation_keys()`（默认 `false`）这一控件级 opt-in：见 [`05-event-navigation.md` §4.2](05-event-navigation.md#42-组件焦点接口)。`set_keyboard_reorder(false)` 关闭该路径（进行中的抓取同时清除），光标状态可经 `keyboard_index()` / `is_keyboard_grabbed()` / `keyboard_grab_index()` 观测，也可用 `set_keyboard_index(i)` 程序化设定。

### 3.5 结构与生命周期

| 控件 | 关键属性 |
|:---|:---|
| `Show` | `visible`（bool 信号，序列化键亦为 `visible`；构造入参名 `condition`），为真才渲染子节点 |
| `Lifecycle` | `on_mount`（挂载回调，可访问 `BuildContext`）、`on_unmount`（卸载 / 析构回调）。对齐 React `useEffect` 与 Flutter `initState` + `dispose`。`Node` 析构时清理，覆盖 `Repeater` 缩容与 `Navigator` pop |
| `Timer` | 组件级定时器 |
| `Provider` | 环境注入（详见 [`07-environment-modifier.md`](07-environment-modifier.md)） |
| `Hero` | 共享元素转场包装（`navigation/hero.h`）；`tag`（跨页配对键），单子节点 |
| `Canvas` | 自定义绘制回调，用于高频绘制场景（`widget/canvas.h`）。尺寸由自有 `width` / `height` 成员承担——`width()` / `height()` setter 与 `on_layout` 读同一套，序列化也以这两个键投影自有成员（覆盖基类那份对 Canvas 恒为 `auto` 的尺寸意图），反序列化写回同一真源；绘制回调不可序列化，故**不可从静态 JSON 重建**（工厂按已知类型报 `GeneralNotSupported`，快照以 `note` 键声明这一点） |
| `Dismissible` | 滑动消除包装（`widget/dismissible.h`）：单子节点沿 `axis`（默认 Horizontal）拖拽至阈值后消除，对标 Flutter `Dismissible`；手势由每帧 `tick` 驱动 |
| `CommandPalette` | 模态命令面板（`widget/command_palette.h`）：居中浮层，按关键字模糊检索并执行命令，依赖 `CommandRegistry`（未绑定时为空列表）；`open` / `close` 切换。搜索框占位符与空态提示是**控件内置**上屏文案，按词条 Id `msg::AURORA_COMMAND_PALETTE_PLACEHOLDER` / `.NO_RESULTS`（规范名 `command_palette.placeholder` / `.no_results`，见 [`07-environment-modifier.md`](07-environment-modifier.md#62-控件内置文案规范名--id-契约) §6.2）查表，可经 `set_placeholder` / `set_empty_message` 覆盖为字面文本（覆盖后不再走 i18n），或经 `set_placeholder_key` / `set_empty_message_key` 换词条 Id（换 Id 会清掉此前的文本覆盖） |

### 3.6 图像、绘制与占位

| 控件 | 说明 |
|:---|:---|
| `ImageView` | 已解码位图作控件面公有槽位 `bitmap`（运行期载荷，不进属性表、不序列化；替换走 `set_bitmap(Image)`，布局档标脏），属性面已迁到属性单一声明形态（§2.5）：唯一表行 `source`（源文件路径，只服务序列化 / 占位，不参与布局与绘制，故不声明脏档），取值 `source()`、写入 `set_source(path)`、撤表态 `clear(ImageViewProps::source_row())`。`image_width` / `image_height` 是**派生只读键**——由位图尺寸现算、不可写入，故不进权威表，在 `describe_static` 里追加在表行之后（schema 的键与序不变），序列化照写、反序列化不回填。URL 源经注入的 `ImageFetcher`（`ImageFetcher` / `from_url` / `begin_load` / `ImageLoadState::Loading/Loaded/Failed` / `ImageCache`，见 `image_widget.h`）异步加载；未注入 fetcher 时降级为占位。**序列化类型名为 `Image`**。`width()` / `height()` 是 widget 级方法，不进 `Props` |
| `Icon` | 图标控件（`widget/icon_widget.h`，第 75 个 widget）：按语义名（`icon` 键，经 `IconRegistry` 查表）或代码侧 `IconData` 字面直绘字形 / SVG。`size`（dp 正方形，基准档 `IconSize` 16/20/24/32）、`color`（空 = 跟随主题 `on_surface_variant`）、`semantic_label`（非空才进语义树，覆写 `accessibility_label()`；空 = 纯装饰）。**库不内置任何图标资产**：字体经 `FontEngine::register_font*` 由应用注册，语义名经 `IconRegistry` 由应用注册；未注册名字绘制侧跳过（不崩溃、不画占位），`validate_ui` 报 `icon-name-not-registered` |
| `IconButton` | 图标按钮（第 76 个 widget）：方形点击区内绘制图标（图标盒 + 两侧 `padding`），`on_click` 回调经 `activate()` 在 Release 且未拖拽/未长按时同步派发；未设色时按启用 / 悬停 / 按下 / 禁用四态取主题角色（禁用降级、焦点态画焦点环）。`wants_click()` 仅在启用且有回调时为 true——禁用态吞掉点击不冒泡 |
| `VideoPlayer` | 视频播放控件（`media/video_player.h`）；`fit`（`BoxFit` 枚举：Fill / Contain / Cover 等）、`show_controls`；回调 `on_tap` / `on_double_tap`；帧源经 `set_source` 注入 |
| `VideoControls` | 视频播放控件叠层（`media/video_controls.h`），配 `VideoPlayer` 使用，单子容器 |
| `Placeholder` | 通用降级占位盒（`widget/placeholder.h`），序列化键 `message` 说明文字（`au::Placeholder("…")` 或 `.set_message("…")` 构造，非聚合类型、无 initializer_list 构造） |
| `Skeleton` | 骨架屏加载占位（shimmer 动画，`width` / `height` / `color` / `highlight` / `duration` 五属性全量序列化往返） |
| `BottomNavBar` | 导航项 `items`（每项含 icon 绘制器与 label）与回调 `on_select` 是控件本体的槽位（不可序列化）；属性表七行——`selected_index` / `bar_height`（常量档，无参读件）与 `background_color` / `divider_color` / `selected_color` / `unselected_color` / `pill_color`（活令牌档，带上下文读件）；按项等分宽度布局（已表态的行才进序列化，`items` 含绘制器故不入 JSON） |
| `TitleBar` | 自绘标题栏 / CSD |
| `WindowResizeGrip` | 无边框窗口的拖边缩放（`widget/window_resize_grip.h`）：单子容器，把「在窗口边缘按下」翻译成 `WindowChrome::begin_resize(edge)`；唯一属性 `band`（边缘带厚度 dp，默认 6，非正值关闭手势）。八档边档（四边 + 四角，角落取两倍带宽、优先于边缘）配四档光标，带内按下即发起系统级缩放并消费该事件、带外一律透传给子件；`WindowMode` 非 `Normal`（最大化 / 全屏 / 最小化）时整条不命中。自身零绘制 |
| `ToolBar` / `MenuBar` / `TabBar` | 工具栏 / 菜单条 / 标签页。`ToolBar` 已迁到属性单一声明形态（§2.5）：六行 `bar_height`（默认 48dp）/ `gap`（8dp）/ `padding`（`EdgeInsets`，默认 `0/12/0/12`）/ `background_color`（活令牌档，回落 `roles.surface`）/ `divider_thickness`（0 = 不画，默认 0）/ `divider_color`（回落 `roles.outline_variant`，`requires_prop("divider_thickness")`）。底色与底边分隔线各由这两行决定，默认外观即设计稿口径（`surface` + 零描边 + `padding: 0 12px`），旧观感用 `.set_divider_thickness(1.0F)` 表态。子项按父宽有界测量，`flex_weight > 0` 的子项（`Spacer` / `.expand()`）瓜分剩余宽度，右端分组不会被推出可视区 |
| `TabBody` | 标签内容体（`widget/recipes.h`，`detail` 命名空间）：按 `selected` 索引显示对应页，随状态刷新；与 `TabBar` 配套使用 |
| `StatusBar` | 底部状态栏（`widget/toolbar.h`）；已迁到属性单一声明形态，六行与 `ToolBar` 同形：`bar_height`（默认 34dp）、`gap`（16dp）、`padding`（`EdgeInsets`，默认 `2/16/10/16`）、`background_color`（回落 `roles.surface`）、`divider_thickness`（默认 0）、`divider_color`（回落 `roles.outline_variant`）；顶边分隔线只在厚度为正时上屏；子项在「栏高减上下内边距」的内容带内垂直居中（设计稿的不对称内边距因此可表达），按父宽有界测量并支持 flex（`Spacer` 把其后分组推到右端）；无弹性子项时尾项保留右对齐 |
| `Dialog` / `Popup` / `ToastHost` | 对话框 / 弹出层 / 轻提示宿主（`ToastHost::show(text, duration_ms)` 投放）。**Dialog 的几何与命中契约**：打开态 `on_layout` 把居中后的内容盒写入 `children_[0]`（几何权威唯一在 `Node::bounds_`），`on_paint` 直接读该盒落笔、遮罩按自身 bounds 铺满——两处各算一遍居中必然分叉。命中分两区：内容盒内下降到内容子树（按钮等可交互控件正常命中）；内容盒外（遮罩区）**本控件自身入链吸收该次点击、不下落穿透**到对话框下方的视口，且**不触发** `on_close_`（遮罩吸收 ≠ 取消）。关闭态命中链恒为空，即便上帧 `bounds` 仍有效。`show()` / `close()` / `set_content()` 均须标布局脏（`on_layout` 以 `open_` 为分支且布局缓存只看约束相等，不标脏则开/关切换与换内容都会被缓存跳过），并**同时标绘制脏**：可见态由 `open_` 直接决定（不是响应式属性），只标布局脏时「不重排的局部重绘」路径会重放关闭态的旧显示列表，遮罩不出现或关不掉。焦点作用域：`show` / `close` 经 `resolve_focus_manager(*this)` push/pop（不是直读 `current_focus_manager()`——开关常在派发栈外发生，解析契约见 [`05-event-navigation.md`](05-event-navigation.md#41-focusmanager) §4.1），只弹**自己压过**的那一帧（未入树时 `show()` 跳过压栈，`close()` 也不得削掉宿主的既有作用域） |
| `ProgressDialog` | 模态进度对话框（`widget/drawer.h`）；`message`、`progress`（0..1，-1 = 不确定态）、`open`、`cancellable`；回调 `on_cancel` |
| `OverlayHost` | 浮层宿主（`widget/popup.h`）；`add_overlay(Node)` 追加浮层并返回**可移除序号**（`std::optional<std::size_t>`，宿主尚无基础内容时为 `std::nullopt`——此时新节点落在序号 0，而 0 恒被解释为**基础内容**、`remove_overlay` 拒收，返回它等于给调用方一个永远删不掉的下标），`remove_overlay(index)` 拒收 0 与越界序号；允许多子 |

**无边框窗口的拖边缩放**（`WindowResizeGrip`）：`WindowChrome` 的五个动作里，`begin_move` / `minimize` / `toggle_maximize` / `set_fullscreen` / `close` 由 `TitleBar` 消费，`begin_resize` 的唯一消费方是本控件。**手势在按下时当场发起**：Wayland 的 `xdg_toplevel.resize` 带 serial、过期即被合成器丢弃，故不能「先记坐标、等 Move 再判断」——`on_pointer_event` 收到 `Press(Left)` 就按当前指针位置定档并调 `begin_resize`，与 `TitleBar` 空白区发起移动同一约束。**带宽钳制**：`band` 不超过最短边的四分之一，否则窄窗的边缘带会吃满内容、内容再也点不到；角落取 `min(2 × band, 最短边 / 2)`——只有 `band × band` 时指针必须落进 6×6 的格子，斜向缩放实测几乎抓不到。**命中链形态**：带内 `on_hit_test_chain` 返回空链（由基类按 `wants_click()` 补入自身），带外返回子件链并前置自身；带内不下降是必须的，否则拖动边缘会先落到内容里的按钮上。**光标按档给出**：五档边档映射 `ResizeNS` / `ResizeEW` / `ResizeNWSE` / `ResizeNESW`，带外返回 `nullopt` 把决定权交还更深处。档位在**命中测试阶段**写入（命中测试先于悬停光标解析发生），因此指针沿边框移动时形状即刻跟随；若改在 `Move` 事件里推光标，离开边缘后会留下粘住的上一个形状（派发器只在链上形状变化时下发）。**与 `WindowChrome` 的关系**：控件只做「命中 + 转发」，平台差异（Win32 `SC_SIZE` 模态循环、X11 `_NET_WM_MOVERESIZE`、Wayland 请求、GLFW / macOS 各自实现）全在 `Surface::begin_window_resize` 之后；D3D11 与 wgpu 面按既有缺口不转发，本控件在那些后端上是可观测的 no-op。

`MenuBar`（自绘，`widget/menu_bar.h`）的数据侧是**应用级单一真源**：菜单项结构 `MenuItem`（`app/menu.h`）与顶级菜单结构 `Menu`（`widget/menu_bar.h`）既被自绘 `MenuBar` 消费，也被 `Modifier` 层的上下文菜单与 `SystemTray` 共用；纯数据模型 `MenuModel` 与投影函数（`to_menu_model` / `to_menu_models` / `from_menu_model`）从**同一批结构**投影出「无行为、无渲染提示」的数据视图，供原生菜单桥消费（契约与投影方向见 [`08-platform-shell-3.md`](06-app-platform/08-platform-shell-3.md#84-菜单快捷键命令与显示) §8.4）。控件自身不参与投影：`MenuBar` 存的仍是 `std::vector<Menu>`，其构造、绘制与命中逻辑与投影无关；`Menu` / `MenuItem` 为原生桥而增的 `id` 字段不参与自绘任何分支。自绘与原生是同一份模型的**二显一存**，不另立平行菜单 API（命令行入口在 [`GUIDELINE.md`](GUIDELINE.md)）。原生渲染路径的现状（契约见 [`08-platform-shell-3.md`](06-app-platform/08-platform-shell-3.md#84-菜单快捷键命令与显示) §8.4）：Win32（`HMENU` 桥）与 macOS（应用级 `NSMenu` 桥）均已落地，经 `app/native_menu_bar.h` 门面安装；Linux 无 OS 级菜单栏机制，能力位如实为 `false` 并**回落本自绘路径**——此时本控件即唯一渲染路径，行为不变；安装入口在桥缺位平台明确报错（`native-menu-unsupported`）而非静默。

### 3.7 平台与调试

| 控件 / 设施 | 说明 |
|:---|:---|
| `WebView` | 系统原生 Web 嵌入控件（`webview/web_view.h`，`aurora::webview`）。属性表七行（权威表 + 链式写件，同 §2.5）：`url` / `html` / `base_uri` / `mode`（`WebViewMode` 枚举：Interactive / Snapshot）/ `zoom_factor` / `javascript_enabled` / `background`；回调 `on_navigation` / `on_title_changed` / `on_web_message` / `on_process_failed` 旁挂、**不进序列化面**。**降级而非中止**：引擎不可用时 `degraded()` 为真、呈现占位盒，能力经 `capabilities()` / `feature_flags().webview` 运行期查询（归因 slug 见 [`12-requirements.md`](06-app-platform/12-requirements.md#121-specplatformzero-ifdef001-零-ifdef-跨平台--插件式平台扩展) §12.1）。**像素不经 `Painter` 合成**：交互模式由宿主 `NativeViewHost` 作原生子视图叠加显示、快照模式只作像素来源，契约同 §12.1 |
| `InspectorPanel` | 左右分栏 Widget 树浏览器 + 属性编辑器（详见 [`08-tooling.md`](08-tooling.md)） |
| `PerfOverlay` | 帧率 / 性能 HUD（`app/perf_overlay.h`）；`visible`、`show_counters`；每帧从 `FrameStats` 重读，故 `can_cache_display_list()` 为 `false`；读数陈旧（`FrameStats::is_stale()`）时第一行灰化并追加 `stale <空闲秒数>` |
| `inspect.h` | 控件树检查函数集 |
| `recipes.h` | 高频组合配方 |

### 3.8 图表控件

图表控件族按「每图一个叶控件 + 纯值 Props」组织，现已全部落地。五图共享公共数据层 `widget/chart_common.h`、事件三件套（`wants_click` / `on_hover_change` 标脏 / `on_pointer_event` 自处理 Move·Release）、`geom_` 缓存（绘制与命中同源）、十字准线 + 图例 hover 联动、grow-in 进入动画（`Animator::current()`，无 Animator 时降级到终态）。

| 控件 | 说明 |
|:---|:---|
| `BarChart` | 柱状图（`widget/bar_chart.h`）。`series`（`ChartSeries{name, values, color?}` 数组，多系列分组并排）、`categories`（类目标签，缺省序号）、`stacked`、`bar_width_ratio`、`bar_corner_radius`、`show_crosshair`、`axis_x`（类目轴）/ `axis_y`（数值轴）、`legend`、`padding`；回调 `on_point_tapped(series_idx, point_idx)`。十枚属性已迁到属性单一声明形态（§2.5）：字段私有，写入 `set_series({...})` / `set_legend(ChartLegendSpec{...})` 一类链式写件，取值走无参读件（十行的回落点全是库内常量——轴与网格的配色取自继承主题、不属属性面，故本型没有 `x(ctx)` 读件），撤表态走 `clear(BarChartProps::stacked_row())`；`BarChart::set_series` 是控件侧的同名覆写（写入后重播 grow-in 入场动画），值仍由同一行给出；`stacked` 与 `bar_width_ratio` 除绘制外还进数值轴域与柱体几何（都在布局期算定），故两枚一并带布局档——迁移前那两枚手写 setter 只标绘制档，几何缓存要等下一次无关重排才追上；`axis_x` / `axis_y` / `legend` / `padding` 四枚迁移前只标布局，现按消费点补绘制档（前三枚在绘制趟被直接读，`padding` 只进布局期的几何，此档随 `LineChart` 同键口径） |
| `LineChart` | 折线图（`widget/line_chart.h`）。`series`（等距 x = 索引）、`show_dots`、`line_width`、`axis_x` / `axis_y`（双 `LinearScale`）、`legend`、`padding`；`show_crosshair` 控制十字准线；回调 `on_point_tapped(series_idx, point_idx)`。十枚属性（另有 `categories` / `dot_radius`）已迁到属性单一声明形态（§2.5）：字段私有，写入 `set_series({...})` / `set_axis_x(ChartAxisSpec{...})` 一类链式写件，取值走无参读件（十行的回落点全是库内常量——轴与网格的配色取自继承主题、不属属性面，故本型没有 `x(ctx)` 读件），撤表态走 `clear(LineChartProps::legend_row())`；`LineChart::set_series` 是控件侧的同名覆写（写入后重播 grow-in 入场动画），值仍由同一行给出 |
| `Sparkline` | 迷你走势图（`widget/sparkline.h`），最薄：**无轴 / 无网格 / 无图例 / 无交互**。六枚属性 `values`（单系列）/ `color`（缺省取内置色板首色）/ `line_width` / `show_end_dot` / `dot_radius` / `padding` 已迁到属性单一声明形态（§2.5）：字段私有，写入 `set_values({...})` 一类链式写件，取值走无参读件 `values()` / `color()` / …（六行的回落点都是库内常量提供者，故本型没有 `x(ctx)` 读件），撤表态走 `clear(SparklineProps::values_row())` |
| `PieChart` | 饼图 / 环形图（`widget/pie_chart.h`）。`sections`（`PieSection{name, value, color?}` 数组）、`center_space_ratio`（> 0 即环形）、`start_angle`（度，12 点起）、`show_percentage_labels`、`section_gap`、`legend`、`padding`；命中按极坐标（半径 + 角度）判扇区；回调 `on_section_tapped(section_idx)`。七枚属性已迁到属性单一声明形态（§2.5）：字段私有，写入 `set_sections({...})` / `set_legend(ChartLegendSpec{...})` 一类链式写件，取值走无参读件（七行的回落点全是库内常量——扇区配色取自继承主题与色板、不属属性面，故本型没有 `x(ctx)` 读件），撤表态走 `clear(PieChartProps::legend_row())`；`PieChart::set_sections` 是控件侧的同名覆写（写入后重播 grow-in 入场动画），值仍由同一行给出；`section_gap` 迁移前**没有写件**（只能经字段直写或 JSON 抵达），本表按「每行恰一写件」补出写件并只标绘制档；`center_space_ratio` 与 `legend` 除绘制外还进布局期的几何（内半径在那趟算定、图例带同样在这扣减），而迁移前分别只标绘制 / 只标布局各半，单标一档会让另一趟停在旧值，故两枚一并带布局 + 绘制；`padding` 迁移前只标布局，现按图表族同键口径补绘制档 |
| `ScatterChart` | 散点图（`widget/scatter_chart.h`）。`series`（`ScatterSeries{name, points: [{x,y}], dot_radius, color?}`，显式 `ChartPoint`）、`axis_x` / `axis_y`（双 `LinearScale`）、`legend`、`padding`；命中按最近点欧氏距离（半径 = `dot_radius + 4dp`）；回调 `on_point_tapped(series_idx, point_idx)`。六枚属性已迁到属性单一声明形态（§2.5）：字段私有，写入 `set_series({...})` / `set_axis_x(ChartAxisSpec{...})` 一类链式写件，取值走无参读件（六行的回落点全是库内常量——散点配色取自继承主题与色板、点半径住在 `ScatterSeries` 结构体里而非属性面，故本型没有 `x(ctx)` 读件），撤表态走 `clear(ScatterChartProps::legend_row())`；`ScatterChart::set_series` 是控件侧的同名覆写（写入后重播 grow-in 入场动画），值仍由同一行给出；`show_crosshair` 迁移前**没有写件**（只能经字段直写或 JSON 抵达），本表按「每行恰一写件」补出写件并只标绘制档；`axis_x` / `axis_y` / `legend` 迁移前只标布局，而三者的可见性、标签与名称同时被绘制趟直接读（刻度画不画、色块与文字），单标一档会让另一趟停在旧值，故三枚一并带布局 + 绘制；`padding` 迁移前只标布局，现按图表族同键口径补绘制档 |

**公共数据层**（`widget/chart_common.h`，纯值、可无头单测）：`ChartPoint` / `ChartSeries` / `ScatterSeries` / `PieSection` / `ChartAxisSpec` / `LegendPosition` / `ChartLegendSpec` / `LinearScale` / `BandScale` / `chart_palette` / `resolve_series_color`。

四条族级契约：

1. **数据与视觉配置都是纯值属性**，整包进序列化面（`to_json` / `from_json` / `diff` / `apply_patch`）——AI 可经 schema + `from_json` 生成带真实数据的图表；交互回调（如 `on_point_tapped`）旁挂、**不进序列化面**。五图都已迁到属性单一声明形态，口径统一为「只写必填行与已表态行」（§2.5 / §4.1），即未表态的属性键不落盘——迁移前按全量键输出的那图（`ScatterChart`）也改从本口径。
2. **轴域与命中反查同源**：渲染、刻度生成、hover 命中都消费同一份 `LinearScale` / `BandScale`，不得各算一遍。
3. **绘制不得越出控件 `bounds`**：控件自身的绘制越界不会被擦除（残影），脏区按 `Widget::dirty_bounds()`（= `paint_bounds_` ∪ 盒外装饰）标记。轴留白与图例带在控件内部以 `padding` 预留，悬浮值框按可用区夹取 / 翻转。唯一被认可的盒外绘制是基类统一焦点环，其外扩已由 `dirty_bounds()` 承担（见 [`05-event-navigation.md`](05-event-navigation.md#44-焦点可视化基类统一焦点环) §4.4）；滚动条画在滚动容器自身盒**内**（内容盒收缩预留带宽，条不越界），故不引入第二处盒外绘制。
4. **取色与取 Locale 一律带回退**：系列色 = 显式 `color` > 主题图表色板 `ChartPalette`（经 `ThemeExtension<T>` 接入，应用可在根主题播种 `Theme::light().with_extension(ChartPalette::light())`）> 内置 8 色板（`chart_palette(index % 8)`，未注册 `ChartPalette` 时回落，观感同值）；网格 / 标签色取自 `inherit_theme(ctx)`；刻度文本经 `format_number(v, locale, digits)`，Locale 用 `ctx.environment<Locale>()` 取值、**未注入回退 `Locale{}`**（`render_to_png` 传 `constexpr BuildContext`，`env_of<Locale>` 会断言失败）。

健壮性降级：空数据只画轴；`range == 0` 时域退化为 `[v, v+1]`（全 0 即 `[0,1]`）；NaN / ±inf 数据点跳过；点数超限时截断。反序列化对畸形数组元素逐项跳过并 `Diagnostics::degraded`，绝不抛异常；例外是已迁形态的数组值行——`Sparkline` 的 `values` 经 `PropCodec<std::vector<double>>` 的宽容通路（该 codec 未登记 `validate`），坏元素与非数组整值都只退回应得值、该行照常表态且**不上报**，与迁移前逐字相同；`LineChart` 与 `BarChart` 各自的五枚结构化行（`series` / `categories` / `axis_x` / `axis_y` / `legend`）同走这条通路，其四枚 codec（`std::vector<ChartSeries>` / `std::vector<std::string>` / `ChartAxisSpec` / `ChartLegendSpec`）也一律未登记 `validate`，畸形字段与缺字段逐项回退各字段默认、照常表态且不上报；`PieChart` 的两枚结构化行（`sections` / `legend`）同此，其中 `std::vector<PieSection>` 是本批新登记的 codec，同样只给类型名 / JSON 类型 / 双向转换而未登记 `validate`；`ScatterChart` 的四枚结构化行（`series` / `axis_x` / `axis_y` / `legend`）同此，其中 `std::vector<ScatterSeries>` 也是新登记的 codec，其 `points` 里的数组项长度不足 2 或首元素非数值时**整项丢弃**、非对象的系列元素整项跳过，同样照常表态且不上报——点坐标由系列转换器**内联**编解码（`[[x, y], ...]` 形态），故 `ChartPoint` 从不作为一行出现、本头也不为它单列一档。会上报的是登记了 `validate` 的行（`Sparkline` 与 `LineChart` 的 `line_width` / `dot_radius` 越界——负值不再被 `std::max` 静默烘成 `0.0`，而是不写入、该行退回未表态取回落点，颜色 / 留白 / 开关形态不符同此；`BarChart` 的 `bar_width_ratio` / `bar_corner_radius` 与 `PieChart` 的 `center_space_ratio` / `section_gap` 同此，且这四枚行迁移前在反序列化通路上是**夹取写入**（越界值被收进 `[0.05,1]`、`[0,0.95]` 与非负），本轮改为拒绝写入，而运行时写件仍按原样存入、几何计算里的夹取继续兜底；`padding` 与开关行在五型同此——迁移前各型都是 `json_to_edge_insets` 直接覆盖（非对象整值烘成四边全 0 且照常取值、负字段照收）与「形态不符静默跳过保留现值」，现分别经 `PropCodec<EdgeInsets>` 与 `bool` codec 的 `validate`，拒写、撤表态并进 `Diagnostics`。`PieChart` 比这多一处口径差：迁移前 `set_center_space_ratio` 在**写入时**就夹进 `[0,0.95]`（读件因此回不到越界原值），本轮改为照原样存入、由 `compute_geometry` 在使用点夹取，生效像素同值而读件口径与其余各行一致；`section_gap` 迁移前更是**没有写件**（只能经字段直写或 JSON 抵达），本轮按「每行恰一写件」补出；`ScatterChart` 没有带上下界的数值行，故它的两枚标量行只撞形态校验（`show_crosshair` 非 bool、`padding` 非对象 / 字段非数值 / 负值），而 `show_crosshair` 与 `PieChart` 的 `section_gap` 同属「迁移前没有写件」那一类，本轮同样补出。容器行的「同值写入短路」要求元素可判等，故 `ChartSeries` / `ChartAxisSpec` / `ChartLegendSpec` / `PieSection` 各带一枚 `= default` 的逐字段 `operator==`（`std::vector<T>::operator==` 声明了但无约束，`T` 不可判等时红在实例化那一点）；`ScatterChart` 的散点数组是**两层嵌套容器**，故判等必须成对补齐——`ScatterSeries::operator==` 逐成员时还要逐元素比较 `ChartPoint`，两枚 `= default` 缺任一枚都在实例化那一点失败。

---

## 4 控件可定制性契约

全部交互控件（`Button` / `Checkbox` / `Switch` / `Slider` / `ProgressIndicator` / `RadioGroup` / `SpinBox` / `TextInput` / `Dropdown` / `TabBar` / `Chip` / `Badge` / `SegmentedControl`）统一遵循以下四条契约。新增控件必须同样遵守。

### 4.1 主题回退

强调色（`active_color` / `accent_color` / `focused_border_color` 等）一律为 `std::optional<Color>`。未显式设置时，绘制期经 `inherit_theme(ctx)` 解析对应角色（`ThemeScope` 换肤即生效），且**未设置不序列化**——保留「跟随主题」语义，`to_json` / `from_json` 往返不丢失意图。`Button` / `Divider` 遵同一契约，但已迁到属性单一声明形态（§2.5），「未设」不再由公有 `std::optional` 字段外泄表达，而是写在该行的回落点上：`Button` 的 `color` / `on_color` / `disabled_color` 三行按 `variant` 档位回落（`Filled` 即 `roles.primary` / `roles.on_primary` / `roles.surface_container_high`，`Tonal` 取 `surface_container_high` / `on_surface`，`Outlined` 取透明底 / `primary` / 无底，`Text` 取透明底 / `on_surface_variant` / 无底；描边另由 `Outlined` 档在 `border_*` 两行均未表态时补 `roles.outline_variant` 与 1dp），`Divider` 的 `color` 回落 `roles.outline_variant`；表态位是 `*Props` 的私有 `std::optional`，故行解析点就是同名读件 `x(const BuildContext &)`（`color(ctx)` / `on_color(ctx)` / `thickness(ctx)`），受保护的 `resolve_background(ctx)` / `resolve_text_color(ctx)` 仍在，但只负责按状态档挑色后调用同名读件，不再是默认值的落点。响应式来源行另有一只同名写件收 `ReadOnlyState<Color>`（`Button::set_color` / `Button::set_on_color`），句柄自身可空即「未表态」，不再有 `ReadOnlyState<std::optional<Color>>` 那种双重空态；`describe_static` 的 `default_expr`（按档派生的行发 `"by_variant"`，仍未被表态固定）由行上的回落点派生，仍是 AI/codegen 面文档值、不参与运行时。

**度量、形状与惯例同契约**——首批把颜色侧的两态语义推广到令牌层，逐控件落点清单如下：

| 控件 / 面 | 属性（未显式设值时解算） | 令牌 | 解算点 |
| :--- | :--- | :--- | :--- |
| `Button` | `corner_radius` | `theme.shapes.small` | `corner_radius(ctx)`（读件即解析点；每帧由 `on_paint` 解算一次，再传给 `paint_background` / `paint_border`，避免背景与描边取到两个半径） |
| `Button` | `padding` / `font_size` | `theme.spacing.large`（`Medium` 档水平）/ `theme.spacing.medium`（`Small` 档水平）与 `theme.spacing.small`（垂直）；`type_scale.body_medium` / `type_scale.body_small`（按 `size_tier`） | `padding(ctx)` / `font_size(ctx)`（布局与绘制同源；两行的派生回落点都读 `size_tier` 行） |
| `Divider` | `thickness` | `theme.controls.separator_thickness` | `thickness(ctx)`（`color` 同形，回落 `roles.outline_variant`；控件侧的 `resolve_thickness` / `resolve_color` 随迁移退役） |
| `Checkbox` | `size` | `theme.controls.indicator_size` | `resolve_size(ctx)` |
| `Dialog` 工厂 | 动作按钮排布、标题对齐、行距 | `theme.conventions.dialog_button_order` / `dialog_title_alignment`、`theme.spacing.medium` / `large` | `detail::dialog_actions` / `dialog_title_text` / `dialog_stretches_children`；两个工厂的末位形参是 `const Theme & = Theme::defaults()` |
| `Text` | `font_size` | `type_scale.body_medium`（字阶档，`theme_tokens` 表外的**非注册组**，故 `default_expr` 登记为 `type_scale.body_medium` 而非 `theme.*` 前缀） | `font_size(ctx)`（派生档回落点 `TextProps::font_size_default(self, ctx)`；主题被写成非正字号时兜底取 `TypeScale{}` 的声明默认值，不另立第二份 14pt 常量） |

字重写件统一只收 `FontWeight` 枚举（`TextProps::set_font_weight(FontWeight)` / `ButtonProps::set_font_weight(FontWeight)`，无 `int` 重载）；`font_weight` 序列化键在 JSON 线协议中保持 `"100"`…`"900"` 数值字符串，由 `json_to_font_weight` / `font_weight_to_json` 在反序列化与序列化边界转换，非法取值按既有规则回落 `FontWeight::Normal`。连续字重经 `Font::variations` 的 `wght` 轴表达。
| 滚动容器（`Scroll` / `LazyList` / `GridView` / `LazyRow`） | 内容盒收缩带宽 | `theme.controls.scrollbar_thickness` | 布局期消费：`Classic` 档按 `thickness + 2×inset` 收缩内容盒、预留右侧 / 底侧带宽；`Overlay` 档不收缩，悬停 / 滚动后按同带宽浮层绘制（`widget/detail/scrollbar.h::reserve_band()` 两档共用） |
| `Widget` | 焦点环环宽 / 环距 | `theme.controls.focus_ring_width` / `theme.controls.focus_ring_inset` | `paint_content` 取两值画环、`dirty_bounds()` 取两帧外扩并集（环宽由小变大不裁新环带、由大变小不留残影）；窗口脏区收集与 `Scroll` 离屏缓冲两读取方调同一入口、天然同源 |

三行度量项与颜色面逐条同构：未表态即不序列化、`describe_static` 的 `default_value` 登记令牌路径串（`"theme.shapes.small"` / `"theme.spacing.large" / "theme.spacing.medium" / "theme.spacing.small"` / `"theme.controls.separator_thickness"` / `"theme.controls.indicator_size"`，均为 AI/codegen 面文档值，不参与运行时）——`Button` / `Divider` 迁移后这串由行上的回落点自动派生，不再手抄；`Checkbox` 仍是公有 `std::optional` 字段 + 手写 `default_value`。显式设值一律优先，两态语义见 §2.5。`Dialog` 那行的主题来自 `Theme::defaults()`（风格轴探测档），因此它是「惯例真实生效」的落点：`AcceptFirst` + `Leading` 档（Material / Windows / KDE）产出的节点树与接线前逐位同构，其余档位才多包一层右靠容器——右靠需要自由空间，故非默认档的动作行会被拉到 `Dialog` 给的内容盒宽（`Dialog::on_layout` 的 0.8× 上限），这是排布观感的取舍而非尺寸变化。

**滚动条几何、模式与交互（新增）**：四容器（`Scroll` / `LazyList` / `GridView` / `LazyRow`）共享 `widget/detail/scrollbar.h` 的纯函数内核，几何与绘制逐位同构。滑块长度 `thumb = clamp(track × viewport/content, min(24, track), track)`（`track = viewport − 2×inset`；`min` 取 `min(24, track)` 是为防 `std::clamp` 的 `lo ≤ hi` 前提违例；`track ≤ 0` 即不溢出、不绘制）；拖拽映射 `Δoffset = Δpointer × max_offset/(track − thumb)`，`track == thumb` 的退化几何（内容填满视口，本不该出现条）短路不响应拖拽；轨道点击翻一页（`±(viewport − thumb)`）。模式走 `theme.conventions.scrollbar_mode`：`Classic` 收缩内容盒预留带宽、条恒绘；`Overlay` 浮层、内容盒不变、指针进入即显、滚轮 / 程序化滚动后保持 1 秒再隐（显隐瞬时、无淡入淡出，便于基线逐像素判定；保持窗口由 `needs_gesture_tick_` 驱动，`LazyRow` 补该入口）。命中优先级：拖拽 / 轨道翻页只在条带内交自身、不下降给内容子树；其余区域照常命中内容。条带绘制经 `roles.scrollbar_thumb`（非文本档，对 `surface` ≥ 3:1）与 `roles.scrollbar_track`（纯装饰、登记为不适用、不标识状态）；绘制经 `draw_rounded_border` / 半透明 `fill_rect`，不出现数字色构造式（`check_no_theme_color_literals` 判零）。

**字号缩放的覆盖面（现状，如实登记）**：`AccessibilitySettings::font_scale` 只在唯一物化点折进令牌快照（口径见 [`07-environment-modifier.md`](07-environment-modifier.md#51-主题值对象与角色集) §5.1），控件侧不再有任何第二次末端乘法——原先那两处 `f.size_pt *= ...` 住在 `Text` 的绘制入口，是全库唯一的消费点。因此随缩放而动的是：`Text` 的 `font_size` 行（经字阶）、四枚读 `type_scale.body_medium` 的图表控件、八枚可配字号控件（`Button` / `TextInput` / `Chip` / `Dropdown` / `RadioGroup` / `SpinBox` / `SegmentedControl` / `TabBar`）的未表态 `font_size`、以及同倍增长的 `spacing` / `shapes` 两族。这八处此前是常量基线（`Button` / `TextInput` / `SegmentedControl` 各 14，`Chip` / `Dropdown` / `RadioGroup` / `SpinBox` / `TabBar` 各 13），现已全部改读 `type_scale.body_medium`：两枚表行控件（`Button` / `TextInput`）的派生档 provider 读 `inherit_theme(ctx).type_scale.body_medium.size_pt`、行带 `.shows("type_scale.body_medium")`、读件改带 `BuildContext`，六枚表外控件以 `std::optional<float>` 表态位承载（空即跟随字阶，`set_font_size()` 传非正值撤表态回落），未表态一律不写盘。逐档落点即 `body_medium` 的标定值（Material 14 / macOS 13 / Windows 10.5 / GNOME 11 / KDE 10）：三枚原 14 在 Material 档逐磅不变、五枚原 13 在 Material 档 +1pt（13→14）而在 macOS 档不变（13），其余档各随该档正文基准——故覆盖面相对接入前只增不减，观感变化集中在非 Material 档与 Material 档的那五枚。迁移未触发任何像素 golden 重拍：库内没有逐控件文本像素 golden，迁移后全量测试绿即其证（旧文「改的是全部相关像素 golden」是不成立的预判，就地纠正）。仍不随缩放而动的是控件内联的**装饰性字形字号**（如 `Chip` 角标计数 11pt、`SpinBox` 箭头字形 9pt，以及错误提示 / 菜单项 / Inspector 标签等固定字形）——它们是特定子元素的硬编码字形尺寸、不是可配 `font_size` 属性，属另一类面，不在本批八处之列、维持常量。显式设值一律压过主题，故缩放不二次作用于已 `set_font_size()` 的控件——这与「显式表态优先」是同一句话。

尚未接线的令牌如实登记在此：`controls.min_touch_target` **不**绑 `Button::min_width` / `min_height`（改绑会把既有全部像素 golden 一起移动，属未经请求的视觉变更）。`controls.scrollbar_thickness` 与焦点环两枚（`focus_ring_width` / `focus_ring_inset`）已接线（见上表与「滚动条几何、模式与交互」段），落点见 [`07-environment-modifier.md`](07-environment-modifier.md#51-主题值对象与角色集) §5.1 的消费面段。

### 4.2 状态反馈与禁用态

hover / 按下统一是**半透明状态层叠加**：基色先按显式表态值或主题角色绘制，再由绘制路径以源覆盖混合叠一层 `roles.hover` / `roles.pressed`（`Button` 走 `resolve_state_overlay`，`Checkbox` / `Slider` / `Switch` 在各自绘制钩子内同形叠层，`Chip` 在 `paint_background` 末尾叠层）；层色可经 `set_hover_color()` / `set_pressed_color()` 显式指定（`Button`），未表态即取角色，因而暗档自动翻面。淡色底与选区仍用 `Color::with_alpha(a)`。旧写法「按状态对基色乘性压暗」的 `Color::shaded(0.92F)` / `shaded(0.80F)` 一类交互态魔数在控件层已归零（`check_no_theme_color_literals` 判零），基色本身不随状态改写。按钮 / 输入 / 选择类控件（`Button` / `Checkbox` / `Switch` / `Slider` / `TextInput` / `Dropdown` / `RadioSpin` / `SegmentedControl`）提供 `set_enabled(bool)`：禁用态统一按主题中性档灰化绘制、**吞掉指针事件**（置 `e.handled = true` 不冒泡）且不改值。例外：`Chip` / `TabBar` / `ProgressIndicator` 无 `set_enabled` 方法，也无禁用态分支。

### 4.3 继承友好：protected 绘制分阶段钩子

`on_paint` 分解为若干 **protected 虚函数**，状态色由 `resolve_*` 钩子解析；成员一律 `protected`（非 private），子类可单点覆盖某个绘制阶段而无需重写整个 `on_paint`。

**显示串单一来源约束**：凡绘制钩子需要可本地化文本，一律由 `on_paint` 解析一次后按 const 引用传给钩子
（如 `Button::paint_label` 的 `display` 形参），钩子内部不得再自行解析；`accessibility_label()` 必须与绘制
所用的显示串**逐字相等**（复用同一份解析结果，不得各算一遍）。

| 控件 | 绘制钩子 |
|:---|:---|
| `Button` | `resolve_background` / `resolve_state_overlay` / `resolve_text_color` / `paint_background` / `paint_border` / `paint_label`（`resolve_state_overlay` 返回本帧要叠的半透明状态层，空即不叠；`paint_border` 收本帧生效色与线宽——`Outlined` 档的主题描边由 `on_paint` 解算一次后传入；`paint_label` 多收一个 `const std::string &display` 形参 = 本帧显示串，其首个 `Rect` 形参是标签盒：无图标槽时即按钮区域，有槽时为槽间剩余盒） |
| `Switch` | `paint_track` / `paint_thumb` |
| `Slider` | `paint_track` / `paint_active_track` / `paint_thumb`；几何 `track_rect` / `value_fraction` |
| `ProgressIndicator` | `paint_track` / `paint_fill` |
| `RadioGroup` | `paint_option` |
| `SpinBox` | `paint_box` / `paint_value` / `paint_arrows` |
| `Dropdown` | `paint_box` / `paint_item` |
| `TabBar` | `paint_tab` |
| `Chip` | `paint_background` / `paint_foreground`（勿覆写 `paint_content`：它是 `Widget` 绘制管线核心） |
| `SegmentedControl` | `paint_segment` |
| `Checkbox` | `resolve_palette`（状态色，含禁用灰化）/ `corner_radius` / `paint_checked_box` / `paint_check_mark` / `paint_idle_box`；`on_paint` 仅做编排，一般无需覆写 |

> 子类新增与基类虚函数**同名**的方法会静默 override 基类虚函数。新增方法前须确认基类中不存在同名虚函数。

### 4.4 尺寸、字号、圆角可配

原硬编码常量（行高、盒高、字号、圆角）升级为可序列化属性（如 `row_height` / `dot_size` / `box_height` / `item_height` / `tab_height` / `font_size` / `corner_radius` / `track_*` / `thickness`）。`corner_radius < 0` 统一表示「自动」（胶囊或比例圆角）。

影响几何的 setter 调 `mark_needs_layout()`，仅影响外观的调 `mark_needs_paint()`。

---

## 5 `au::ui` 工厂语法糖

Aurora 的「真值来源」仍是声明式 `Node` 树加 `XxxProps` 聚合属性。`aurora::ui`（别名 `au::ui`）是叠其上的**语法糖**：一组工厂函数把「构造 + 加父 + 返回强类型指针」三步合一，压缩 AI 生成代码的 token 与出错面。

它**不引入新控件类型**，底层仍是 `Text` / `Button` / `Column` 等，与控件清单完全一致。

已提供的便利构造器（对应控件已注册工厂，声明于 `ui/factories.h`；均接收父容器引用、就地追加并返回**强类型裸指针**，指针生命周期由父树持有）：

| 工厂 | 对应控件 |
|:---|:---|
| `detail::make_add<T>(parent, args...)` | 任意控件的通用模板底座：构造 `T` + 包 `Node` + 追加到父容器 |
| `ui::label(parent, text, TextProps = {})` | `Text`（`text` 覆盖 `props.content`） |
| `ui::button(parent, text, ButtonProps = {}, on_click = {})` | `Button`（`text` 覆盖 `props.label`，`on_click` 可选） |
| `ui::input(parent, value = "", TextInputProps = {})` | `TextInput`（`value` 为初始文本） |
| `ui::checkbox(parent, checked, on_changed = {})` | `Checkbox`（双模：`State<bool>` 模型或 `bool` 初值） |
| `ui::slider(parent, value, on_changed = {})` | `Slider`（双模：`State<double>` 模型或 `double` 初值） |
| `ui::vbox(parent, ColumnProps = {})` | `Column` |
| `ui::hbox(parent, RowProps = {})` | `Row` |
| `ui::stack(parent, align = Alignment::TopLeft)` | `Stack` |
| `ui::grid(parent, GridProps = {})` | `Grid` |
| `ui::scroll(parent, child, ScrollProps = {})` | `Scroll`（内容节点与属性块分参） |
| `ui::lazy_list(parent, count, builder, item_extent = 48.0F)` | `LazyList` |
| `ui::lazy_row(parent, count, builder, item_extent = 96.0F)` / `ui::lazy_row(parent, LazyRowProps)` | `LazyRow`（双重载） |
| `ui::bottom_nav_bar(parent, items, BottomNavBarProps = {})` | `BottomNavBar`（导航项与其余属性分参） |

---

## 6 需求规格

### 6.1 SPEC.FEAT.WIDGET.FLAT-COMPONENTS.001 扁平组合模型 + 共享所有权组件

**核心目标：** AI 易追踪逻辑。

```cpp
// ❌ 深层继承链（AI 难以追踪）：
// Widget → Container → InteractiveWidget → ButtonBase → ThemedButton → MaterialButton

// ✅ 组合模式（AI 容易理解）：
// au::Button = 内容(Text) + 背景(Modifier) + 点击行为(Modifier::clickable)
// 通过 Modifier 正交组合能力，而非继承
```

**关键约束：**

- 组件继承层级 ≤ 3 层（叶控件继承 `LeafWidget`，再由 `LeafWidget` 继承 `Widget`；多子容器继承 `Container`，单子容器继承 `SingleChild`）。
- 用组合替代继承；横切能力由 `Modifier` 正交组合表达（见 [`07-environment-modifier.md`](07-environment-modifier.md)）。
- 整棵 UI 树保存在一个 `Node` 中，`Node` 持有 `std::shared_ptr<Widget>`：拷贝即共享、移动即转移，整棵树可被复制 / 移动，析构由 `shared_ptr` 自动管理。
- **几何权威在 `Node`**：`Node` 持有 `Rect bounds_`（原点 + 尺寸），是布局与命中测试的**唯一几何来源**。布局阶段由父节点经 `child.set_bounds(box)` 写入，`Window::present_root` 把窗口矩形写入根 `Node`。`Widget` **不持有任何几何缓存**。
- 深层嵌套容易导致 AI 迷失，应把深树拆成命名子函数。

**输入坐标本地化**：由 `EventDispatcher` 在命中链冒泡时完成。命中链 `hit_test_chain` 返回 `std::vector<HitNode>`（`origin` 即该控件相对根的全局 origin），派发器对每个控件写入 `MouseEvent::local_position = position - origin`，控件在 `on_pointer_event` 中直接消费本地坐标。

**`HitNode` 生命周期契约**：节点同时持有裸指针 `ptr` 与弱引用 `guard`（构造时探测该控件是否由 `shared_ptr` 持有；栈 / 成员控件的 `weak_from_this()` 为空弱引用，回退为裸指针）。取用方式有二：

- `get()`：仅返回存活指针，**不带生命周期保证**，只可用于「不解引用」的用途（如比较是否同一控件）；
- `lock(out_keepalive)`：返回存活指针**并把强引用写入出参**，把控件生命周期延长至调用方作用域结束。

凡要**解引用**命中链节点（调用 `on_pointer_event` / `focusable()` 等）都必须用 `lock()`：派发回调（用户 `on_click`）可能销毁控件自身所在子树（如点击按钮触发 `push_replacement` 重建页面），而回调返回后基类 `Widget::on_pointer_event` 仍要写 `pressed_` 等成员，用裸指针即 use-after-free。

滚轮派发（`dispatch(Widget&, ScrollEvent&)`）、悬停 diff（`update_hover`）与悬停光标解析（`resolve_cursor`）三条链路径同样一律经 `lock()`：先按守卫判活、已回收节点整跳跳过，强引用持到该跳的通知 / 虚钩子调用结束。滚轮主路径不得读 `ptr` 绕过守卫；`get()` 只留在「是否同一控件」这类不解引用的比较里。

**验收标准：** 控件继承深度 ≤ 2；`Widget` 上不存在任何几何字段；命中链的解引用路径全部经 `lock()` 持有强引用。

### 6.2 SPEC.FEAT.TOOLING.UI-TO-CODE.001 可逆性：UI → 代码的参考还原（控件侧）

**核心目标：** AI 可分析现有界面并重构。定位是「结构化往返」而非「完全可逆」。

- 序列化格式（JSON）是 **canonical form**，不含代码风格信息；风格由调用方通过 `CodeStyle` 选择。
- 部分控件的序列化 `type` 名与 C++ 类名不同（`Image` → `ImageView` / `ImageViewProps`）。
- 字重属性在 `to_code` 中发射 `set_font_weight(au::FontWeight::<枚举项>)`（如 `Bold` / `Normal`），不发射裸整数 `set_font_weight(700)`；数值 JSON 快照经 `json_to_font_weight` 同口径规范化，非九档值回落 `Normal`。

> 工具链侧入口（`to_code`、MCP 工具、CLI 子命令、Inspector 导出）见 [`08-tooling.md`](08-tooling.md)。


### 6.3 三条几何读数：绘制盒 / 窗口盒 / 命中链 origin

控件的几何在本仓有**三条互不相同**的读数。它们曾经被混称为「绝对（窗口逻辑 dp）盒」，本节把各自口径定死。

| 读数 | 入口 | 坐标系 | 写入时机 |
|:---|:---|:---|:---|
| 绘制盒 | `paint_bounds()`（`focus_bounds_` / `dirty_bounds()` 同源） | **随祖先缓冲录制方式而变**：`Scroll` 内容后代为**缓冲坐标**（原点含 `-buffer_origin_y_`）；其它离屏合成控件（`Popup` 按 `anchor_`、非恒等 matrix）同理 | 绘制期写入，**有缓存缺口**（DL 缓存命中的帧上 `Widget::paint` 提前返回而不刷新） |
| 窗口盒 | `window_bounds() -> std::optional<Rect>` | **恒为窗口逻辑 dp**，与 `MouseEvent::position` 同空间 | 查询时沿 `layout_parent()` 现算，**不依赖是否绘制过** |
| 命中链 origin | `HitNode::origin`（`hit_test_chain` 返回） | 派发期逐层下传的累计原点，**含 Modifier 内容平移**；滚动容器内已扣 `offset_y_`，与窗口盒同空间（见 [`05-event-navigation.md`](05-event-navigation.md#323-命中链的坐标模型origin-与绘制仿射同源) §3.2.3） | 派发期 |

**`paint_bounds()` 的注释已随实修改口**：它不再声称「绝对（窗口逻辑 dp）盒」，改为「最近一次 paint **实际收到**的盒」，并在公共头（`widget.h`）写明离屏缓冲内后代为缓冲坐标这一限制、指向 `window_bounds()` 作为窗口绝对盒的入口。

**窗口盒的语义与算法**：`Widget::window_bounds()` 是公共面上「控件 → 窗口绝对盒」的唯一入口，语义为「控件自身盒在窗口客户区坐标系里的位置」。实现沿 `layout_parent()` 链自叶向根累加，递推式与 `Container::on_paint` 的下降式逐字同构：

```
子的窗口布局原点 = 父的窗口布局原点 + 父 Modifier 的内容平移 + 子在父内容区内的盒原点 + 父的滚动修正
```

- **内容平移**取 `Modifier::TransformInfo::translation`，与 `render_into` / `hit_test_chain` 共用同一份产物（见 [`05-event-navigation.md`](05-event-navigation.md#323-命中链的坐标模型origin-与绘制仿射同源) §3.2.3 的「origin 与绘制仿射同源」不变量）。**不得在查询侧另写一份「加不加 padding」的算式**——只补 `Padding` 等于把该历史病灶换个名字留下。
- **滚动修正**由虚函数 `Widget::scroll_content_offset` 承载，缺省为零。它是 `Scroll` 唯一非零的覆写者：`Scroll` 的内容子树几何写在**内容坐标**（不含滚动偏移），故按 `-offset_y_` 折算。`LazyList` / `LazyRow` / `GridView` 的偏移已参与子布局（子 bounds 直接是视口坐标），保持缺省零值。`buffer_origin_y_` **不参与**折算——它是缓冲录制锚点，只影响绘制盒那条读数，扣它会二次偏移。
- 该修正钩子的存在使「哪类宿主提供偏移修正」成为**容器自己的显式声明**，而不是基类按类型猜测。
- **坐标系重映射**由另一个虚函数 `Widget::child_content_origin` 承载，缺省为 `std::nullopt`（不重映射）。它与上面那个滚动修正**语义相反、不可互相代偿**：滚动修正是**加性**的（基准仍是父链递推结果，只从中扣掉一个滚动量）；重映射是**替换性**的——宿主把整棵子树摆在另一个**绝对**基准上，累计量须以它替换，且其上祖先链一律不再参与。

  唯一非空覆写者是 `Popup`：`anchor_` 是**全局**坐标，`Popup::on_paint`（`content_box{origin = anchor_}`）与 `Popup::on_hit_test_chain`（`content_box.contains(global)`）两条路径全程**不参与 `Popup` 自身在树中的位置**——叠加而非替换会读成「`Popup` 的树上位置 + `anchor_`」，与派发链分叉一个宿主偏移量。关闭态与无子节点时返回 `std::nullopt`（内容未被布局、`content_size_` 为零盒，基准没有被重映射）。覆写体必须与本控件 `on_paint` / `on_hit_test_chain` 下传给子树的盒**同源**：返回的坐标就是那两条路径实际使用的子树基准原点，另算一份必然分叉。

**返回空值的口径（不留未定义）**：`show == false`、从未布局过（`size()` 为零盒）、或不在任何已布局的树内（`layout_parent()` 为空且自身非根）时返回 `std::nullopt`。取空值而非零盒，是为了让调用方能区分「查不到有效窗口盒」与「盒恰好在窗口原点」——否则空盒会被「非空即采用」的几何判据（如 `a11y_tree.h` 的绘制盒回退）当成有效几何。

**代价与使用边界**：每层除重算该层 Modifier 变换外，还要在父侧子表里定位本控件——兄弟定位先走「下标 + 地址比对」的可校验缓存（`sibling_index_hint_`），命中为 O(1)、失配（首次查询，或父容器增删兄弟导致位移）才退回线性扫描并回写，故稳态代价为 O(树深)。本入口面向平台桥 / 无障碍 / 调试观测这类**低频事后查询**，**不得引入每帧绘制路径**。它不缓存任何几何结果（缓存里只有一个兄弟下标），与「`Widget` 上不存在任何几何字段」这一既有约定一致（见本节上文「几何权威在 `Node`」与 §6.1 验收标准中「`Widget` 上不存在任何几何字段」）。两个修正钩子同样只在这条查询路径上被问，不进绘制。

**验收**：`utest_scroll` 四条——滚后非零偏移下窗口盒逐位等于独立复算的真窗口位；未滚动 / 不在滚动容器内两种形态容差 0 逐位相等；Modifier 内容平移计入窗口盒；负守卫（`show == false` 与未布局）返回 `nullopt`。变异自证：把 `scroll_content_offset` 改成零 ⇒ 前两条转红；漏加 Modifier 平移 ⇒ 平移那条转红；负守卫改成返回零盒 ⇒ 负守卫那条转红。

`utest_overlay_host` 四条（`Popup` 侧的坐标系重映射）——**Popup 内容**与**未挂 Popup 的普通子树**两形态，窗口盒均须与**命中链密集探针实测的可达框**相符（基准取自真实命中链：既不用 `window_bounds()` 自身输出，也不用 `HitNode.origin`——后者在滚动容器内本身不是窗口坐标）；`Popup` 绘制与命中的既有语义（`content_bounds()` 原点、盒内命中 / 盒外不命中、关闭态不命中且基准不被替换）逐位不变；按窗口盒读数取点派发必须落到内容控件、且 `local_position` 等于该点在盒内的偏移。

变异自证（`Popup` 四条）：抽掉 `Popup::child_content_origin` 覆写 ⇒ Popup 形态那条与端到端那条转红，**普通子树那条与绘制命中基线那条保持绿**（证明修复只动事后查询路径）；把重映射改成**加性**（叠加且不终止上溯）⇒ Popup 形态那条转红，且其中「反向钉住不是叠加值」的断言同时转红；关闭态也返回 `anchor_`（去掉负守卫）⇒ 绘制命中基线那条的关闭态负守卫转红。

### 6.4 SPEC.FEAT.RENDER.MATERIAL-EFFECTS.001 材质效果节点：绘制管线归属与命中不变

**核心目标：** 效果修饰节点进入修饰链后不改变布局语义与命中语义，绘制归属唯一。

**绘制管线归属：** `BackdropFilterNode` / `RefractionNode` / `ColorMatrixNode` / `NoiseNode` / `ShadowSpecNode` / `BorderGradientNode` 均为 `Paint` 切片（`kind() == Kind::Paint`），不参与测量、不新增子节点，因此不触碰布局父链与 `child_nodes()` 的引用返回契约。`Widget::paint` 的三段式分派中（见 [`07-environment-modifier.md`](07-environment-modifier.md#74-三段式修饰绘制) §7.4）：背景滤镜 / 折影随外阴影归入「内容前」段（须在圆角裁剪之前，避免外扩羽化被切；`ShadowSpec::inner == true` 时归入内容后段）；颜色矩阵 / 噪声 / 渐变描边 / 内阴影归入「内容后」段。工厂入口：`Modifier::backdrop_filter(BackdropFilterSpec)` / `refraction(RefractionSpec)` / `color_matrix(ColorMatrix, strength)` / `noise(NoiseSpec)` / `shadow(ShadowSpec)` / `inner_shadow(ShadowSpec)` / `border(BorderSpec)`（均为既有同名工厂的 spec 重载或新增）。

**命中仍按布局盒：** 效果参数不参与命中——`hit_test` 判定仍为布局盒 + `on_hit_test` 扩展点。背景模糊 / 折射只改变「背后已绘像素的观感」，不改自身盒；渐变描边宽度不外扩命中面（与既有单色边框口径一致）。

**命令流归属：** 各效果节点绘制时经对应 `Painter` 原语进入 `DisplayList`（`PaintKind` 11–16 ↔ `CmdKind` 效果命令族），录制与直绘两条路径同源；像素级口径与降级见 [`03-layout-render.md`](03-layout-render.md#11-效果命令与参数契约specfeatrendermaterial-effects001) §11。

**验收：** `utest_render_effects` 钉工厂 `PaintKind` 映射、内阴影标志强制与恒等颜色矩阵逐位不变；`utest_modifier_base` 钉 `PaintKind` 0–16 数值稳定；既有命中 / 布局用例（`utest_modifier` / `utest_modifier_paint` / `utest_modifier_transform`）逐位不变。
