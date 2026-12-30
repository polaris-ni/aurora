#include "aurora/widget/serialization.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <map>
#include <memory>
#include <string_view>
#include <tuple>

#include "aurora/app/perf_overlay.h"
#include "aurora/core/diagnostics.h"
#include "aurora/core/enum_traits.h"
#include "aurora/core/platform.h"  // NOLINT
#include "aurora/media/video_controls.h"
#include "aurora/media/video_player.h"
#include "aurora/navigation/hero.h"
#include "aurora/webview/web_view.h"
#include "aurora/widget/bar_chart.h"
#include "aurora/widget/bottom_nav_bar.h"
#include "aurora/widget/breakpoint_builder.h"
#include "aurora/widget/checkbox.h"
#include "aurora/widget/chip.h"
#include "aurora/widget/containers.h"
#include "aurora/widget/data_widgets.h"
#include "aurora/widget/dismissible.h"
#include "aurora/widget/divider.h"
#include "aurora/widget/drawer.h"
#include "aurora/widget/dropdown.h"
#include "aurora/widget/expansion_panel.h"
#include "aurora/widget/form.h"
#include "aurora/widget/grid.h"
#include "aurora/widget/grid_view.h"
#include "aurora/widget/icon_widget.h"
#include "aurora/widget/image_widget.h"
#include "aurora/widget/lazy_list.h"
#include "aurora/widget/lazy_row.h"
#include "aurora/widget/line_chart.h"
#include "aurora/widget/list_tile.h"
#include "aurora/widget/menu_bar.h"
#include "aurora/widget/nav_item.h"
#include "aurora/widget/pickers.h"
#include "aurora/widget/pie_chart.h"
#include "aurora/widget/placeholder.h"
#include "aurora/widget/popup.h"
#include "aurora/widget/progress.h"
#include "aurora/widget/provider.h"
#include "aurora/widget/pull_to_refresh.h"
#include "aurora/widget/radio_spin.h"
#include "aurora/widget/rich_text.h"
#include "aurora/widget/rich_text_edit.h"
#include "aurora/widget/scatter_chart.h"
#include "aurora/widget/scroll.h"
#include "aurora/widget/segmented_control.h"
#include "aurora/widget/show.h"
#include "aurora/widget/skeleton.h"
#include "aurora/widget/slider.h"
#include "aurora/widget/spacer.h"
#include "aurora/widget/sparkline.h"
#include "aurora/widget/splitter.h"
#include "aurora/widget/stack.h"
#include "aurora/widget/stepper.h"
#include "aurora/widget/sticky_header.h"
#include "aurora/widget/switch.h"
#include "aurora/widget/tab_bar.h"
#include "aurora/widget/text_input.h"
#include "aurora/widget/timer.h"
#include "aurora/widget/title_bar.h"
#include "aurora/widget/toast.h"
#include "aurora/widget/toolbar.h"
#include "aurora/widget/yaml.h"

namespace aurora {
namespace serialization {

// NOLINTBEGIN(cppcoreguidelines-pro-bounds-avoid-unchecked-container-access)

auto WidgetRegistry::make(const std::string &type, const Json &props) const -> Result<std::shared_ptr<Widget>> {
    auto it = factories_.find(type);
    if (it == factories_.end()) {
        return make_error_raw(ErrorCode::WidgetUnknownType, "serialization: unregistered widget type '" + type +
                                                                "' (please first use "
                                                                "registerFactory to register)");
    }
    auto w = it->second(props);
    if (!w) {
        return w;
    }
    // 构建期约束校验：控件可在 validate_props() 中报告非法内部属性状态；
    // 失败以 degraded 上报（严格模式下由 Diagnostics 升级为硬失败，debug 下 AURORA_ASSERT 触发）。
    if (auto vr = w.value()->validate_props(); !vr) {
        Diagnostics::degraded("Property validation failed: " + vr.error().message,
                              {.where = type, .code = vr.error().code()});
    }
    return w;
}

auto WidgetRegistry::list_types() const -> std::vector<std::string> {
    std::vector<std::string> out;
    out.reserve(factories_.size());
    for (const auto &kv : factories_ | std::views::keys) {
        out.push_back(kv);
    }
    return out;
}

auto to_json(const Widget &w) -> Json {
    Json j = Json::object();

    j.set("type", w.type_name());

    Json props = Json::object();
    w.serialize_props(props);
    j.set("props", props);

    Json children = Json::array();
    w.for_each_child([&](const Widget &c) -> void { children.push_back(to_json(c)); });
    if (!children.empty()) {
        j.set("children", children);
    }
    return j;
}

namespace {

/// @brief 注册「默认构造 + 反序列化属性」的控件工厂（库控件最常见形态）。
/// 构造参数打包为 tuple 按值捕获，调用时经 std::apply 展开给 std::make_shared（C++20 兼容）。
template <class T, class... CtorArgs>
auto reg_default(const char *name, CtorArgs... ctor_args) -> void {
    auto captured = std::make_tuple(std::move(ctor_args)...);
    WidgetRegistry::instance().register_factory(
        name, [captured = std::move(captured)](const Json &props) -> Result<std::shared_ptr<Widget>> {
            auto w = std::apply(
                []<class... Args>(Args &&...a) -> std::shared_ptr<T> {  // NOLINT
                    return std::make_shared<T>(std::forward<Args>(a)...);
                },
                captured);
            w->deserialize_props(props);
            return std::static_pointer_cast<Widget>(w);
        });
}

/// @brief 注册「默认构造、无属性反序列化」的控件工厂（Provider 系、运行时态控件等）。
template <class T, class... CtorArgs>
auto reg_no_props(const char *name, CtorArgs... ctor_args) -> void {
    auto captured = std::make_tuple(std::move(ctor_args)...);
    WidgetRegistry::instance().register_factory(
        // 误报：转入 std::function 的 lambda
        // 被本检查一律判为「不应抛出」（operator() 非 noexcept，static_assert 已证）
        // NOLINTNEXTLINE(bugprone-exception-escape)
        name, [captured = std::move(captured)](const Json & /*props*/) -> Result<std::shared_ptr<Widget>> {
            auto w = std::apply(
                []<class... Args>(Args &&...a) -> std::shared_ptr<T> {  // NOLINT
                    return std::make_shared<T>(std::forward<Args>(a)...);
                },
                captured);
            return std::static_pointer_cast<Widget>(w);
        });
}

/// @brief 注册「每次调用都需新建构造参数」的控件工厂。
///
/// `reg_default` 把构造参数在**注册时**求值一次并按值捕获，这对标量/空容器无碍，但若某个
/// 参数本身是 `shared_ptr` 持有的控件（如 `Show` 的占位子节点），所有反序列化出来的实例
/// 会共用同一个子控件对象。此重载改为每次调用工厂时执行 `make`，恢复「一实例一子树」。
template <class Make>
auto reg_fresh(const char *name, Make make) -> void {
    WidgetRegistry::instance().register_factory(
        name, [make = std::move(make)](const Json &props) -> Result<std::shared_ptr<Widget>> {
            auto w = make();
            w->deserialize_props(props);
            return std::static_pointer_cast<Widget>(w);
        });
}

/// @brief 注册「已知类型但不可从静态 JSON 重建」的控件工厂，给出友好错误。
auto reg_error(const char *name, ErrorCode code, std::string msg) -> void {
    WidgetRegistry::instance().register_factory(
        name, [code, msg = std::move(msg)](const Json & /*props*/) -> Result<std::shared_ptr<Widget>> {
            return make_error_raw(code, msg);
        });
}

}  // namespace

namespace {

/// @brief 实际填充注册表；只经 `register_core_widgets` 的首次调用执行一次。
auto register_core_widgets_impl() -> void {
    // ---- 默认构造 + 属性反序列化（绝大多数库控件）----
    reg_default<Text>("Text");
    // TextInput 的标量属性（占位符、字号、配色、`value` 等）全部可 JSON 往返；焦点、选区、
    // IME 组合串属运行态，本就不在序列化面内，故无需像 Provider 系那样整类丢弃属性。
    reg_default<TextInput>("TextInput");
    reg_default<Button>("Button");
    reg_default<Column>("Column");
    reg_default<Row>("Row");
    reg_default<ImageView>("Image", Image{});
    // 媒体子系统：VideoPlayer 默认含 VideoControls 叠层；后者控制器由父播放器注入，
    // 独立反序列化时传 nullptr（控件内部已做空指针保护）。
    reg_default<VideoPlayer>("VideoPlayer");
    reg_default<VideoControls>("VideoControls", nullptr);
    // WebView 承载外部 Web 内容：默认构造后经 deserialize_props 回填 url / mode 等。
    reg_default<webview::WebView>("WebView");
    reg_default<Stack>("Stack", std::vector<Node>{});
    reg_default<Spacer>("Spacer");
    // 占位子节点须每次新建：若在注册时构造一次，所有 Show 实例会共用同一个 Spacer。
    reg_fresh("Show", []() -> std::shared_ptr<Show> {
        return std::make_shared<Show>(false, Node{std::make_shared<Spacer>(false)});
    });
    // 降级视觉占位控件（需求 SPEC.QUALITY.CORE.MEMORY-SAFETY.001）：可安全从静态 JSON
    // 重建，便于在错误/缺失处渲染占位盒。
    reg_default<Placeholder>("Placeholder");
    reg_default<RichText>("RichText");
    reg_default<Grid>("Grid");
    reg_default<Scroll>("Scroll");
    // 交互原语：属性完整可序列化，默认可构造后回填属性即可重建。
    reg_default<Checkbox>("Checkbox");
    reg_default<Switch>("Switch");
    reg_default<Slider>("Slider");
    reg_default<ProgressIndicator>("ProgressIndicator");
    reg_default<Divider>("Divider");
    // 图标体系：库只提供机制，字体 / SVG 资产由应用提供，不内置图标集。
    reg_default<Icon>("Icon");
    reg_default<IconButton>("IconButton");
    reg_default<Hero>("Hero", "", Node{});
    reg_default<Popup>("Popup");
    reg_default<OverlayHost>("OverlayHost");
    reg_default<TabBar>("TabBar");
    reg_default<Splitter>("Splitter");
    reg_default<MenuBar>("MenuBar");
    reg_default<ToolBar>("ToolBar");
    reg_default<StatusBar>("StatusBar");
    reg_default<TitleBar>("TitleBar");
    reg_default<Form>("Form");
    reg_default<FormField>("FormField");
    reg_default<ToastHost>("ToastHost");
    reg_default<Dropdown>("Dropdown");
    reg_default<ExpansionPanel>("ExpansionPanel");
    reg_default<RadioGroup>("RadioGroup");
    reg_default<SpinBox>("SpinBox");
    reg_default<Drawer>("Drawer");
    reg_default<ProgressDialog>("ProgressDialog");
    reg_default<PageView>("PageView");
    reg_default<DatePicker>("DatePicker");
    reg_default<TimePicker>("TimePicker");
    reg_default<ColorPicker>("ColorPicker");
    reg_default<DataTable>("DataTable");
    reg_default<TreeView>("TreeView");
    reg_default<ListView>("ListView");
    reg_default<PerfOverlay>("PerfOverlay");
    reg_default<RichTextEdit>("RichTextEdit");
    reg_default<Chip>("Chip");
    reg_default<Badge>("Badge");
    reg_default<SegmentedControl>("SegmentedControl");
    reg_default<Stepper>("Stepper");
    reg_default<ListTile>("ListTile");
    reg_default<NavItem>("NavItem");
    // 图表控件族：属性完整可序列化（含 series 对象数组），默认构造后回填属性即可重建。
    reg_default<BarChart>("BarChart");
    reg_default<LineChart>("LineChart");
    reg_default<PieChart>("PieChart");
    reg_default<ScatterChart>("ScatterChart");
    reg_default<Sparkline>("Sparkline");
    // 骨架屏：属性完整可序列化（尺寸/颜色/周期），可从静态 JSON 完整重建。
    reg_default<Skeleton>("Skeleton");

    // 持运行时 `ItemBuilder` 的虚拟化控件：注册用**占位构造参数**（builder=nullptr）+ 回填标量属性，
    // 重建出「几何/滚动状态齐备、条目待宿主挂 builder」的实例。
    // ⚠️ 这里不能用 `reg_default<T>(name)`（零参）：`LazyList` / `LazyRow` 的默认构造不设
    //    `relayout_boundary`，而虚拟化容器的视口尺寸由父约束决定、不依赖子节点——缺了它重建出的
    //    列表会在父重算链上表现不同（带参构造才做这一步）。`GridView` 的默认构造委托带参构造，
    //    故可零参注册，此处仍统一写占位参数以免误读。
    reg_default<LazyList>("LazyList", 0, nullptr);
    reg_default<LazyRow>("LazyRow", 0, nullptr);
    reg_default<GridView>("GridView", 0, 1, nullptr, 96.0F);
    // BottomNavBar 的图标绘制器与 `on_select` 回调属运行时接线；标量属性可回填。
    reg_default<BottomNavBar>("BottomNavBar");

    // ---- 默认构造、无属性反序列化（Provider 系 / 运行时态控件）----
    // Provider 系：值（T）不参与序列化，构造占位后由 from_json 的 adopt_children 挂入真实子节点。
    reg_no_props<Provider<Theme>>("ThemeProvider", Theme{}, Node{});
    reg_no_props<Provider<Locale>>("LocaleProvider", Locale{}, Node{});
    reg_no_props<Provider<MediaQuery>>("MediaQueryProvider", MediaQuery{}, Node{});
    // Timer 持运行时回调（TickBuilder），与 Repeater/Canvas 同理不可从静态 JSON 重建；
    // 但注册为已知类型以便 API 描述（gen_api_tools）收录其自描述元数据。
    reg_no_props<Timer>("Timer", std::chrono::seconds(1), [](const ReadOnlyState<int> &) -> Node { return Node{}; });
    // BreakpointBuilder持运行时 builder 回调，注册供 API 描述收录。
    reg_no_props<BreakpointBuilder>("BreakpointBuilder");
    // Dismissible 持运行时手势 State 与消除回调，注册供 API 描述收录
    // （from_json 重建出默认行程的空占位，手势进度与回调不随序列化还原）。
    reg_no_props<Dismissible>("Dismissible", Node{}, DragAxis::Horizontal, SpringDescription{});
    // PullToRefresh：threshold/max_pull 走属性反序列化；on_refresh 回调属运行时接线，重建后须重挂。
    reg_default<PullToRefresh>("PullToRefresh");
    // StickyHeader：无自有属性，单子包装器（子节点经通用 children 路径还原）。
    reg_default<StickyHeader>("StickyHeader");

    // ---- 已知类型但不可从静态 JSON 重建：给出友好错误（避免被当作未知类型静默失败）----
    // Canvas / Repeater 持运行时回调/State，无法从静态 JSON 重建：注册为已知类型。
    reg_error("Canvas", ErrorCode::GeneralNotSupported,
              "Canvas draw callback is not serializable, cannot rebuild from JSON");
    reg_error("Repeater", ErrorCode::GeneralNotSupported,
              "Repeater data source is a runtime State, cannot rebuild from JSON");
    reg_error("ReorderableList", ErrorCode::GeneralNotSupported,
              "ReorderableList data source is a runtime State, cannot rebuild from JSON");
    // 兜底：其它未知 T 的 Provider 给出友好错误。
    reg_error("Provider", ErrorCode::GeneralNotSupported,
              "Provider<T> has no named factory registered for T, cannot rebuild from JSON "
              "(register a factory for the concrete type, e.g. ThemeProvider)");
}

}  // namespace

auto register_core_widgets() -> void {
    // 各公开入口（from_json / describe / search / list）都先调本函数；每次重放近百个工厂会重复
    // 构造 std::function 与被捕获的构造参数。注册表没有清空入口，首建后的重复注册只是同名覆盖
    // 同实现，故用函数内静态哨兵只走一次；魔法静态保证首个调用线程完成注册后才放行其它线程。
    static const bool REGISTERED = []() -> bool {
        register_core_widgets_impl();
        return true;
    }();
    (void)REGISTERED;
}

namespace {

/// @brief `from_json` 的递归实现，带深度上限。
///
/// JSON 可能来自不可信来源（CLI 载入的 tree.json、MCP/JSON-RPC 线协议的 `args["tree"]`），
/// 而 nlohmann 的解析器与析构器都是迭代式的，故一份十万层嵌套的
/// `{"type":"Column","children":[…]}` 能顺利解析，只在此处递归时耗尽调用栈。
/// 上限与 `validate_ui` / `Repeater` 一致取 `AURORA_DEFAULT_MAX_WIDGET_DEPTH`。
auto from_json_impl(const Json &j, std::size_t depth) -> Result<std::shared_ptr<Widget>> {
    if (depth > AURORA_DEFAULT_MAX_WIDGET_DEPTH) {
        return make_error_raw(ErrorCode::WidgetDepthExceeded,
                              "serialization: widget tree nesting depth exceeds limit (" +
                                  std::to_string(AURORA_DEFAULT_MAX_WIDGET_DEPTH) + ")");
    }
    const auto *t = j.at("type");
    if (!j.is_object() || t == nullptr || !t->is_string()) {
        return make_error_raw(ErrorCode::IOParseFailed,
                              "serialization: node JSON must be an object with a string 'type' field");
    }
    const auto type = t->as_or<std::string>("");
    const Json *pp = j.at("props");
    // 属性只读地转交工厂，按引用取用即可；缺失时共享进程级空对象，避免每节点深拷贝一份 props。
    static const Json EMPTY_PROPS = Json::object();
    const Json &props = pp != nullptr ? *pp : EMPTY_PROPS;

    auto wres = WidgetRegistry::instance().make(type, props);
    if (!wres) {
        return wres;
    }
    std::shared_ptr<Widget> w = std::move(wres.value());

    if (const auto *c = j.at("children"); c != nullptr && c->is_array()) {
        std::vector<Node> kids;
        for (const auto &cj : *c) {
            auto cres = from_json_impl(cj, depth + 1);
            if (!cres) {
                return cres;
            }
            kids.emplace_back(std::move(cres.value()));
        }
        w->adopt_children(std::move(kids));
    }
    return w;
}

}  // namespace

auto from_json(const Json &j) -> Result<std::shared_ptr<Widget>> {
    register_core_widgets();
    return from_json_impl(j, 0);
}

namespace {

// 对象差异：新增键 add、消失键 remove、共同键递归。
//
// 两处成本控制都在本层：① 路径串用同一块缓冲 `assign(path) + append` 复用容量，而不是每键
// 拼一次 `path + "/" + key` 的临时串；② 共同键先判子树相等再拼路径（相等子树不产出补丁，
// 拼接与随后的递归判等都省掉）。`find` 只查一次——原先 `contains` + `at` 是两次线性扫描。
auto diff_objects(const Json &a, const Json &b, const std::string &path, std::vector<JsonPatchOp> &out) -> void {
    std::string child;
    for (const auto &e : b.entries()) {
        if (a.find(e.key) == nullptr) {
            child.assign(path).append(1, '/').append(e.key);
            out.push_back(JsonPatchOp{.op = "add", .path = child, .value = e.value});
        }
    }
    for (const auto &e : a.entries()) {
        if (b.find(e.key) == nullptr) {
            child.assign(path).append(1, '/').append(e.key);
            out.push_back(JsonPatchOp{.op = "remove", .path = child, .value = Json{}});
        }
    }
    for (const auto &e : b.entries()) {
        const Json *sub = a.find(e.key);
        if (sub != nullptr && *sub != e.value) {
            child.assign(path).append(1, '/').append(e.key);
            diff_into(*sub, e.value, child, out);
        }
    }
}

// 数组差异：按索引对齐，越界侧 add/remove，其余递归。
//
// 两处成本控制与 `diff_objects` 同形：① 下标路径复用同一块缓冲 `assign(path) + append`，
// 不再为每个元素拼一次 `path + "/" + to_string(i)` 的临时串；② 两侧都存在时先判子树相等，
// 相等元素不拼路径、不递归。路径文本与补丁顺序不变。
auto diff_arrays(const Json &a, const Json &b, const std::string &path, std::vector<JsonPatchOp> &out) -> void {
    std::string child;
    const std::size_t n = std::max(a.size(), b.size());
    for (std::size_t i = 0; i < n; ++i) {
        child.assign(path).append(1, '/').append(std::to_string(i));
        if (i >= a.size()) {
            out.push_back(JsonPatchOp{.op = "add", .path = child, .value = *b.at(i)});
        } else if (i >= b.size()) {
            out.push_back(JsonPatchOp{.op = "remove", .path = child, .value = Json{}});
        } else if (*a.at(i) != *b.at(i)) {
            diff_into(*a.at(i), *b.at(i), child, out);
        }
    }
}

}  // namespace

auto diff_into(const Json &a, const Json &b, const std::string &path, std::vector<JsonPatchOp> &out) -> void {
    if (a == b) {
        return;
    }
    if (a.is_object() && b.is_object()) {
        diff_objects(a, b, path, out);
    } else if (a.is_array() && b.is_array()) {
        diff_arrays(a, b, path, out);
    } else {
        out.push_back(JsonPatchOp{.op = "replace", .path = path, .value = b});
    }
}

auto diff(const Json &a, const Json &b) -> std::vector<JsonPatchOp> {
    std::vector<JsonPatchOp> out;
    diff_into(a, b, "", out);
    return out;
}

auto apply_patch(Json &target, const std::vector<JsonPatchOp> &patch) -> void {
    for (const auto &op : patch) {
        if (op.op == "remove") {
            // 路径不存在不是错误（幂等），直接忽略结果。
            (void)erase_pointer(target, op.path);
        } else {
            auto slot = resolve_for_write(target, op.path);
            if (slot) {
                *slot.value() = op.value;  // replace / add
            }
        }
    }
}

namespace {

auto is_container_type(const std::string &t) -> bool {
    return t == "Column" || t == "Row" || t == "Stack" || t == "Grid" || t == "Scroll" || t == "PullToRefresh" ||
           t == "StickyHeader";
}

/// @brief 布局公共属性的语义类型：仅补录 `serialize_props` 写出而 `describe()` 未收录的键。
///
/// 十个已知键取控件侧**真实成员类型**——`Widget::width_` / `height_` 是 `Length`、`show` 是
/// `State<bool>`、基类 `overflow_` 序列化为字符串、滚动 `offset` 是 float、清单字段是
/// `std::vector<std::string>`——与 `PropDescriptor::type` 同一词汇表，消费者无需再学一套表示。
/// 未知键（未来新增的序列化键）按取值 JSON 类型派生、容器类归 `"Json"`，保证新键不会
/// **静默掉出** schema（宁可给个保守类型，也不要让属性对 AI 隐身）。
/// @param key 快照属性键名。
/// @param value 该键在 `serialize_props` 输出里的取值（仅未知键派生时读取）。
/// @return 语义类型名；永不为空。
[[nodiscard]] auto layout_prop_type(std::string_view key, const Json &value) -> std::string {
    static constexpr std::array<std::pair<std::string_view, std::string_view>, 10> SEMANTIC_TYPES = {
        std::pair{"width", "Length"},
        std::pair{"height", "Length"},
        std::pair{"show", "bool"},
        std::pair{"overflow", "OverflowStrategy"},
        std::pair{"offset", "float"},
        std::pair{"menu_titles", "std::vector<std::string>"},
        std::pair{"segments", "std::vector<std::string>"},
        std::pair{"tab_labels", "std::vector<std::string>"},
        std::pair{"snap_action_count", "int"},
        std::pair{"visible_count", "int"},
    };
    for (const auto &[known, type] : SEMANTIC_TYPES) {
        if (key == known) {
            return std::string{type};
        }
    }
    if (value.is_bool()) {
        return "bool";
    }
    if (value.is_int() || value.is_uint()) {
        return "int";
    }
    if (value.is_double() || value.is_raw_number()) {
        return "float";
    }
    if (value.is_string()) {
        return "string";
    }
    return "Json";  // array / object / null：不猜元素类型，按不透明 JSON 收录
}

}  // namespace

/// @brief 组件自描述 schema（`describe_component` / `list_all_schemas` / `aurora_api.json` 的数据源）。
///
/// 属性面是**单一权威表** `props`（数组，非对象：代码生成依赖 `*Props` 声明序，对象键序不可依赖）：
/// 先按 `describe()` 的 `properties` 声明序输出描述符条目，再把 `serialize_props` 写出而描述符
/// 未收录的布局公共条目按序列化序追加——两源取并集，同一批属性在 schema 里只存这一份。
/// `default` 一律为 `serialize_props` 的
/// **原生 JSON 值**（修复回填与 prompt 投影的可信源）；描述符里 C++ 风格的显示串（`auto` /
/// `theme.primary` / `{8,8,8,8}`…）只在无原生值可依时以 `default_expr` 落盘。
namespace {

// 缓存访问器：函数内 static 保持惰性构造（文件级对象会触发静态初始化检查），单线程 UI 路径。
// 提升出函数体的必要性——头文件内联的 `register_factory` 无法跨 TU 访问其他函数体内的 static。
// 缓存持有共享只读视图：命中查询只做一次引用计数递增，不再深拷贝整份 schema。
auto component_schema_cache() -> std::map<std::string, std::shared_ptr<const Json>> & {
    // NOLINTNEXTLINE(bugprone-dynamic-static-initializers)
    static std::map<std::string, std::shared_ptr<const Json>> cache;
    return cache;
}

}  // namespace

auto invalidate_component_schema(const std::string &name) -> void { component_schema_cache().erase(name); }

namespace {

/// @brief 构建单个组件的 schema（不含缓存判定）。
/// @param name 组件类型名。
/// @param registered 回填是否命中已注册工厂。
/// @return 新建的 schema JSON。
auto build_component_schema(const std::string &name, bool &registered) -> Json {
    Json w = Json::object();
    w.set("type", name);
    // 稀疏布尔：恒 false 与恒同值的键不再逐控件输出（读取侧 as_or 默认 false 语义不变）。
    if (is_container_type(name)) {
        w.set("container", Json{true});
    }
    if (name == "Button") {
        w.set("is_clickable", Json{true});
    }
    if (name == "Repeater" || name == "Canvas") {
        w.set("dynamic_children", Json{true});
    }

    Json serialized = Json::object();  // serialize_props 实测输出：原生默认值 + 布局公共键
    WidgetDescriptor desc;  // 默认：无描述（未注册类型走既有的空段口径）
    if (auto inst = WidgetRegistry::instance().make(name, Json::object()); inst) {
        registered = true;
        inst.value()->serialize_props(serialized);
        desc = inst.value()->describe();
    }

    // ---- 单一权威属性表：descriptors 声明序在前，布局公共条目按 serialize_props 序追加 ----
    Json table = Json::array();
    for (const auto &pd : desc.properties) {
        Json entry = descriptor_to_json(pd);
        entry.erase("json_type");  // 除命名门禁读键名外无语义消费端；cpp type 一词表对外足够
        if (!pd.required) {
            entry.erase("required");  // 稀疏：仅必填项显式输出
        }
        if (!pd.source) {
            entry.erase("source");  // 稀疏：仅来源型行显式输出（值型 / 派生行缺键即 false）
        }
        if (const auto *native = serialized.at(pd.name); native != nullptr) {
            entry.set("default", *native);  // 原生值（实测序列化）覆盖描述符显示串
        } else if (pd.default_native.is_null()) {
            // 无原生默认值可依（主题角色色、运行态项等）：显示串是该属性唯一的默认信息。
            entry.erase("default");
            if (!pd.default_value.empty()) {
                entry.set("default_expr", pd.default_value);
            }
        }
        // 第三种情形不留分支：属性未表态 ⇒ 实测序列化里没有这个键，而该行回落点可静态求值，
        // `descriptor_to_json` 已按回落点落好同型的原生默认值，此处保持它、不降级成字符串。
        table.push_back(std::move(entry));
    }
    for (const auto &e : serialized.entries()) {
        const auto known =
            std::ranges::find_if(desc.properties, [&e](const PropDescriptor &pd) { return pd.name == e.key; });
        if (known != desc.properties.end()) {
            continue;  // 已按描述符条目输出（含其约束元数据）
        }
        Json entry = Json::object();
        entry.set("name", e.key);
        entry.set("type", layout_prop_type(e.key, e.value));
        entry.set("default", e.value);
        if (e.key == "overflow") {
            Json ev = Json::array();
            for (const auto &name : aurora::detail::enum_name_strings<OverflowStrategy>()) {
                ev.push_back(name);
            }
            entry.set("enum", ev);
            entry.set("enum_cpp", "OverflowStrategy");
        }
        table.push_back(std::move(entry));
    }
    w.set("props", std::move(table));

    Json events = Json::array();
    for (const auto &e : desc.events) {
        events.push_back(e);
    }
    w.set("events", std::move(events));
    // 未注册类型（Canvas / Repeater / Provider 系）无自描述，按既有口径落 "none"。
    w.set("children_policy", registered ? desc.children_policy : std::string{"none"});
    Json examples = Json::array();
    for (const auto &ex : desc.examples) {
        examples.push_back(ex);
    }
    w.set("examples", std::move(examples));

    Json children_types = Json::array();
    for (const auto &ct : desc.allowed_child_types) {
        children_types.push_back(ct);
    }
    if (!children_types.empty()) {
        w.set("children_types", std::move(children_types));
    }

    Json invariants = Json::array();
    for (const auto &inv : desc.invariants) {
        invariants.push_back(inv);
    }
    if (!invariants.empty()) {
        w.set("invariants", std::move(invariants));
    }
    // 载荷声明按稀疏口径输出：只有 `Provider<T>` 系的载荷格非空（注入值既非属性键也无写件），
    // 其余控件不留键 —— 与 `children_types` / `invariants` 同一「空即不发」的规则。
    if (!desc.payload_type.empty()) {
        Json payload = Json::object();
        payload.set("type", desc.payload_type);
        payload.set("channel", desc.payload_channel);
        w.set("payload", std::move(payload));
    }
    return w;
}

}  // namespace

/// @brief 组件 schema 的只读视图：缓存持有者共享同一份 JSON，命中时不复制。
///
/// 已注册类型的 schema 只由类型名决定（工厂表在注册后固定），而 search/list 会按类型反复取同一份；
/// 缓存改为持有共享只读视图后，只读调用方不必再付一次整棵树深拷贝。未注册类型不入缓存：其构建
/// 代价低，也避免任意调用名把缓存撑大。注册与缓存失效联动：同名重注册会失效本类型的缓存项，
/// 此后新查询拿到新内容，已取得的视图继续指向当时的快照。
/// @param name 组件类型名。
/// @return 共享只读视图；命中缓存时与缓存同一对象。
auto component_schema_view(const std::string &name) -> std::shared_ptr<const Json> {
    auto &cache = component_schema_cache();
    if (const auto it = cache.find(name); it != cache.end()) {
        return it->second;
    }
    bool registered = false;
    auto view = std::make_shared<const Json>(build_component_schema(name, registered));
    if (registered) {
        cache.emplace(name, view);
    }
    return view;
}

/// @brief 返回单个组件的 schema（按值，调用方持有独立对象）。
/// @param name 组件类型名。
/// @return 组件 schema JSON。
auto component_schema(const std::string &name) -> Json { return *component_schema_view(name); }

}  // namespace serialization

namespace serialization {

auto to_yaml(const Widget &w) -> std::string {
    const Json j = to_json(w);
    return to_yaml(j);  // calls yaml.h's inline to_yaml(const Json&, int=0)
}

}  // namespace serialization

auto list_all_components() -> std::vector<std::string> {
    serialization::register_core_widgets();
    return serialization::WidgetRegistry::instance().list_types();
}

auto describe_component(const std::string &name) -> Json {
    serialization::register_core_widgets();
    return serialization::component_schema(name);
}

/// @brief 返回单个组件 schema 的只读视图（与缓存共享同一份 JSON，不做深拷贝）。
/// @param name 组件类型名。
/// @return 共享只读视图；未知类型返回空对象视图。
auto describe_component_view(const std::string &name) -> std::shared_ptr<const Json> {
    serialization::register_core_widgets();
    return serialization::component_schema_view(name);
}

namespace {

/// @brief 单字节小写化（与 `<cctype>` 的 `std::tolower` 同口径，先转 `unsigned char` 防负数下标）。
auto lower_byte(char c) -> char { return static_cast<char>(std::tolower(static_cast<unsigned char>(c))); }

/// @brief 大小写不敏感的子串判断，等价于「两头各转小写后 `find`」，但只为每对字符做一次转换，
/// 不为每个候选类型名分配临时串。
auto contains_ci(std::string_view haystack, std::string_view needle) -> bool {
    if (needle.empty()) {
        return true;
    }
    if (needle.size() > haystack.size()) {
        return false;
    }
    const std::size_t last = haystack.size() - needle.size();
    for (std::size_t i = 0; i <= last; ++i) {
        std::size_t j = 0;
        while (j < needle.size() && lower_byte(haystack[i + j]) == lower_byte(needle[j])) {
            ++j;
        }
        if (j == needle.size()) {
            return true;
        }
    }
    return false;
}

}  // namespace

auto search_components(const std::string &query) -> std::vector<Json> {
    serialization::register_core_widgets();
    std::vector<Json> out;
    for (const std::string &t : serialization::WidgetRegistry::instance().list_types()) {
        if (contains_ci(t, query)) {
            out.push_back(serialization::component_schema(t));
        }
    }
    return out;
}

auto list_all_schemas() -> std::vector<Json> {
    serialization::register_core_widgets();
    std::vector<Json> out;
    for (const std::string &t : serialization::WidgetRegistry::instance().list_types()) {
        out.push_back(*serialization::component_schema_view(t));
    }
    return out;
}

/// @brief 返回所有已注册组件的 schema 只读视图（与 `list_all_schemas` 同序，不复制）。
/// @return 共享只读视图列表。
auto list_all_schema_views() -> std::vector<std::shared_ptr<const Json>> {
    serialization::register_core_widgets();
    std::vector<std::shared_ptr<const Json>> out;
    for (const std::string &t : serialization::WidgetRegistry::instance().list_types()) {
        out.push_back(serialization::component_schema_view(t));
    }
    return out;
}

// NOLINTEND(cppcoreguidelines-pro-bounds-avoid-unchecked-container-access)

}  // namespace aurora