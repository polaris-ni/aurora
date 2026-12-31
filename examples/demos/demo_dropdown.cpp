// Dropdown 下拉选择器 demo（三段式）：
//   1 Default    —— 保留原点击展开选项列表、选择后收起与 Selected 读数。
//   2 Properties —— options / selected_index / selected_keys / multi_select / searchable /
//                   placeholder / accent_color / box_color / border_color / text_color /
//                   arrow_color / box_height / item_height / font_size / corner_radius / enabled。
//   3 Linkages   —— multi_select × set_selected_keys × selected_index 读数；
//                   searchable × set_search_query × set_open 过滤与选中回显；
//                   deserialize_props 缩短 options × 旧 selected_index 越界 vs placeholder 显示。
#include "demo_common.h"

// 入口函数允许库异常逃逸到 main（terminate 即失败路径），示例/CLI 不做
// try/catch 包装
// NOLINTNEXTLINE(bugprone-exception-escape)
auto main() -> int {
    const auto bottom_pad = [](float height) -> au::Modifier {
        return au::Modifier{}.padding(au::EdgeInsets{.left = 0.0F, .top = 0.0F, .right = 0.0F, .bottom = height});
    };
    // =================== 1 Default ===================
    auto label = std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"Selected: Medium"});

    au::Dropdown dd{std::vector<std::string>{"Small", "Medium", "Large", "X-Large"}, 1};
    dd.set_on_change([label](int i) -> void {
        static constexpr std::array AURORA_NAMES = {"Small", "Medium", "Large", "X-Large"};
        if (i < 0 || static_cast<std::size_t>(i) >= AURORA_NAMES.size()) {
            return;
        }
        // NOLINTNEXTLINE(*-pro-bounds-constant-array-index)
        label->set(au::LocalizedString{std::string("Selected: ") + AURORA_NAMES.at(static_cast<std::size_t>(i))});
    });

    // 默认样件底部用 Padding 预留 4 项面板高（104dp）+ 阴影外扩 8dp：点开默认下拉时面板落在留白内，
    // 不遮挡读数与下一节标题；用 Padding 而非 gap(Text) 是因为 Text 自身占命中链，会挡掉面板点击。
    au::Node dd_node{std::move(dd)};
    dd_node->set_modifier(bottom_pad(112.0F));
    au::Node default_body = au::Column{
        GradientTitle{"Dropdown selector"},
        gap(12),
        std::move(dd_node),
        au::Text{au::TextProps().set_content(*label)},
    };

    // =================== 2 Properties ===================
    const auto make_row = [](std::vector<au::Node> kids, float spacing = 12.0F) -> au::Node {
        au::Row row{std::move(kids)};
        row.set_gap(spacing);
        return row;
    };
    const auto make_dropdown = [](std::vector<std::string> options, int initial, auto &&configure) -> au::Node {
        au::Dropdown widget{std::move(options), initial};
        configure(widget);
        return au::Node{std::move(widget)};
    };
    const auto dd_plain = [](au::Dropdown &) -> void {};
    // 预留展开面板的下方空间：加在控件自身盒的底部 Padding 上，而不是放一个 gap(Text) 兄弟——
    // 兄弟 Text 即使无点击语义也会进入命中链并抢走面板区域的点击（Text 自身支持选区）。
    const auto reserve_below = [&bottom_pad](au::Node node, float height) -> au::Node {
        node->set_modifier(bottom_pad(height));
        return node;
    };
    const auto fmt_keys = [](const std::vector<int> &keys) -> std::string {
        std::string text = "[";
        for (std::size_t i = 0; i < keys.size(); ++i) {
            if (i > 0) {
                text += ", ";
            }
            text += std::to_string(keys[i]);
        }
        text += "]";
        return text;
    };

    std::vector<au::Node> props;

    props.push_back(demo_prop_specimen(
        "options (ctor): 3 short items | 5 items incl. long labels",
        make_row({make_dropdown({"Red", "Green", "Blue"}, 0, dd_plain),
                  make_dropdown({"Auto", "Light", "Dark", "High Contrast", "System Default"}, 1, dd_plain)},
                 12.0F)));

    props.push_back(demo_prop_specimen(
        "selected_index: initial 0 (Zero) | after select(2) (Two)",
        make_row({make_dropdown({"Zero", "One", "Two", "Three"}, 0, dd_plain),
                  make_dropdown({"Zero", "One", "Two", "Three"}, 0, [](au::Dropdown &d) -> void { d.select(2); })},
                 12.0F)));

    {
        au::Dropdown keys_dd{std::vector<std::string>{"A", "B", "C", "D", "E"}, 0};
        keys_dd.set_multi_select(true).set_selected_keys({1, 3});
        const std::string readout = "selected_keys=" + fmt_keys(keys_dd.selected_keys()) +
                                    " | selected_index=" + std::to_string(keys_dd.selected_index());
        props.push_back(demo_prop_specimen("selected_keys: multi_select=true, set_selected_keys({1,3}) + readout",
                                           make_row({au::Node{std::move(keys_dd)}, au::Text{readout}}, 12.0F)));
    }

    {
        au::Dropdown single_dd{std::vector<std::string>{"A", "B", "C"}, 1};
        au::Dropdown multi_dd{std::vector<std::string>{"A", "B", "C"}, 0};
        multi_dd.set_multi_select(true).set_selected_keys({0, 2});
        const std::string readout = "keys=" + fmt_keys(multi_dd.selected_keys());
        props.push_back(demo_prop_specimen(
            "multi_select: false (single, initial 1) | true with keys {0,2}",
            make_row(
                {au::Node{std::move(single_dd)}, demo_group({au::Node{std::move(multi_dd)}, au::Text{readout}}, 4.0F)},
                12.0F)));
    }

    props.push_back(
        demo_prop_specimen("searchable: false (default) | true + set_search_query(\"ta\") (open panel in Linkages)",
                           make_row({make_dropdown({"Alpha", "Beta", "Gamma", "Delta", "Epsilon"}, 1, dd_plain),
                                     make_dropdown({"Alpha", "Beta", "Gamma", "Delta", "Epsilon"}, 1,
                                                   [](au::Dropdown &d) -> void {
                                                       d.set_searchable(true);
                                                       d.set_search_query("ta");
                                                   })},
                                    12.0F)));

    {
        au::Dropdown placeholder_dd{std::vector<std::string>{}, 0};
        placeholder_dd.set_placeholder("Pick a fruit");
        props.push_back(demo_prop_specimen(
            "placeholder: options={} + set_placeholder(\"Pick a fruit\")",
            make_row({au::Node{std::move(placeholder_dd)}, au::Text{"options empty => placeholder shown"}}, 12.0F)));
    }

    const auto open_dd = [&](bool explicit_accent) -> au::Node {
        au::Dropdown widget{std::vector<std::string>{"Alpha", "Beta", "Gamma"}, 0};
        if (explicit_accent) {
            widget.set_accent_color(pal::AURORA_ACCENT);
        }
        widget.set_open(true);
        return reserve_below(au::Node{std::move(widget)}, 88.0F);
    };
    props.push_back(demo_prop_pair("accent_color: inherited theme primary / explicit (open border + selected row)",
                                   open_dd(false), open_dd(true)));

    props.push_back(demo_prop_pair(
        "box_color: inherited surface_container_lowest / explicit", make_dropdown({"A", "B", "C"}, 1, dd_plain),
        make_dropdown({"A", "B", "C"}, 1, [](au::Dropdown &d) -> void { d.set_box_color(pal::AURORA_PRIMARY_SOFT); })));

    props.push_back(demo_prop_pair(
        "border_color: inherited outline_variant / explicit", make_dropdown({"A", "B", "C"}, 1, dd_plain),
        make_dropdown({"A", "B", "C"}, 1, [](au::Dropdown &d) -> void { d.set_border_color(pal::AURORA_ACCENT); })));

    props.push_back(demo_prop_pair(
        "text_color: inherited on_surface / explicit", make_dropdown({"A", "B", "C"}, 1, dd_plain),
        make_dropdown({"A", "B", "C"}, 1, [](au::Dropdown &d) -> void { d.set_text_color(pal::AURORA_DANGER); })));

    props.push_back(demo_prop_pair(
        "arrow_color: inherited on_surface_variant / explicit", make_dropdown({"A", "B", "C"}, 1, dd_plain),
        make_dropdown({"A", "B", "C"}, 1, [](au::Dropdown &d) -> void { d.set_arrow_color(pal::AURORA_ACCENT); })));

    props.push_back(demo_prop_pair(
        "box_height: default (theme control_height) / explicit 44", make_dropdown({"A", "B", "C"}, 1, dd_plain),
        make_dropdown({"A", "B", "C"}, 1, [](au::Dropdown &d) -> void { d.set_box_height(44.0F); })));

    const auto open_item_dd = [&](float item_height) -> au::Node {
        au::Dropdown widget{std::vector<std::string>{"One", "Two", "Three"}, 0};
        if (item_height > 0.0F) {
            widget.set_item_height(item_height);
        }
        widget.set_open(true);
        return reserve_below(au::Node{std::move(widget)}, item_height > 0.0F ? 132.0F : 88.0F);
    };
    props.push_back(demo_prop_pair("item_height: 26 (default) / explicit 40 (open panels; space reserved below)",
                                   open_item_dd(0.0F), open_item_dd(40.0F)));

    props.push_back(
        demo_prop_pair("font_size: inherited body_medium / explicit 18", make_dropdown({"A", "B", "C"}, 1, dd_plain),
                       make_dropdown({"A", "B", "C"}, 1, [](au::Dropdown &d) -> void { d.set_font_size(18.0F); })));

    props.push_back(
        demo_prop_pair("corner_radius: 4 (default) / explicit 12", make_dropdown({"A", "B", "C"}, 1, dd_plain),
                       make_dropdown({"A", "B", "C"}, 1, [](au::Dropdown &d) -> void { d.set_corner_radius(12.0F); })));

    props.push_back(
        demo_prop_pair("enabled: true (default) / false", make_dropdown({"A", "B", "C"}, 1, dd_plain),
                       make_dropdown({"A", "B", "C"}, 1, [](au::Dropdown &d) -> void { d.set_enabled(false); })));

    au::Node props_body = demo_group(std::move(props), 14.0F);

    // =================== 3 Linkages ===================
    std::vector<au::Node> linkages;
    const auto options_json = [](std::initializer_list<const char *> items) -> au::Json {
        au::Json arr = au::Json::array();
        for (const char *item : items) {
            arr.push_back(std::string{item});
        }
        return arr;
    };

    // 联动 1：multi_select 开关 × set_selected_keys 集合 × selected_index / on_change 读数。
    auto multi_dd =
        std::make_shared<au::Dropdown>(std::vector<std::string>{"Alpha", "Beta", "Gamma", "Delta", "Epsilon"}, 0);
    auto multi_state_text = std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{""});
    auto multi_cb_text = std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{""});
    auto multi_calls = std::make_shared<int>(0);
    auto multi_last = std::make_shared<int>(-1);
    const auto refresh_multi = [ptr = multi_dd.get(), multi_state_text, multi_cb_text, multi_calls, multi_last,
                                fmt_keys]() -> void {
        multi_state_text->set(au::LocalizedString{"multi=" + std::string(ptr->is_multi_select() ? "true" : "false") +
                                                  " | index=" + std::to_string(ptr->selected_index()) +
                                                  " | keys=" + fmt_keys(ptr->selected_keys()) + " | text=\"" +
                                                  ptr->selected_text() + "\""});
        multi_cb_text->set(au::LocalizedString{"on_change(int) calls=" + std::to_string(*multi_calls) + " | last=" +
                                               (*multi_calls > 0 ? std::to_string(*multi_last) : std::string{"none"})});
    };
    multi_dd->set_on_change([multi_calls, multi_last, refresh_multi](int index) -> void {
        ++*multi_calls;
        *multi_last = index;
        refresh_multi();
    });
    refresh_multi();
    au::Button multi_toggle{au::ButtonProps().set_label("toggle multi_select")};
    multi_toggle.on_click = [ptr = multi_dd.get(), refresh_multi]() -> void {
        ptr->set_multi_select(!ptr->is_multi_select());
        ptr->mark_needs_paint();
        refresh_multi();
    };
    au::Button multi_select2{au::ButtonProps().set_label("select(2)")};
    multi_select2.on_click = [ptr = multi_dd.get(), refresh_multi]() -> void {
        ptr->select(2);
        ptr->mark_needs_paint();
        refresh_multi();
    };
    au::Button multi_keys13{au::ButtonProps().set_label("keys={1,3}")};
    multi_keys13.on_click = [ptr = multi_dd.get(), refresh_multi]() -> void {
        ptr->set_selected_keys({1, 3});
        ptr->mark_needs_paint();
        refresh_multi();
    };
    au::Button multi_keys_empty{au::ButtonProps().set_label("keys={}")};
    multi_keys_empty.on_click = [ptr = multi_dd.get(), refresh_multi]() -> void {
        ptr->set_selected_keys({});
        ptr->mark_needs_paint();
        refresh_multi();
    };
    // 联动 1 的下拉框可点开（5 项面板 130dp + 阴影），底部 Padding 140dp 预留面板区，
    // 避免面板覆盖后续按钮与读数（兄弟 Text 还会抢走面板点击）。
    au::Node multi_node{multi_dd};
    multi_node->set_modifier(bottom_pad(140.0F));
    linkages.push_back(demo_group(
        {demo_prop_label("multi_select toggle x set_selected_keys x select(int) x on_change(int) last param"),
         std::move(multi_node), make_row({std::move(multi_toggle), std::move(multi_select2)}, 8.0F),
         make_row({std::move(multi_keys13), std::move(multi_keys_empty)}, 8.0F),
         au::Text{au::TextProps().set_content(*multi_state_text)},
         au::Text{au::TextProps().set_content(*multi_cb_text)}},
        8.0F));

    // 联动 2：searchable × set_search_query × set_open 过滤后可见选项与选中回显。
    const std::vector<std::string> search_options{"Alpha", "Beta", "Gamma", "Delta", "Epsilon"};
    auto search_dd = std::make_shared<au::Dropdown>(search_options, 0);
    search_dd->set_searchable(true);
    search_dd->set_search_query("ta");
    search_dd->set_open(true);
    auto search_readout = std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{""});
    const auto refresh_search = [ptr = search_dd.get(), search_readout, search_options]() -> void {
        const std::string &query = ptr->search_query();
        const bool filter_on = ptr->is_searchable() && !query.empty();
        std::vector<std::string> visible;
        for (const auto &option : search_options) {
            if (!filter_on || option.find(query) != std::string::npos) {
                visible.push_back(option);
            }
        }
        std::string visible_text;
        if (!filter_on) {
            visible_text = std::to_string(visible.size()) + " (all)";
        } else if (visible.size() > 3) {
            visible_text = std::to_string(visible.size()) + " rows";
        } else {
            visible_text = "[";
            for (std::size_t i = 0; i < visible.size(); ++i) {
                if (i > 0) {
                    visible_text += ", ";
                }
                visible_text += visible[i];
            }
            visible_text += "]";
        }
        search_readout->set(au::LocalizedString{"searchable=" + std::string(ptr->is_searchable() ? "true" : "false") +
                                                " | query=\"" + query + "\" | visible=" + visible_text +
                                                " | selected=\"" + ptr->selected_text() + "\""});
    };
    refresh_search();
    au::Button search_toggle{au::ButtonProps().set_label("toggle searchable")};
    // NOLINTNEXTLINE(bugprone-exception-escape)
    search_toggle.on_click = [ptr = search_dd.get(), refresh_search]() -> void {
        const bool next = !ptr->is_searchable();
        ptr->set_searchable(next);
        if (next) {
            ptr->set_search_query("ta");
        }
        ptr->set_open(true);
        ptr->mark_needs_layout();
        ptr->mark_needs_paint();
        refresh_search();
    };
    au::Button search_ta{au::ButtonProps().set_label("query=\"ta\"")};
    // NOLINTNEXTLINE(bugprone-exception-escape)
    search_ta.on_click = [ptr = search_dd.get(), refresh_search]() -> void {
        ptr->set_search_query("ta");
        ptr->set_open(true);
        ptr->mark_needs_paint();
        refresh_search();
    };
    au::Button search_a{au::ButtonProps().set_label("query=\"a\"")};
    // NOLINTNEXTLINE(bugprone-exception-escape)
    search_a.on_click = [ptr = search_dd.get(), refresh_search]() -> void {
        ptr->set_search_query("a");
        ptr->set_open(true);
        ptr->mark_needs_paint();
        refresh_search();
    };
    au::Button search_clear{au::ButtonProps().set_label("query=\"\"")};
    // NOLINTNEXTLINE(bugprone-exception-escape)
    search_clear.on_click = [ptr = search_dd.get(), refresh_search]() -> void {
        ptr->set_search_query("");
        ptr->set_open(true);
        ptr->mark_needs_paint();
        refresh_search();
    };
    au::Node search_node{search_dd};
    search_node->set_modifier(bottom_pad(140.0F));
    linkages.push_back(demo_group(
        {demo_prop_label("searchable x set_search_query x set_open: filtered visible rows, selection stays unchanged"),
         std::move(search_node), make_row({std::move(search_toggle), std::move(search_ta)}, 8.0F),
         make_row({std::move(search_a), std::move(search_clear)}, 8.0F),
         au::Text{au::TextProps().set_content(*search_readout)}},
        8.0F));

    // 联动 3：deserialize_props 缩短 options × 旧 selected_index 越界 vs placeholder 显示。
    auto shrink_dd = std::make_shared<au::Dropdown>(
        std::vector<std::string>{"Option 1", "Option 2", "Option 3", "Option 4", "Option 5"}, 4);
    shrink_dd->set_placeholder("Select an option");
    auto shrink_readout = std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{""});
    const auto refresh_shrink = [ptr = shrink_dd.get(), shrink_readout]() -> void {
        const auto count = ptr->option_count();
        const std::string selected = ptr->selected_text();
        std::string shown;
        if (count == 0) {
            shown = "placeholder (options empty)";
        } else if (selected.empty()) {
            shown = "(blank: selected_index out of range)";
        } else {
            shown = "selected_text \"" + selected + "\"";
        }
        shrink_readout->set(au::LocalizedString{"options=" + std::to_string(count) + " | selected_index=" +
                                                std::to_string(ptr->selected_index()) + " | shown=" + shown});
    };
    refresh_shrink();
    au::Button shrink_two{au::ButtonProps().set_label("options -> 2")};
    shrink_two.on_click = [ptr = shrink_dd.get(), refresh_shrink, options_json]() -> void {
        au::Json props_json = au::Json::object();
        props_json.set("options", options_json({"Opt A", "Opt B"}));
        ptr->deserialize_props(props_json);
        ptr->mark_needs_layout();
        ptr->mark_needs_paint();
        refresh_shrink();
    };
    au::Button shrink_zero{au::ButtonProps().set_label("options -> 0")};
    shrink_zero.on_click = [ptr = shrink_dd.get(), refresh_shrink, options_json]() -> void {
        au::Json props_json = au::Json::object();
        props_json.set("options", options_json({}));
        ptr->deserialize_props(props_json);
        ptr->mark_needs_layout();
        ptr->mark_needs_paint();
        refresh_shrink();
    };
    au::Button shrink_restore{au::ButtonProps().set_label("restore 5 / idx 1")};
    shrink_restore.on_click = [ptr = shrink_dd.get(), refresh_shrink, options_json]() -> void {
        au::Json props_json = au::Json::object();
        props_json.set("options", options_json({"Option 1", "Option 2", "Option 3", "Option 4", "Option 5"}));
        props_json.set("selected_index", au::Json{1});
        ptr->deserialize_props(props_json);
        ptr->mark_needs_layout();
        ptr->mark_needs_paint();
        refresh_shrink();
    };
    au::Node shrink_node{shrink_dd};
    shrink_node->set_modifier(bottom_pad(140.0F));
    linkages.push_back(demo_group(
        {demo_prop_label("options shrink via deserialize_props x stale selected_index vs placeholder display"),
         std::move(shrink_node), make_row({std::move(shrink_two), std::move(shrink_zero)}, 8.0F),
         make_row({std::move(shrink_restore)}, 8.0F), au::Text{au::TextProps().set_content(*shrink_readout)}},
        8.0F));

    au::Node linkages_body = demo_group(std::move(linkages), 18.0F);

    // 树内节点已接管所有权；释放本地 shared_ptr，避免拆树时残留外部持有者触发父链脱落告警。
    multi_dd.reset();
    search_dd.reset();
    shrink_dd.reset();

    return run_sections_demo(std::move(default_body), std::move(props_body), std::move(linkages_body),
                             "Dropdown · Aurora Demo", 440.0F, 360.0F, "dropdown");
}
