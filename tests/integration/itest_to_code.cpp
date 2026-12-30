/// 测试类型: integration
/// 目标单元: include/aurora/widget/codegen.h
/// 测试说明: 覆盖 to_code 三风格代码生成（Fluent / DesignatedInit / StepByStep）——
///           容器/叶形式、属性落点换算（基类属性/嵌套路径/setter-only/同名遮蔽键）、`aurora::` 限定与字面量形态、
///           链式写件按权威表点名序与枚举取值按自描述规范化、DesignatedInit 与 Fluent 同产物的别名判据，
///           以及「无公开写入路径 / 无构造槽即省略」的能力边界
/// 覆盖说明: 输入为 to_json 同构的 {type, props, children} 结构快照
///           产物可编译性由本文件的形态断言 + 全量类型体检（见 specification/08-tooling.md §2.5）共同锁定

#include <string>
#include <vector>

#include "aurora/aurora.h"
#include "aurora/widget/codegen.h"
#include "framework/aurora_test.h"
#include "framework/json_literals.h"

namespace aurora::test_cases::itest_to_code {

using au::serialization::CodeStyle;
using au::serialization::to_code;

namespace {

// 构造 { type, props, children } 结构快照（与 to_json 输出同构）。
auto make_node(const std::string &type, const aurora::Json &props = aurora::Json::object(),
               aurora::Json children = aurora::Json::array()) -> aurora::Json {
    aurora::Json node = aurora::Json::object();
    node.set("type", type);
    node.set("props", props);
    node.set("children", std::move(children));
    return node;
}

auto make_button(const std::string &label) -> aurora::Json {
    return make_node("Button", testing::json_obj({{"label", label}}));
}

auto make_text(const aurora::Json &props) -> aurora::Json { return make_node("Text", props); }

}  // namespace

AURORA_TEST_CASE(codegen_fluent_emits_column_and_button) {
    aurora::Json const node =
        make_node("Column", aurora::Json::object(), testing::json_arr({make_button("OK"), make_button("Cancel")}));

    const std::string code = to_code(node);
    AURORA_TEST_CHECK_MSG(code.find("aurora::Column{") != std::string::npos, "codegen: fluent emits aurora::Column{");
    // `Button` 已迁到属性单一声明形态：`ButtonProps` 无可直写成员，构造形改为 `ButtonProps()` 后接链式写件。
    AURORA_TEST_CHECK_MSG(code.find("aurora::Button(aurora::ButtonProps().set_label(\"OK\"))") != std::string::npos,
                          "codegen: fluent emits chained ButtonProps().set_label(...)");
    AURORA_TEST_CHECK_MSG(code.find("aurora::ButtonProps{") == std::string::npos,
                          "codegen: fluent never emits a designated initializer for the migrated Button");
    AURORA_TEST_CHECK_MSG(code.find(".set_label(\"Cancel\")") != std::string::npos,
                          "codegen: fluent emits .set_label(\"Cancel\")");
}

AURORA_TEST_CASE(codegen_fluent_grid_puts_column_count_in_props) {
    // `aurora::Grid{a, b, 2}` 不是合法构造（无匹配 ctor）：子节点作构造首参，列数只能经 Props 链式写件发射。
    aurora::Json const node =
        make_node("Grid", testing::json_obj({{"columns", 2}}), testing::json_arr({make_button("A"), make_button("B")}));

    const std::string code = to_code(node);
    AURORA_TEST_CHECK_MSG(code.find("aurora::Grid(") != std::string::npos,
                          "codegen: grid uses the kids-first constructor form");
    AURORA_TEST_CHECK_MSG(code.find("aurora::GridProps().set_columns(2)") != std::string::npos,
                          "codegen: grid emits .set_columns(2)");
    AURORA_TEST_CHECK_MSG(code.find(".children = {") == std::string::npos,
                          "codegen: grid children are not a Props member");
    AURORA_TEST_CHECK_MSG(code.find("aurora::Grid{") == std::string::npos,
                          "codegen: grid never uses the positional column-count ctor");
}

AURORA_TEST_CASE(codegen_fluent_pull_to_refresh_child_leads_and_props_chain) {
    // 单子容器迁移后子节点出表、改作构造首参：`aurora::PullToRefreshProps{ .child = ... }` 已无该成员，
    // 属性只能经链式写件接在第二实参上。
    aurora::Json const node = make_node("PullToRefresh", testing::json_obj({{"threshold", 40.0}, {"max_pull", 90.0}}),
                                        testing::json_arr({make_button("A")}));

    const std::string code = to_code(node);
    AURORA_TEST_CHECK_MSG(code.find("aurora::PullToRefresh(aurora::Button(") != std::string::npos,
                          "codegen: pull-to-refresh takes the child as first ctor argument");
    AURORA_TEST_CHECK_MSG(code.find("aurora::PullToRefreshProps().set_threshold(40.0f)") != std::string::npos,
                          "codegen: pull-to-refresh emits .set_threshold(40.0f)");
    AURORA_TEST_CHECK_MSG(code.find(".set_max_pull(90.0f)") != std::string::npos,
                          "codegen: pull-to-refresh emits .set_max_pull(90.0f)");
    AURORA_TEST_CHECK_MSG(code.find(".child = ") == std::string::npos,
                          "codegen: pull-to-refresh child is not a Props member");

    // StepByStep 走「先声明后赋值」：子节点作构造实参交出，属性逐条经写件落到该变量上。
    const std::string sb = to_code(node, CodeStyle::StepByStep);
    AURORA_TEST_CHECK_MSG(sb.find("aurora::PullToRefresh{") != std::string::npos,
                          "codegen: StepByStep constructs pull-to-refresh around a child");
    AURORA_TEST_CHECK_MSG(sb.find("aurora::Node{std::move(__w1)}") != std::string::npos,
                          "codegen: StepByStep hands the child over by move");
    AURORA_TEST_CHECK_MSG(sb.find(".set_threshold(40.0f);") != std::string::npos,
                          "codegen: StepByStep applies .set_threshold");
}

AURORA_TEST_CASE(codegen_designated_init_and_step_by_step_styles) {
    aurora::Json const node = make_node("Column", aurora::Json::object(), testing::json_arr({make_button("OK")}));

    // DesignatedInit 是 Fluent 的别名：指定初始化器要求 `*Props` 的公有同名成员，而 18 型聚合字段全私有、
    // 其余 58 型不在发射名单内（属性按能力边界省略），故没有一条产物再发设计符。容器子项走构造首参，
    // 属性续在 `TProps()` 之后。
    const std::string di = to_code(node, CodeStyle::DesignatedInit);
    AURORA_TEST_CHECK_MSG(di.find("aurora::Column{") != std::string::npos,
                          "codegen: DesignatedInit (the Fluent alias) puts container children in the init list");
    AURORA_TEST_CHECK_MSG(di.find("ColumnProps") == std::string::npos,
                          "codegen: DesignatedInit no longer routes containers through a Props aggregate");
    AURORA_TEST_CHECK_MSG(di.find("aurora::Button(aurora::ButtonProps().set_label(\"OK\"))") != std::string::npos,
                          "codegen: DesignatedInit wraps migrated leaf in chained ButtonProps");

    const std::string sb = to_code(node, CodeStyle::StepByStep);
    AURORA_TEST_CHECK_MSG(sb.find("auto __w1 = aurora::Button{};") != std::string::npos,
                          "codegen: StepByStep declares Button var");
    AURORA_TEST_CHECK_MSG(sb.find("__w1.set_label(\"OK\");") != std::string::npos,
                          "codegen: StepByStep writes label through set_label");
    AURORA_TEST_CHECK_MSG(sb.find("auto __w0 = aurora::Column{") != std::string::npos,
                          "codegen: StepByStep passes children at construction");
    AURORA_TEST_CHECK_MSG(sb.find("__w0.children =") == std::string::npos,
                          "codegen: StepByStep never assigns children post-construction");
    AURORA_TEST_CHECK_MSG(sb.find("__w0.set_children") == std::string::npos,
                          "codegen: StepByStep never rebuilds children through a setter");
    AURORA_TEST_CHECK_MSG(sb.find("aurora::Node{std::move(__w1)}") != std::string::npos,
                          "codegen: StepByStep hands child over by move");

    // 默认风格等价于 Fluent。
    AURORA_TEST_CHECK_MSG(to_code(node) == to_code(node, CodeStyle::Fluent), "codegen: default style == Fluent");
}

AURORA_TEST_CASE(codegen_designated_init_is_the_fluent_alias) {
    // DesignatedInit 只是别名，不是另一种形态：枚举值留着是给 CLI `--style di`、MCP 与 Inspector 的
    // `style=2` 留兼容。逐字节钉住「同产物」——别名哪天悄悄分叉，这条先红。样本覆盖四条实际可达的
    // 发射分支（无聚合 / 无子节点 / 子项首参 / 单子首参）与嵌套一层。
    const std::vector<aurora::Json> samples = {
        make_node("Column", aurora::Json::object(), testing::json_arr({make_button("OK")})),
        make_node("Column", testing::json_obj({{"gap", 8.0F}}), testing::json_arr({make_button("OK")})),
        make_node(
            "Column", testing::json_obj({{"gap", 8.0F}}),
            testing::json_arr({make_node("Row", aurora::Json::object(), testing::json_arr({make_button("In")}))})),
        make_text(testing::json_obj({{"content", "Hi"}, {"font_size", 16.0F}, {"text_align", "center"}})),
        make_node("Stack", aurora::Json::object(), testing::json_arr({make_button("OK")})),
        make_node("PullToRefresh", testing::json_obj({{"threshold", 40.0F}}), testing::json_arr({make_button("OK")})),
        make_node("Divider", testing::json_obj({{"orientation", "vertical"}})),
        make_node("WebView", testing::json_obj({{"url", "https://example.com"}, {"mode", "Snapshot"}})),
    };
    for (const auto &node : samples) {
        AURORA_TEST_CHECK_MSG(to_code(node) == to_code(node, CodeStyle::DesignatedInit),
                              "codegen alias: DesignatedInit output is byte-identical to Fluent");
    }
}

AURORA_TEST_CASE(codegen_namespaced_type_lands_in_its_own_subnamespace) {
    // `WebView` 是在册 76 型里唯一不挂在 `aurora` 直属下的控件（真身 `aurora::webview::WebView`）。
    // 它迁到链式形态后进了发射名单，于是发射面第一次要处理「类名之外还有一段子命名空间」：类名、聚合名
    // 与枚举行自描述给出的类型名都取自同一段前缀，漏掉任何一处都会产出 `aurora::WebView` /
    // `aurora::WebViewMode::Snapshot` 这种不存在的名字（编译红），而非少发一条属性。
    const aurora::Json node =
        make_node("WebView", testing::json_obj({{"url", "https://example.com"}, {"mode", "Snapshot"}}));
    const std::string fluent = to_code(node, CodeStyle::Fluent);
    AURORA_TEST_CHECK_MSG(
        fluent.find("std::make_shared<aurora::webview::WebView>(aurora::webview::WebViewProps()") != std::string::npos,
        "codegen: the ctor and its Props aggregate both carry the webview:: segment");
    AURORA_TEST_CHECK_MSG(fluent.find(".set_mode(aurora::webview::WebViewMode::Snapshot)") != std::string::npos,
                          "codegen: the enum row lands in webview::WebViewMode, not a bare WebViewMode");
    AURORA_TEST_CHECK_MSG(fluent.find("aurora::WebView") == std::string::npos,
                          "codegen: no unqualified aurora::WebView / aurora::WebViewMode reaches the output");

    const std::string step =
        to_code(make_node("WebView", testing::json_obj({{"mode", "Snapshot"}})), CodeStyle::StepByStep);
    AURORA_TEST_CHECK_MSG(step.find("auto __w0 = std::make_shared<aurora::webview::WebView>();") != std::string::npos,
                          "codegen: StepByStep declares the namespaced type qualified");
    AURORA_TEST_CHECK_MSG(step.find("__w0->set_mode(aurora::webview::WebViewMode::Snapshot);") != std::string::npos,
                          "codegen: StepByStep writes the mode row through set_mode");
}

AURORA_TEST_CASE(codegen_shared_ptr_owned_type_reaches_node_through_make_shared) {
    // `WebView` 的拷贝与移动都是 delete（widget 经 shared_ptr 持有），`Node` 的按值构造因而编不过。
    // 产物必须显式交出堆对象：`aurora::Node{std::make_shared<…>(…)}`。判据钉「表达式是 Node 而非裸控件」，
    // 因为裸控件正是矩阵此前抓到的那条编译红。
    const aurora::Json node = make_node("WebView", testing::json_obj({{"url", "https://example.com"}}));
    const std::string fluent = to_code(node, CodeStyle::Fluent);
    AURORA_TEST_CHECK_MSG(fluent.starts_with("aurora::Node{std::make_shared<aurora::webview::WebView>("),
                          "codegen: the WebView product is a Node holding a shared_ptr, not a bare widget");
    AURORA_TEST_CHECK_MSG(fluent.ends_with(")}"), "codegen: the Node wrapper is closed after the ctor call");

    // 作为子节点时同样成立：父容器首参是 `std::vector<Node>`，`aurora::Node{…}` 直接可收。
    const aurora::Json tree =
        make_node("Column", testing::json_obj({{"gap", 8.0F}}), testing::json_arr({node, make_button("OK")}));
    const std::string tree_fluent = to_code(tree, CodeStyle::Fluent);
    AURORA_TEST_CHECK_MSG(
        tree_fluent.find("aurora::Node{std::make_shared<aurora::webview::WebView>(") != std::string::npos,
        "codegen: a shared_ptr-owned child is handed over as aurora::Node{...}");

    // 分步风格：子件交给父节点时拷贝指针副本（连移动都是 delete），且父节点声明在子件之后。
    const std::string tree_step = to_code(tree, CodeStyle::StepByStep);
    AURORA_TEST_CHECK_MSG(
        tree_step.find("auto __w1 = std::make_shared<aurora::webview::WebView>();") != std::string::npos,
        "codegen: StepByStep declares the shared_ptr-owned child as a heap object");
    AURORA_TEST_CHECK_MSG(tree_step.find("aurora::Node{__w1}") != std::string::npos,
                          "codegen: StepByStep passes the owned child by copying the pointer, not by move");
    AURORA_TEST_CHECK_MSG(tree_step.find("std::move(__w1)") == std::string::npos,
                          "codegen: no std::move reaches a type whose move constructor is deleted");
}

AURORA_TEST_CASE(codegen_child_slot_guard_keeps_output_compilable) {
    // 兜底分支曾经发 `aurora::T(aurora::TProps{ …, .children = { 子项 } })`：链式形态的字段私有，那条产物编译红。
    // 现在没有构造槽的类型按「宁缺不伪」告警丢弃子节点，属性照旧经链式写件装入。
    // 真实快照不会给 Button 挂子节点，手改 JSON 或外部模型产出的快照会——生成器对它也不许发编译不过的形。
    const aurora::Json odd =
        make_node("Button", testing::json_obj({{"label", "OK"}}), testing::json_arr({make_button("Inner")}));
    for (const CodeStyle style : {CodeStyle::Fluent, CodeStyle::DesignatedInit}) {
        const std::string code = to_code(odd, style);
        AURORA_TEST_CHECK_MSG(code.find(".children") == std::string::npos,
                              "child slot guard: no `.children` designator reaches a Props aggregate");
        AURORA_TEST_CHECK_MSG(code.find("aurora::ButtonProps{") == std::string::npos,
                              "child slot guard: no designated initializer for a chain-form Props");
        AURORA_TEST_CHECK_MSG(code.find("Inner") == std::string::npos,
                              "child slot guard: the child without a construction slot is dropped");
        AURORA_TEST_CHECK_MSG(code.find(".set_label(\"OK\")") != std::string::npos,
                              "child slot guard: the scalar writer still carries the label");
    }
}

AURORA_TEST_CASE(codegen_scalar_props_string_bool_float_int) {
    const std::string str_code = to_code(make_text(testing::json_obj({{"content", "Hello"}})));
    AURORA_TEST_CHECK_MSG(str_code.find(".set_content(\"Hello\")") != std::string::npos, "emit_props: string content");

    const std::string bool_true = to_code(make_text(testing::json_obj({{"soft_wrap", aurora::Json{true}}})));
    AURORA_TEST_CHECK_MSG(bool_true.find(".set_soft_wrap(true)") != std::string::npos, "emit_props: bool true");
    const std::string bool_false = to_code(make_text(testing::json_obj({{"soft_wrap", aurora::Json{false}}})));
    AURORA_TEST_CHECK_MSG(bool_false.find(".set_soft_wrap(false)") != std::string::npos, "emit_props: bool false");

    // 整数值浮点属性（`14.0`）必须带小数点：`14f` 会被解析成用户字面量 `operator""f`。
    const std::string float_code = to_code(make_node("Button", testing::json_obj({{"corner_radius", 14.0}})));
    AURORA_TEST_CHECK_MSG(float_code.find(".set_corner_radius(14.0f)") != std::string::npos,
                          "emit_props: integral float keeps decimal point");
    AURORA_TEST_CHECK_MSG(float_code.find("14f") == std::string::npos, "emit_props: no bare integral-f literal");

    const std::string frac_code = to_code(make_node("Button", testing::json_obj({{"corner_radius", 6.5}})));
    AURORA_TEST_CHECK_MSG(frac_code.find(".set_corner_radius(6.5f)") != std::string::npos,
                          "emit_props: fractional float keeps f suffix");

    const std::string int_code = to_code(make_node("Grid", testing::json_obj({{"columns", 3}})));
    AURORA_TEST_CHECK_MSG(int_code.find(".set_columns(3)") != std::string::npos, "emit_props: int prop");
}

AURORA_TEST_CASE(codegen_length_forms_px_percent_legacy_auto_fill) {
    const std::string px = to_code(
        make_node("Button", testing::json_obj({{"corner_radius", 8.0}, {"width", testing::json_arr({"px", 100.0F})}})));
    // 宽度是基类属性，表达式风格不承载；此处只验长度字面量形态（同一发射函数亦服务于 step 风格）。
    AURORA_TEST_CHECK_MSG(px.find(".set_corner_radius(8.0f)") != std::string::npos,
                          "emit_props: Length sibling prop kept");
    const std::string step_px = to_code(
        make_node("Button", testing::json_obj({{"width", testing::json_arr({"px", 100.0F})}})), CodeStyle::StepByStep);
    AURORA_TEST_CHECK_MSG(step_px.find("__w0.width(aurora::px(100.0f));") != std::string::npos,
                          "emit_props: Length px array via width() setter");

    const std::string percent =
        to_code(make_node("Button", testing::json_obj({{"width", testing::json_arr({"percent", 0.5F})}})),
                CodeStyle::StepByStep);
    AURORA_TEST_CHECK_MSG(percent.find("aurora::percent(0.5f)") != std::string::npos,
                          "emit_props: Length percent array");

    // 旧格式兼容: {"value": 100, "unit": "px"} / {"value": 50, "unit": "pct"}。
    const std::string legacy_px = to_code(
        make_node("Button", testing::json_obj({{"width", testing::json_obj({{"value", 100.0F}, {"unit", "px"}})}})),
        CodeStyle::StepByStep);
    AURORA_TEST_CHECK_MSG(legacy_px.find("aurora::px(100.0f)") != std::string::npos,
                          "emit_props: Length legacy object px");
    const std::string legacy_pct = to_code(
        make_node("Button", testing::json_obj({{"width", testing::json_obj({{"value", 50.0F}, {"unit", "pct"}})}})),
        CodeStyle::StepByStep);
    AURORA_TEST_CHECK_MSG(legacy_pct.find("aurora::percent(50.0f)") != std::string::npos,
                          "emit_props: Length legacy object pct");

    const std::string auto_fill =
        to_code(make_node("Button", testing::json_obj({{"width", "auto"}, {"height", "fill"}})), CodeStyle::StepByStep);
    AURORA_TEST_CHECK_MSG(auto_fill.find("aurora::auto_length()") != std::string::npos,
                          "emit_props: Length auto string");
    AURORA_TEST_CHECK_MSG(auto_fill.find("aurora::fill()") != std::string::npos, "emit_props: Length fill string");
}

AURORA_TEST_CASE(codegen_color_and_edge_insets_values) {
    // Color 序列化格式: [r,g,b,a]；产物按 demos 口径做 `aurora::` 限定，使代码在任意命名空间可编译。
    const std::string color = to_code(make_text(testing::json_obj({{"color", testing::json_arr({255, 0, 0, 255})}})));
    AURORA_TEST_CHECK_MSG(color.find("aurora::Color{255,0,0,255}") != std::string::npos,
                          "emit_props: Color array as aurora::Color RGBA");
    // Text 的 `color` 键经链式写件 `set_color` 装入（属性单一声明形态）。
    AURORA_TEST_CHECK_MSG(color.find(".set_color(aurora::Color{") != std::string::npos,
                          "emit_props: Text color through set_color");

    const std::string insets = to_code(make_node(
        "Button",
        testing::json_obj(
            {{"padding", testing::json_obj({{"top", 8.0F}, {"right", 12.0F}, {"bottom", 8.0F}, {"left", 12.0F}})}})));
    AURORA_TEST_CHECK_MSG(insets.find("aurora::EdgeInsets{8.0f,12.0f,8.0f,12.0f}") != std::string::npos,
                          "emit_props: EdgeInsets object with f suffix");
}

AURORA_TEST_CASE(codegen_enum_keys_emit_qualified_expressions) {
    AURORA_TEST_CHECK_MSG(to_code(make_text(testing::json_obj({{"text_align", "Center"}})))
                                  .find(".set_text_align(aurora::TextAlign::Center)") != std::string::npos,
                          "emit_props: enum TextAlign");
    AURORA_TEST_CHECK_MSG(to_code(make_text(testing::json_obj({{"text_overflow", "Ellipsis"}})))
                                  .find(".set_text_overflow(aurora::TextOverflow::Ellipsis)") != std::string::npos,
                          "emit_props: Text text_overflow key -> TextOverflow");
    // 基类 `overflow` 键在 Text 上同样是 OverflowStrategy：喂 TextOverflow 成员名 Ellipsis 不合法，省略并告警。
    const std::string text_base_overflow = to_code(make_text(testing::json_obj({{"overflow", "Ellipsis"}})));
    AURORA_TEST_CHECK_MSG(text_base_overflow.find("set_text_overflow") == std::string::npos &&
                              text_base_overflow.find("TextOverflow") == std::string::npos,
                          "emit_props: Text overflow key never maps to TextOverflow");
    AURORA_TEST_CHECK_MSG(to_code(make_text(testing::json_obj({{"font_style", "Italic"}})))
                                  .find(".set_font_style(aurora::FontStyle::Italic)") != std::string::npos,
                          "emit_props: enum FontStyle");
    AURORA_TEST_CHECK_MSG(to_code(make_text(testing::json_obj({{"direction", "RTL"}})))
                                  .find(".set_direction(aurora::TextDirection::RTL)") != std::string::npos,
                          "emit_props: enum TextDirection");
    // 基类 `overflow`（非 Text 类型）是 OverflowStrategy，经 overflow_strategy() setter 写入。
    const std::string scroll_overflow =
        to_code(make_node("Scroll", testing::json_obj({{"overflow", "Scroll"}})), CodeStyle::StepByStep);
    AURORA_TEST_CHECK_MSG(
        scroll_overflow.find("__w0.overflow_strategy(aurora::OverflowStrategy::Scroll);") != std::string::npos,
        "emit_props: base overflow → OverflowStrategy via setter");
    // 基类 overflow 与 text_overflow 各自按 schema 精确落点，互不串型。
    AURORA_TEST_CHECK_MSG(
        to_code(make_text(testing::json_obj({{"text_overflow", "Ellipsis"}}))).find("aurora::TextOverflow::Ellipsis") !=
            std::string::npos,
        "emit_props: text_overflow maps to TextOverflow");
}

AURORA_TEST_CASE(codegen_ambiguous_enum_keys_resolved_by_type) {
    // 同名键在不同控件上属于不同枚举；生成时已知类型，故按 (type, key) 消歧。
    const std::string divider =
        to_code(make_node("Divider", testing::json_obj({{"orientation", "Vertical"}})), CodeStyle::StepByStep);
    AURORA_TEST_CHECK_MSG(divider.find("aurora::Orientation::Vertical") != std::string::npos,
                          "emit_props: Divider orientation → Orientation");
    const std::string stack_fit =
        to_code(make_node("Stack", testing::json_obj({{"fit", "Expand"}})), CodeStyle::StepByStep);
    AURORA_TEST_CHECK_MSG(stack_fit.find("aurora::StackFit::Expand") != std::string::npos,
                          "emit_props: Stack fit → StackFit");
}

AURORA_TEST_CASE(codegen_key_without_public_write_path_is_dropped_not_invented) {
    // `Splitter.orientation` 确属 `SplitterOrientation`，但该类型既无 `*Props` 聚合也没有
    // `set_orientation()`（方向只能进构造形参）：与其臆造一条编译不过的赋值，不如整条省略并告警。
    const std::string splitter =
        to_code(make_node("Splitter", testing::json_obj({{"orientation", "Vertical"}, {"ratio", 0.5F}})),
                CodeStyle::StepByStep);
    AURORA_TEST_CHECK_MSG(splitter.find("orientation") == std::string::npos,
                          "no write path: Splitter orientation dropped rather than invented");
    AURORA_TEST_CHECK_MSG(splitter.find("SplitterOrientation") == std::string::npos,
                          "no write path: does not invent an enum landing point");
    // 未注册类型同理：无从判定写入路径，就不产出 `aurora::Whatever` 之类的臆造形态。
    const std::string unknown =
        to_code(make_node("Whatever", testing::json_obj({{"fit", "Cover"}})), CodeStyle::StepByStep);
    AURORA_TEST_CHECK_MSG(unknown.find("Cover") == std::string::npos,
                          "no write path: props of unregistered types are omitted");
    AURORA_TEST_CHECK_MSG(unknown.find("WhateverProps") == std::string::npos,
                          "no write path: does not invent a Props aggregate");
}

AURORA_TEST_CASE(codegen_font_weight_and_text_decoration) {
    // FontWeight 只认精确成员名；旧数字线名 "700" 不再回译，省略并告警。
    const std::string bold = to_code(make_text(testing::json_obj({{"font_weight", "Bold"}})), CodeStyle::StepByStep);
    AURORA_TEST_CHECK_MSG(bold.find("__w0.set_font_weight(aurora::FontWeight::Bold);") != std::string::npos,
                          "emit_props: FontWeight Bold -> aurora::FontWeight::Bold");
    const std::string legacy_weight =
        to_code(make_text(testing::json_obj({{"font_weight", "700"}})), CodeStyle::StepByStep);
    AURORA_TEST_CHECK_MSG(legacy_weight.find("set_font_weight") == std::string::npos,
                          "emit_props: numeric font_weight line name is rejected");
    AURORA_TEST_CHECK_MSG(legacy_weight.find("FontWeight") == std::string::npos,
                          "emit_props: no numeric font_weight enum expression");

    const std::string single =
        to_code(make_text(testing::json_obj({{"decoration", testing::json_arr({"Underline"})}})));
    AURORA_TEST_CHECK_MSG(single.find("aurora::TextDecoration::Underline") != std::string::npos,
                          "emit_props: TextDecoration array Underline");
    const std::string combined =
        to_code(make_text(testing::json_obj({{"decoration", testing::json_arr({"Underline", "LineThrough"})}})));
    AURORA_TEST_CHECK_MSG(combined.find("aurora::TextDecoration::Underline") != std::string::npos &&
                              combined.find("aurora::TextDecoration::LineThrough") != std::string::npos &&
                              combined.find(" | ") != std::string::npos,
                          "emit_props: TextDecoration combined with |");
    const std::string none = to_code(make_text(testing::json_obj({{"decoration", testing::json_arr({"None"})}})));
    AURORA_TEST_CHECK_MSG(none.find("aurora::TextDecoration::None") != std::string::npos,
                          "emit_props: TextDecoration None");
}

AURORA_TEST_CASE(codegen_base_props_only_reach_step_style) {
    // `width`/`height`/`show`/a11y 三键由 `Widget::serialize_props` 无条件写出，任何 `*Props` 聚合都没有
    // 同名成员：表达式风格一律省略，StepByStep 走真实公开 API（链式 setter / 公有成员）。
    const aurora::Json props = testing::json_obj({{"label", "OK"},
                                                  {"width", testing::json_arr({"px", 120.0F})},
                                                  {"height", "fill"},
                                                  {"show", aurora::Json{false}},
                                                  // CJK-LITERAL: cjk-fixture - Han generator payload, asserted below
                                                  {"accessibility_label", "提交"},
                                                  {"stable_key", "submit-btn"},
                                                  {"labelled_by", "form-title"}});
    const std::string expr = to_code(make_node("Button", props));
    for (const char *const forbidden :
         {".show", ".width", ".height", ".accessibility_label", ".stable_key", ".labelled_by"}) {
        AURORA_TEST_CHECK_MSG(expr.find(forbidden) == std::string::npos,
                              std::string("base prop absent from expression style: ") + forbidden);
    }
    AURORA_TEST_CHECK_MSG(expr.find(".set_label(\"OK\")") != std::string::npos, "base prop filter keeps real props");

    const std::string step = to_code(make_node("Button", props), CodeStyle::StepByStep);
    AURORA_TEST_CHECK_MSG(step.find("__w0.set_show(false);") != std::string::npos, "step calls set_show");
    AURORA_TEST_CHECK_MSG(step.find("__w0.width(aurora::px(120.0f));") != std::string::npos,
                          "step calls width() setter");
    AURORA_TEST_CHECK_MSG(step.find("__w0.height(aurora::fill());") != std::string::npos, "step calls height() setter");
    // CJK-LITERAL: cjk-fixture - same Han label expected back from the generator verbatim
    AURORA_TEST_CHECK_MSG(step.find("__w0.set_accessibility_label(\"提交\");") != std::string::npos,
                          "step calls set_accessibility_label");
    AURORA_TEST_CHECK_MSG(step.find("__w0.set_stable_key(\"submit-btn\");") != std::string::npos,
                          "step calls set_stable_key");
    AURORA_TEST_CHECK_MSG(step.find("__w0.set_labelled_by(\"form-title\");") != std::string::npos,
                          "step calls set_labelled_by");
}

AURORA_TEST_CASE(codegen_never_invents_props_aggregate) {
    // 只有 17 个类型有 `*Props` 聚合；给其余类型臆造 `aurora::StackProps` 会直接编译失败。
    const std::string stack = to_code(make_node("Stack", testing::json_obj({{"alignment", "TopLeft"}})));
    AURORA_TEST_CHECK_MSG(stack.find("StackProps") == std::string::npos, "codegen: no invented StackProps");
    AURORA_TEST_CHECK_MSG(stack.find("aurora::Stack{}") != std::string::npos,
                          "codegen: bare Stack uses plain construction");

    const std::string spacer =
        to_code(make_node("Spacer", testing::json_obj({{"show", aurora::Json{true}}})), CodeStyle::DesignatedInit);
    AURORA_TEST_CHECK_MSG(spacer.find("SpacerProps") == std::string::npos, "codegen: no invented SpacerProps");
    AURORA_TEST_CHECK_MSG(spacer.find("aurora::Spacer{}") != std::string::npos,
                          "codegen: DI falls back to plain Spacer");

    const std::string container = to_code(
        make_node("Stack", aurora::Json::object(), testing::json_arr({make_node("Spacer"), make_button("OK")})));
    AURORA_TEST_CHECK_MSG(container.find("aurora::Stack{") != std::string::npos,
                          "codegen: Stack children as init list");
}

AURORA_TEST_CASE(codegen_nested_and_setter_props_only_reach_step_style) {
    // Text / TextInput 的字体尺寸与样式键都经链式写件 `set_*` 装入，表达式风格同样承载
    // （属性面迁到权威表后，`TextInputProps()` 词根可挂，样式键不再只在 StepByStep 出现）。
    const aurora::Json text_props = testing::json_obj({{"content", "Hi"}, {"font_size", 16.0F}});
    const std::string expr = to_code(make_text(text_props));
    AURORA_TEST_CHECK_MSG(expr.find(".set_font_size(16.0f)") != std::string::npos,
                          "expression style keeps font_size through its writer");
    AURORA_TEST_CHECK_MSG(expr.find(".set_content(\"Hi\")") != std::string::npos,
                          "expression style keeps top-level content writer");

    const std::string step =
        to_code(make_text(testing::json_obj({{"content", "Hi"}, {"font_size", 16.0F}})), CodeStyle::StepByStep);
    AURORA_TEST_CHECK_MSG(step.find("__w0.set_font_size(16.0f);") != std::string::npos,
                          "step writes font_size through its setter");

    const aurora::Json col_props = testing::json_obj({{"main_axis_alignment", "SpaceBetween"},
                                                      {"cross_axis_alignment", "Stretch"},
                                                      {"main_axis_size", "Max"},
                                                      {"gap", 12.0F}});
    const std::string col_expr = to_code(make_node("Column", col_props));
    AURORA_TEST_CHECK_MSG(col_expr.find(".set_gap(12.0f)") != std::string::npos,
                          "container gap goes through the chained writer");
    AURORA_TEST_CHECK_MSG(
        col_expr.find(".set_main_axis_alignment(aurora::MainAxisAlignment::SpaceBetween)") != std::string::npos,
        "expression style keeps the container alignment writer");
    AURORA_TEST_CHECK_MSG(
        col_expr.find(".set_cross_axis_alignment(aurora::CrossAxisAlignment::Stretch)") != std::string::npos,
        "expression style keeps the container cross-axis writer");
    const std::string col_step = to_code(make_node("Column", col_props), CodeStyle::StepByStep);
    AURORA_TEST_CHECK_MSG(
        col_step.find("__w0.set_main_axis_alignment(aurora::MainAxisAlignment::SpaceBetween);") != std::string::npos,
        "step writes set_main_axis_alignment");
    AURORA_TEST_CHECK_MSG(
        col_step.find("__w0.set_cross_axis_alignment(aurora::CrossAxisAlignment::Stretch);") != std::string::npos,
        "step writes set_cross_axis_alignment");
    AURORA_TEST_CHECK_MSG(col_step.find("__w0.set_main_axis_size(aurora::MainAxisSize::Max);") != std::string::npos,
                          "step writes set_main_axis_size");

    // CJK-LITERAL: cjk-fixture - Han placeholder fed to the generator as payload data
    const std::string input_step =
        to_code(make_node("TextInput", testing::json_obj({{"placeholder", "姓名"}, {"corner_radius", 4.0F}})),
                CodeStyle::StepByStep);
    AURORA_TEST_CHECK_MSG(input_step.find("__w0.set_corner_radius(4.0f);") != std::string::npos,
                          "step routes the TextInput style key through set_corner_radius");
    // CJK-LITERAL: cjk-fixture - same Han placeholder, this time through the expression style
    const std::string input_expr =
        to_code(make_node("TextInput", testing::json_obj({{"placeholder", "姓名"}, {"corner_radius", 4.0F}})));
    AURORA_TEST_CHECK_MSG(input_expr.find(".set_corner_radius(4.0f)") != std::string::npos,
                          "expression style carries the TextInput style key");
}

AURORA_TEST_CASE(codegen_skips_props_without_write_path) {
    // `Scroll.offset` 是运行态（构造期无内容高度可夹取，控件也没有同名成员）——省略胜过发射不可编译的语句。
    const std::string step =
        to_code(make_node("Scroll", testing::json_obj({{"offset", 240.0F}, {"step", 24.0F}})), CodeStyle::StepByStep);
    AURORA_TEST_CHECK_MSG(step.find("offset") == std::string::npos,
                          "codegen: Scroll offset has no write path, skipped");
    AURORA_TEST_CHECK_MSG(step.find("__w0.set_step(24.0f);") != std::string::npos,
                          "codegen: sibling prop still emitted via chain writer");
}

AURORA_TEST_CASE(codegen_step_show_uses_setter_for_shadowed_and_plain_types) {
    // 展示属性统一走换源入口：Dialog/Drawer/ToastHost/ProgressDialog 自带的成员函数 `show()`
    // 不再可能被属性赋值遮蔽，与普通控件一样生成 `set_show(...)`。
    for (const std::string type : {"Dialog", "Drawer", "ToastHost", "ProgressDialog", "Button"}) {
        const std::string step =
            to_code(make_node(type, testing::json_obj({{"show", aurora::Json{false}}})), CodeStyle::StepByStep);
        AURORA_TEST_CHECK_MSG(step.find("__w0.set_show(false);") != std::string::npos,
                              "codegen: show prop emits set_show for " + type);
    }
}

AURORA_TEST_CASE(codegen_step_statements_are_complete_and_children_declared_first) {
    // 结构守卫（TC-WIDGET-006 的原始缺陷就是把变量声明写进了初始化列表）：
    // ① 每条非空行都以 `;`、`,`、`{` 或 `}` 收尾；② 子节点变量先声明后被 `std::move` 引用。
    aurora::Json const node = make_node(
        "Column", testing::json_obj({{"gap", 8.0F}}),
        testing::json_arr(
            {make_node("Row", aurora::Json::object(),
                       testing::json_arr({make_text(testing::json_obj({{"content", "a"}})), make_button("b")})),
             make_node("Spacer")}));
    const std::string step = to_code(node, CodeStyle::StepByStep);

    std::vector<std::string> lines{};
    std::string current{};
    for (const char c : step) {
        if (c == '\n') {
            lines.push_back(current);
            current.clear();
        } else {
            current += c;
        }
    }
    if (!current.empty()) {
        lines.push_back(current);
    }
    for (const std::string &line : lines) {
        std::string trimmed{};
        for (const char c : line) {
            if (c != ' ' && c != '\t') {
                trimmed += c;
            }
        }
        if (trimmed.empty()) {
            continue;
        }
        const char last = trimmed.back();
        AURORA_TEST_CHECK_MSG(last == ';' || last == ',' || last == '{' || last == '}',
                              "step line is a complete statement: [" + trimmed + "]");
        AURORA_TEST_CHECK_MSG(trimmed.find("= { auto ") == std::string::npos,
                              "step never declares inside an initializer list: [" + trimmed + "]");
    }

    const std::size_t decl_w2 = step.find("auto __w2 =");
    const std::size_t use_w2 = step.find("std::move(__w2)");
    AURORA_TEST_CHECK_MSG(decl_w2 != std::string::npos && use_w2 != std::string::npos && decl_w2 < use_w2,
                          "codegen: child declared before being handed to parent");
    AURORA_TEST_CHECK_MSG(step.find("auto __w0 =") != std::string::npos, "codegen: root keeps __w0");
}

AURORA_TEST_CASE(codegen_multi_prop_mixed_emission) {
    const aurora::Json props = testing::json_obj({
        {"content", "Hello"},
        {"font_size", 16.0F},
        {"show", aurora::Json{true}},
        {"text_align", "Center"},
        {"font_weight", "Bold"},
        {"color", testing::json_arr({255, 0, 0, 255})},
        {"width", testing::json_arr({"px", 200.0F})},
        {"max_lines", 2},
    });
    const std::string expr = to_code(make_text(props));
    AURORA_TEST_CHECK_MSG(expr.find(".set_content(\"Hello\")") != std::string::npos, "mixed: content");
    AURORA_TEST_CHECK_MSG(expr.find("aurora::TextAlign::Center") != std::string::npos, "mixed: text_align");
    AURORA_TEST_CHECK_MSG(expr.find("aurora::Color{255,0,0,255}") != std::string::npos, "mixed: color");
    AURORA_TEST_CHECK_MSG(expr.find(".set_max_lines(2)") != std::string::npos, "mixed: int writer");
    AURORA_TEST_CHECK_MSG(expr.find(".show") == std::string::npos, "mixed: base show omitted from expression");
    AURORA_TEST_CHECK_MSG(expr.find(".set_font_size(16.0f)") != std::string::npos, "mixed: font_size writer kept");

    const std::string step = to_code(make_text(props), CodeStyle::StepByStep);
    AURORA_TEST_CHECK_MSG(step.find("__w0.set_content(\"Hello\");") != std::string::npos, "mixed step: content");
    AURORA_TEST_CHECK_MSG(step.find("__w0.set_show(true);") != std::string::npos, "mixed step: show setter");
    AURORA_TEST_CHECK_MSG(step.find("__w0.set_font_weight(aurora::FontWeight::Bold);") != std::string::npos,
                          "mixed step: font weight");
    AURORA_TEST_CHECK_MSG(step.find("__w0.width(aurora::px(200.0f));") != std::string::npos,
                          "mixed step: width setter");
}

AURORA_TEST_CASE(codegen_from_widget_snapshot_compiles_shape) {
    // 便捷入口：直接对控件取快照再生成（Inspector / export_code 的同一条路径）。
    auto text = aurora::Text("Hi");
    const std::string code = aurora::serialization::to_code(text);
    AURORA_TEST_CHECK_MSG(code.find("aurora::Text(aurora::TextProps()") != std::string::npos,
                          "widget overload emits TextProps");
    AURORA_TEST_CHECK_MSG(code.find(".set_content(\"Hi\")") != std::string::npos, "widget overload keeps content");
}

AURORA_TEST_CASE(codegen_props_writers_follow_table_order) {
    // 链式写件之间没有顺序约束（指定初始化器才有：乱序 GCC 直接报错），这里仍钉住权威表的点名序，
    // 为的是产物与 schema、描述符能逐行对照；快照 JSON 的键序无从保证，乱序发射会让两份产物对不上。
    // Button 已迁到链式发射，形态换了但顺序判据不变 —— 仍是那张权威表的点名序。
    const aurora::Json props = testing::json_obj(
        {{"enabled", aurora::Json{false}},
         {"padding", testing::json_obj({{"top", 6.0F}, {"right", 12.0F}, {"bottom", 6.0F}, {"left", 12.0F}})},
         {"corner_radius", 6.0F},
         {"on_color", testing::json_arr({255, 255, 255, 255})},
         {"label", "OK"}});
    const std::string di = to_code(make_node("Button", props), CodeStyle::DesignatedInit);
    const std::vector<std::string> order = {".set_label", ".set_on_color", ".set_corner_radius", ".set_padding",
                                            ".set_enabled"};
    std::size_t prev = 0;
    for (const std::string &needle : order) {
        const std::size_t at = di.find(needle);
        AURORA_TEST_CHECK_MSG(at != std::string::npos, std::string("table order: ") + needle + " present");
        AURORA_TEST_CHECK_MSG(at > prev, std::string("table order: ") + needle + " follows its predecessor");
        prev = at;
    }
    // 子节点排在所有标量属性之前：子项是容器构造的首参（`aurora::Column(子项, Props)`）。
    const std::string container =
        to_code(make_node("Column", testing::json_obj({{"gap", 8.0F}}), testing::json_arr({make_button("OK")})),
                CodeStyle::DesignatedInit);
    AURORA_TEST_CHECK_MSG(container.find("aurora::Column(") < container.find(".set_gap"),
                          "table order: children argument precedes scalar writers");
}

AURORA_TEST_CASE(codegen_enum_values_require_exact_member_names) {
    // 快照里的枚举取值必须逐字等于 schema 枚举成员名；旧小写线名不再被规范化，整条属性省略并告警。
    const std::string lower = to_code(make_text(testing::json_obj({{"content", "Hi"}, {"text_align", "center"}})));
    AURORA_TEST_CHECK_MSG(lower.find(".set_content(\"Hi\")") != std::string::npos,
                          "exact enum: sibling props still emitted");
    AURORA_TEST_CHECK_MSG(
        lower.find("set_text_align") == std::string::npos && lower.find("TextAlign::") == std::string::npos,
        "exact enum: lowercase line name is rejected, not rewritten");
    const std::string divider =
        to_code(make_node("Divider", testing::json_obj({{"orientation", "vertical"}})), CodeStyle::StepByStep);
    AURORA_TEST_CHECK_MSG(
        divider.find("set_orientation") == std::string::npos && divider.find("Orientation::") == std::string::npos,
        "exact enum: Divider orientation lowercase line name is rejected");
    // 成员名精确命中才发射。
    const std::string exact = to_code(make_text(testing::json_obj({{"content", "Hi"}, {"text_align", "Center"}})));
    AURORA_TEST_CHECK_MSG(exact.find("aurora::TextAlign::Center") != std::string::npos,
                          "exact enum: declared member name is emitted verbatim");
    // 未声明成员名不猜、不原样输出表达式。
    const std::string odd = to_code(make_text(testing::json_obj({{"content", "Hi"}, {"text_align", "Justified"}})));
    AURORA_TEST_CHECK_MSG(
        odd.find("TextAlign::") == std::string::npos && odd.find("set_text_align") == std::string::npos,
        "exact enum: undeclared member name is omitted");
}

AURORA_TEST_CASE(codegen_font_weight_and_enum_numeric_forms) {
    // 旧数字线名不再回译：FontWeight 的 "400"/"500"/"700"/"900" 一律省略并告警；
    // 枚举成员名才发射合法枚举项表达式。
    const auto expect_rejected = [](const char *json_value) -> void {
        const std::string code = to_code(make_text(testing::json_obj({{"content", "Hi"}, {"font_weight", json_value}})),
                                         CodeStyle::StepByStep);
        AURORA_TEST_CHECK_MSG(code.find("set_font_weight") == std::string::npos,
                              std::string{"font_weight numeric line name omitted: "} + json_value);
        AURORA_TEST_CHECK_MSG(code.find("FontWeight::") == std::string::npos,
                              std::string{"font_weight numeric line name invents no enum: "} + json_value);
    };
    expect_rejected("400");
    expect_rejected("500");
    expect_rejected("700");
    expect_rejected("900");

    const auto expect_member = [](const char *json_value, const char *expected) -> void {
        const std::string code = to_code(make_text(testing::json_obj({{"content", "Hi"}, {"font_weight", json_value}})),
                                         CodeStyle::StepByStep);
        const std::string call = std::string{"__w0.set_font_weight(aurora::FontWeight::"} + expected + ");";
        AURORA_TEST_CHECK_MSG(code.find(call) != std::string::npos,
                              std::string{"font_weight member "} + json_value + " -> " + expected);
    };
    expect_member("Normal", "Normal");
    expect_member("Medium", "Medium");
    expect_member("Bold", "Bold");
    expect_member("Black", "Black");

    // 枚举属性（`Stack.fit` 是 `StackFit`）遇数字取值：无成员名可匹配，省略整条属性。
    const std::string fit = to_code(make_node("Stack", testing::json_obj({{"fit", 2}})), CodeStyle::StepByStep);
    AURORA_TEST_CHECK_MSG(fit.find("fit") == std::string::npos,
                          "numeric value on an enum prop is omitted rather than guessed");
    AURORA_TEST_CHECK_MSG(fit.find("StackFit") == std::string::npos, "numeric value on an enum prop invents no enum");
}

AURORA_TEST_CASE(codegen_bare_number_for_length_prop_becomes_px) {
    // `describe` 的 `props` 表用裸数字承载 Length（`Skeleton.height: 16.0`），手写 JSON 也常这么写；
    // `Length` 不可由 float 隐式转换，必须包成 `aurora::px(...)`。
    const std::string step =
        to_code(make_node("Stack", testing::json_obj({{"width", 240.0F}, {"height", 60.0F}})), CodeStyle::StepByStep);
    AURORA_TEST_CHECK_MSG(step.find("__w0.width(aurora::px(240.0f));") != std::string::npos,
                          "Length prop wraps a bare number as px");
    AURORA_TEST_CHECK_MSG(step.find("__w0.height(aurora::px(60.0f));") != std::string::npos,
                          "Length prop wraps a bare number as px (height)");
    AURORA_TEST_CHECK_MSG(step.find("width(240") == std::string::npos, "no unconvertible bare float is emitted");
}

AURORA_TEST_CASE(codegen_shadowed_size_keys_stay_with_their_own_widget) {
    // `Skeleton`/`TitleBar` 的 `serialize_props` 用同名键覆写基类写入：那是它们自己的 float 尺寸，
    // 不是基类的 `Length` 约束——发成 `w.height(aurora::px(...))` 会改错对象，故各走自己的公开 API。
    const std::string title = to_code(
        make_node("TitleBar", testing::json_obj({{"height", 36.0F}, {"title", "Aurora"}})), CodeStyle::StepByStep);
    AURORA_TEST_CHECK_MSG(title.find("__w0.set_height(36.0f);") != std::string::npos,
                          "TitleBar height uses its own set_height");
    AURORA_TEST_CHECK_MSG(title.find("__w0.set_title(\"Aurora\");") != std::string::npos,
                          "TitleBar title uses set_title");
    AURORA_TEST_CHECK_MSG(title.find("aurora::px(36.0f)") == std::string::npos,
                          "TitleBar height is not treated as base-class Length");

    // `Skeleton` 的占位尺寸由成对的 `set_size(Size)` 一次给出，两键各自无写入口 → 省略，不冒充基类宽度。
    const std::string skeleton =
        to_code(make_node("Skeleton", testing::json_obj({{"width", 120.0F}, {"height", 16.0F}, {"duration", 1.5}})),
                CodeStyle::StepByStep);
    AURORA_TEST_CHECK_MSG(
        skeleton.find("__w0.width(") == std::string::npos && skeleton.find("__w0.height(") == std::string::npos,
        "Skeleton width/height are not written as base-class Length setters");
    AURORA_TEST_CHECK_MSG(skeleton.find("__w0.set_duration(1.5f);") != std::string::npos,
                          "Skeleton duration uses its own set_duration");
}

AURORA_TEST_CASE(codegen_bespoke_ctor_types_drop_children_rather_than_misconstruct) {
    // `Badge(count, child)`、`LazyRow`（虚拟化：子项经 `item_builder` 生成）等类型没有通用构造入口，
    // 把子节点硬塞进初始化列表必然编译失败，故保留类型本身、省略子节点。
    const std::string badge =
        to_code(make_node("Badge", testing::json_obj({{"count", 3}}),
                          testing::json_arr({make_text(testing::json_obj({{"content", "new"}}))})));
    AURORA_TEST_CHECK_MSG(badge.find("aurora::Badge") != std::string::npos,
                          "bespoke: Badge type still appears in output");
    AURORA_TEST_CHECK_MSG(badge.find("aurora::Node{") == std::string::npos,
                          "bespoke: Badge children are not fed into ctor args");

    const std::string lazy_row =
        to_code(make_node("LazyRow", testing::json_obj({{"item_count", 8}}),
                          testing::json_arr({make_text(testing::json_obj({{"content", "row"}}))})),
                CodeStyle::StepByStep);
    AURORA_TEST_CHECK_MSG(lazy_row.find("aurora::LazyRow{}") != std::string::npos,
                          "bespoke: LazyRow emits an empty construction");
    AURORA_TEST_CHECK_MSG(lazy_row.find("aurora::Node{") == std::string::npos,
                          "bespoke: LazyRow items build lazily and are not materialized");
}

AURORA_TEST_CASE(codegen_unconstructible_types_keep_their_real_type_name) {
    // `Provider`/`Repeater` 等类模板与 `Hero` 这类只有位置参数构造的类型，连 `aurora::T{}` 都编译不过。
    // 产物保留真实类型名（比替换成别的控件诚实），由告警点名「须手工补构造实参」。
    const std::string hero = to_code(make_node("Hero", testing::json_obj({{"show", aurora::Json{true}}})));
    AURORA_TEST_CHECK_MSG(hero.find("aurora::Hero") != std::string::npos, "unconstructible: keeps the Hero type name");
    AURORA_TEST_CHECK_MSG(hero.find("HeroProps") == std::string::npos,
                          "unconstructible: no invented HeroProps aggregate");
    AURORA_TEST_CHECK_MSG(hero.find("aurora::Spacer") == std::string::npos,
                          "unconstructible: not swapped for another widget");
}

AURORA_TEST_CASE(codegen_text_input_props_route_through_setters) {
    // `TextInput` 公开继承 `TextInputProps`，字段全私有、公共面只有 `set_<键>` 链式写件：
    // 同名赋值（`w.value = ...`）取到的是同名成员函数，故发射侧一律由词根推出 setter 落点。
    // CJK-LITERAL: cjk-fixture - Han placeholder fed to the generator, asserted verbatim below
    const std::string step = to_code(make_node("TextInput", testing::json_obj({{"value", "Ada"},
                                                                               {"placeholder", "姓名"},
                                                                               {"font_size", 16.0F},
                                                                               {"max_length", 40},
                                                                               {"read_only", aurora::Json{true}},
                                                                               {"obscure_text", aurora::Json{false}}})),
                                     CodeStyle::StepByStep);
    AURORA_TEST_CHECK_MSG(step.find("__w0.set_value(\"Ada\");") != std::string::npos, "TextInput value → set_value");
    // CJK-LITERAL: cjk-fixture - same Han placeholder expected back verbatim
    AURORA_TEST_CHECK_MSG(step.find("__w0.set_placeholder(\"姓名\");") != std::string::npos,
                          "TextInput placeholder -> set_placeholder");
    AURORA_TEST_CHECK_MSG(step.find("__w0.set_font_size(16.0f);") != std::string::npos,
                          "TextInput font_size -> chained setter");
    AURORA_TEST_CHECK_MSG(step.find("__w0.set_max_length(40);") != std::string::npos, "TextInput max_length → setter");
    AURORA_TEST_CHECK_MSG(step.find("__w0.set_read_only(true);") != std::string::npos, "TextInput read_only → setter");
    AURORA_TEST_CHECK_MSG(step.find("__w0.set_obscure_text(false);") != std::string::npos,
                          "TextInput obscure_text → setter");
    AURORA_TEST_CHECK_MSG(step.find("__w0.value =") == std::string::npos,
                          "TextInput never assigns the same-named member");
}

}  // namespace aurora::test_cases::itest_to_code
