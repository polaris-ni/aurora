// Composition recipes demo (widget/recipes.h, 6 free functions returning Node):
//   1 Default      - form_layout, toolbar, sidebar, menu_bar, list_view, tab_view with default parameters.
//   2 Options      - every parameter varied: form label_width 80/120/180, toolbar 2 vs 5 mixed actions,
//                    sidebar width 140/200/260, menu_bar 2 vs 4 long items, list_view short vs 20-row scroll,
//                    tab_view 2 vs 4 pages; plus FormField validation error text with form_layout.
//   3 Combinations - complete desktop skeleton from recipes: menu_bar + toolbar + sidebar + list_view + tab_view,
//                    interactive state sync (undo/redo depth), tab pages holding local State inputs.
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "aurora/widget/form.h"
#include "aurora/widget/recipes.h"
#include "aurora/widget/text_input.h"
#include "demo_common.h"

namespace {

auto mk_btn(const std::string &label, std::function<void()> fn) -> au::Node {
    auto b = std::make_shared<au::Button>(au::ButtonProps().set_label(label));
    b->on_click = std::move(fn);
    return au::Node{b};
}

auto text_node(const std::string &s) -> au::Node {
    return au::Node{std::make_shared<au::Text>(au::LocalizedString{s})};
}

auto input_node(const std::string &value = {}, const std::string &placeholder = {}) -> au::Node {
    auto t = std::make_shared<au::TextInput>(au::TextInputProps().set_value(value).set_placeholder(placeholder));
    return au::Node{t};
}

auto form_rows(const std::string &prefix) -> std::vector<au::FormRow> {
    return {
        au::FormRow{.label = prefix + " name", .field = input_node("Ada", "Name")},
        au::FormRow{.label = prefix + " role", .field = input_node("Engineer", "Role")},
    };
}

auto list_items(int count, const std::string &prefix) -> std::vector<au::Node> {
    std::vector<au::Node> items;
    items.reserve(count);
    for (int i = 0; i < count; ++i) {
        items.push_back(text_node(prefix + " item " + std::to_string(i + 1)));
    }
    return items;
}

}  // namespace

// NOLINTNEXTLINE(bugprone-exception-escape)
auto main() -> int {
    // 1 Default
    std::vector<au::Node> def;
    def.emplace_back(GradientTitle{"Recipes"});
    def.emplace_back(
        au::Text{"1 Default - six free-function recipes from aurora/widget/recipes.h "
                 "(form_layout/toolbar/sidebar/menu_bar/list_view/tab_view) with default parameters"});
    def.push_back(demo_prop_label("form_layout(rows, label_width=120)"));
    def.push_back(au::form_layout(form_rows("User")));
    def.push_back(demo_prop_label("toolbar(actions)"));
    def.push_back(au::toolbar({mk_btn("Open", []() {}), mk_btn("Save", []() {})}));
    def.push_back(demo_prop_label("sidebar(items, width=200)"));
    def.push_back(au::sidebar({text_node("Home"), text_node("Documents"), text_node("Settings")}));
    def.push_back(demo_prop_label("menu_bar(items)"));
    def.push_back(au::menu_bar({text_node("File"), text_node("Help")}));
    def.push_back(demo_prop_label("list_view(items)"));
    def.push_back(au::list_view(list_items(4, "Default")));
    def.push_back(demo_prop_label("tab_view(pages) - 2 pages"));
    def.push_back(au::tab_view({
        au::TabPage{.title = "Overview", .content = au::Node{au::Column{text_node("Overview page content")}}},
        au::TabPage{.title = "Details", .content = au::Node{au::Column{text_node("Details page content")}}},
    }));

    // 2 Options
    std::vector<au::Node> props;
    props.push_back(demo_prop_label("2 Options - parameters of each recipe"));
    props.emplace_back(
        au::Text{"form_layout(vector<FormRow>{label, field}, label_width=120.0F): left label Text width = label_width; "
                 "right field fills remaining row; each row padding 4dp."});
    props.emplace_back(au::Row{
        au::form_layout(form_rows("80"), 80.0F),
        au::form_layout(form_rows("120"), 120.0F),
        au::form_layout(form_rows("180"), 180.0F),
    });
    props.emplace_back(
        au::Text{"form_layout + FormField validation error text: FormField(input, value_provider, "
                 "validators::required()) shows error_text under field; Form wraps fields with submit callback."});
    {
        auto name_state = std::make_shared<au::State<std::string>>(std::string{});
        auto input = std::make_shared<au::TextInput>(
            au::TextInputProps().set_value(*name_state).set_placeholder("Required name"));
        auto field = std::make_shared<au::FormField>(
            au::Node{input}, [name_state]() { return name_state->get(); },
            au::validators::required("Name is required"));
        auto form_out = std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"validation not run"});
        props.push_back(au::form_layout({au::FormRow{.label = "Name", .field = au::Node{field}}}));
        props.emplace_back(au::Row{
            mk_btn("validate FormField",
                   [field, name_state, form_out]() {
                       const bool ok = field->validate();
                       form_out->set(au::LocalizedString{std::string{"validate()="} + (ok ? "true" : "false") +
                                                         " value=\"" + name_state->get() + "\" error_text=\"" +
                                                         field->error_text() + "\""});
                   }),
            mk_btn("set value 'Ada'",
                   [field, name_state, form_out]() {
                       name_state->set(std::string{"Ada"});
                       field->validate();
                       form_out->set(au::LocalizedString{std::string{"after set+validate error_text=\""} +
                                                         field->error_text() + "\""});
                   }),
        });
        props.emplace_back(au::Text{au::TextProps().set_content(*form_out)});
    }
    props.emplace_back(
        au::Text{"toolbar(vector<Node> actions): Row with fill_max_width + light gray background + 4dp padding. 2 "
                 "actions vs 5 mixed actions:"});
    {
        auto sep = [](int n) { return text_node(std::string(n, '|')); };
        props.push_back(au::toolbar({mk_btn("Open", []() {}), mk_btn("Save", []() {})}));
        props.push_back(
            au::toolbar({mk_btn("Undo", []() {}), mk_btn("Redo", []() {}), sep(1),
                         au::Node{std::make_shared<au::TextInput>(au::TextInputProps().set_placeholder("Search..."))},
                         sep(1), mk_btn("Share", []() {}), mk_btn("Export", []() {}), mk_btn("Settings", []() {})}));
    }
    props.emplace_back(
        au::Text{"sidebar(vector<Node> items, width=200.0F): Column with width + light gray background + 4dp padding. "
                 "140 narrow / 200 default / 260 wide:"});
    props.emplace_back(au::Row{
        au::sidebar({text_node("Narrow"), text_node("Item A"), text_node("Item B")}, 140.0F),
        au::sidebar({text_node("Default"), text_node("Item A"), text_node("Item B")}, 200.0F),
        au::sidebar({text_node("Wide"), text_node("Item A"), text_node("Item B")}, 260.0F),
    });
    props.emplace_back(
        au::Text{"menu_bar(vector<Node> items): Row fill_max_width with darker gray background + 2dp padding. 2 items "
                 "vs 4 long names:"});
    props.push_back(au::menu_bar({text_node("File"), text_node("Help")}));
    props.push_back(
        au::menu_bar({text_node("File"), text_node("Edit"), text_node("View"), text_node("Very Long Help Menu Name")}));
    props.emplace_back(
        au::Text{"list_view(vector<Node> items): Scroll(step 16dp) wrapping Column(items). Short 3-row list vs 20-row "
                 "scrollable list (fixed demo height 180):"});
    {
        auto short_lv = std::make_shared<au::Scroll>(au::Node{au::Column{list_items(3, "Short")}},
                                                     au::ScrollProps().set_step(16.0F));
        short_lv->set_modifier(au::Modifier{}.size(220.0F, 180.0F));
        auto long_lv = std::make_shared<au::Scroll>(au::Node{au::Column{list_items(20, "Scroll")}},
                                                    au::ScrollProps().set_step(16.0F));
        long_lv->set_modifier(au::Modifier{}.size(220.0F, 180.0F));
        props.emplace_back(au::Row{au::Node{short_lv}, au::Node{long_lv}});
    }
    props.emplace_back(
        au::Text{"tab_view(vector<TabPage>{title, content}): row of Button tabs + internal detail::TabBody showing "
                 "only selected page (State<int> selected shared). 2 pages vs 4 pages:"});
    props.push_back(au::tab_view({
        au::TabPage{.title = "Two-A", .content = au::Node{au::Column{text_node("Two-A content")}}},
        au::TabPage{.title = "Two-B", .content = au::Node{au::Column{text_node("Two-B content")}}},
    }));
    props.push_back(au::tab_view({
        au::TabPage{.title = "One", .content = au::Node{au::Column{text_node("Page One")}}},
        au::TabPage{.title = "Two", .content = au::Node{au::Column{text_node("Page Two")}}},
        au::TabPage{.title = "Three", .content = au::Node{au::Column{text_node("Page Three")}}},
        au::TabPage{.title = "Four", .content = au::Node{au::Column{text_node("Page Four")}}},
    }));
    props.emplace_back(
        au::Text{"Recipes are plain free functions returning Node: use them as starting blocks; for "
                 "stateful/interactive versions use ToolBar, Form, ListView/Scroll, TabBar widgets directly."});

    // 3 Combinations
    auto comb_out =
        std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"app state: undo depth=0 redo depth=0"});
    auto undo_depth = std::make_shared<au::State<int>>(0);
    auto redo_depth = std::make_shared<au::State<int>>(0);
    auto detail_text = std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"selected category: Home"});
    auto refresh_depth = [undo_depth, redo_depth, comb_out]() {
        comb_out->set(au::LocalizedString{"app state: undo depth=" + std::to_string(undo_depth->get()) +
                                          " redo depth=" + std::to_string(redo_depth->get())});
    };
    std::vector<au::Node> comb;
    comb.push_back(demo_prop_label("3 Combinations - complete desktop skeleton built from recipes"));
    comb.emplace_back(
        au::Text{"menu_bar + toolbar + sidebar/list_view master-detail + tab_view with local State inputs:"});
    comb.push_back(au::menu_bar({text_node("File"), text_node("Edit"), text_node("View"), text_node("Help")}));
    comb.push_back(au::toolbar({
        mk_btn("Undo (push)",
               [undo_depth, redo_depth, refresh_depth]() {
                   undo_depth->set(undo_depth->get() + 1);
                   redo_depth->set(0);
                   refresh_depth();
               }),
        mk_btn("Redo",
               [undo_depth, redo_depth, refresh_depth]() {
                   if (undo_depth->get() > 0) {
                       undo_depth->set(undo_depth->get() - 1);
                       redo_depth->set(redo_depth->get() + 1);
                   }
                   refresh_depth();
               }),
        mk_btn("Home", [detail_text]() { detail_text->set(au::LocalizedString{"selected category: Home"}); }),
        mk_btn("Documents",
               [detail_text]() {
                   detail_text->set(au::LocalizedString{
                       "selected category: Documents (filtered list rebuilt from same State index)"});
               }),
        mk_btn("Settings", [detail_text]() { detail_text->set(au::LocalizedString{"selected category: Settings"}); }),
    }));
    comb.emplace_back(au::Text{au::TextProps().set_content(*comb_out)});
    {
        auto side = au::sidebar({text_node("Home"), text_node("Documents"), text_node("Settings")}, 180.0F);
        auto list_col = std::make_shared<au::Scroll>(au::Node{au::Column{list_items(12, "Filtered")}},
                                                     au::ScrollProps().set_step(16.0F));
        list_col->set_modifier(au::Modifier{}.size(260.0F, 150.0F));
        au::Node detail = au::Node{au::Column{au::Text{au::TextProps().set_content(*detail_text)}, au::Node{list_col}}};
        comb.emplace_back(au::Row(std::vector<au::Node>{std::move(side), std::move(detail)}));
    }
    {
        auto s_a = std::make_shared<au::State<std::string>>(std::string{"kept text A"});
        auto s_b = std::make_shared<au::State<std::string>>(std::string{"kept text B"});
        comb.push_back(au::tab_view({
            au::TabPage{.title = "Tab A",
                        .content = au::Node{au::Column{
                            text_node("Page A local input:"),
                            au::Node{std::make_shared<au::TextInput>(au::TextInputProps().set_value(*s_a))}}}},
            au::TabPage{.title = "Tab B",
                        .content = au::Node{au::Column{
                            text_node("Page B local input:"),
                            au::Node{std::make_shared<au::TextInput>(au::TextInputProps().set_value(*s_b))}}}},
            au::TabPage{.title = "Tab C", .content = au::Node{au::Column{text_node("Page C static")}}},
            au::TabPage{.title = "Tab D", .content = au::Node{au::Column{text_node("Page D static")}}},
        }));
    }
    comb.emplace_back(
        au::Text{"tab_view keeps all page Node subtrees alive in detail::TabBody (only selected page is laid "
                 "out/painted), so per-page State inputs retain text across switches. Undo/redo toolbar actions update "
                 "the shared State readout above."});

    return run_sections_demo(demo_group(std::move(def), 5.0F), demo_group(std::move(props), 6.0F),
                             demo_group(std::move(comb), 6.0F), "Recipes · Aurora Demo", 1080.0F, 900.0F, "recipes");
}
