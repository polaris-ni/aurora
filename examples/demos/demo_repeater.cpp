// Repeater demo (three sections):
//   1 Default    - original State<vector<Todo>> list with add button preserved.
//   2 Properties - required ctor params (State<vector<T>> + ItemBuilder), no default ctor; public set_max_depth(size_t)
//                  with max_depth() readout: default depth vs set_max_depth(2) on a nested tree; labels show counts.
//   3 Linkages   - add / delete first / reverse external State<vector<string>> updates order and indices;
//                  nested recursive Repeater depth guard; per-item local State highlight survives index change.
#include <algorithm>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "demo_common.h"

namespace {

struct Todo {
    int id = 0;
    std::string title;
    bool done = false;
    friend auto operator==(const Todo &, const Todo &) -> bool = default;
};

struct TreeNode {
    std::string label;
    std::vector<TreeNode> kids;
    friend auto operator==(const TreeNode &, const TreeNode &) -> bool = default;
};

struct RowItem {
    std::string label;
    std::shared_ptr<au::State<bool>> highlighted;
    auto operator==(const RowItem &) const -> bool = default;
};

auto tree_builder_fn() -> std::function<au::Node(const TreeNode &, int)> {
    auto recurse = std::make_shared<std::function<au::Node(const TreeNode &, int)>>();
    *recurse = [recurse](const TreeNode &node, int index) -> au::Node {
        auto col = std::make_shared<au::Column>();
        col->add(
            au::Node{std::make_shared<au::Text>(au::LocalizedString{"#" + std::to_string(index) + " " + node.label})});
        if (!node.kids.empty()) {
            auto kids_state = au::State<std::vector<TreeNode>>{node.kids};
            auto nested = std::make_shared<au::Repeater<TreeNode>>(kids_state, *recurse);
            col->add(au::Node{std::shared_ptr<au::Widget>(nested)});
        }
        return au::Node{std::shared_ptr<au::Widget>(col)};
    };
    return *recurse;
}

}  // namespace

// NOLINTNEXTLINE(bugprone-exception-escape)
auto main() -> int {
    // 1 Default: original Todo repeater preserved.
    auto todos = au::State<std::vector<Todo>>{std::vector{Todo{.id = 1, .title = "Explore widgets", .done = false},
                                                          Todo{.id = 2, .title = "Try theming", .done = true}}};
    au::Button b_add{au::ButtonProps().set_label(au::LocalizedString{"add 'new task'"})};
    b_add.on_click = [todos]() -> void {
        todos.update([](std::vector<Todo> next) -> std::vector<Todo> {
            next.push_back(Todo{.id = static_cast<int>(next.size()) + 1, .title = "new task", .done = false});
            return next;
        });
    };
    au::Column original{
        GradientTitle{"Repeater widget"},
        gap(12),
        au::Text{au::LocalizedString{"List driven by State<vector<T>>"}},
        au::Repeater<Todo>(todos,
                           [](const Todo &t, int) -> au::Row {
                               const std::string mark = t.done ? "[x] " : "[ ] ";
                               return au::Row{au::Text{au::LocalizedString{mark + t.title}}};
                           }),
        std::move(b_add),
    };
    au::Node default_body = Card{std::move(original)};

    // 2 Properties.
    std::vector<au::Node> props;
    props.push_back(
        demo_prop_label("Repeater has no default constructor: required ctor params are State<vector<T>> items and "
                        "ItemBuilder builder; no events table entries"));
    auto tags = au::State<std::vector<std::string>>{std::vector<std::string>{"alpha", "beta", "gamma"}};
    auto p_basic = std::make_shared<au::Repeater<std::string>>(tags, [](const std::string &s, int i) -> au::Node {
        return au::Node{au::Text{au::LocalizedString{"item[" + std::to_string(i) + "] = " + s}}};
    });
    props.push_back(demo_prop_specimen("ctor(State<vector<string>>, ItemBuilder) renders 3 rows", au::Node{p_basic}));

    std::vector<TreeNode> tree_data{TreeNode{
        .label = "root",
        .kids = {TreeNode{.label = "branch A",
                          .kids = {TreeNode{.label = "leaf A1", .kids = {}}, TreeNode{.label = "leaf A2", .kids = {}}}},
                 TreeNode{.label = "branch B", .kids = {TreeNode{.label = "leaf B1", .kids = {}}}}}}};
    auto tree_state_default = au::State<std::vector<TreeNode>>{tree_data};
    auto tree_default = std::make_shared<au::Repeater<TreeNode>>(tree_state_default, tree_builder_fn());
    auto depth_default = tree_default->max_depth();
    auto tree_state_small = au::State<std::vector<TreeNode>>{tree_data};
    auto tree_small = std::make_shared<au::Repeater<TreeNode>>(tree_state_small, tree_builder_fn());
    tree_small->set_max_depth(2);
    auto small_depth = tree_small->max_depth();
    props.push_back(
        demo_prop_label("set_max_depth(size_t) / max_depth(): default AURORA_DEFAULT_MAX_WIDGET_DEPTH vs explicit 2; "
                        "nested Repeater tree root -> branch -> leaf"));
    props.emplace_back(
        au::Row{demo_prop_specimen("default max_depth()=" + std::to_string(depth_default), au::Node{tree_default}),
                demo_prop_specimen(
                    "set_max_depth(2) max_depth()=" + std::to_string(small_depth) + " (deeper subtrees truncated)",
                    au::Node{tree_small})});
    au::Node props_body = demo_group(std::move(props), 6.0F);

    // 3 Linkages 1: data source driving add/delete/reverse.
    auto labels = au::State<std::vector<std::string>>{std::vector<std::string>{"one", "two", "three"}};
    auto summary = std::make_shared<au::State<au::LocalizedString>>(
        au::LocalizedString{"items.size() = 3 | order: one, two, three"});
    auto repeater = std::make_shared<au::Repeater<std::string>>(labels, [](const std::string &s, int i) -> au::Node {
        return au::Node{au::Text{au::LocalizedString{"[" + std::to_string(i) + "] " + s}}};
    });
    auto add_btn = std::make_shared<au::Button>(au::ButtonProps().set_label("add item"));
    auto del_btn = std::make_shared<au::Button>(au::ButtonProps().set_label("delete first"));
    auto rev_btn = std::make_shared<au::Button>(au::ButtonProps().set_label("reverse"));
    add_btn->on_click = [labels]() -> void {
        auto next = labels.get();
        next.push_back("item" + std::to_string(next.size() + 1));
        labels.set(next);
    };
    del_btn->on_click = [labels]() -> void {
        auto next = labels.get();
        if (!next.empty()) {
            next.erase(next.begin());
            labels.set(next);
        }
    };
    rev_btn->on_click = [labels]() -> void {
        auto next = labels.get();
        std::reverse(next.begin(), next.end());
        labels.set(next);
    };
    // Keep summary reactive by deriving it inside a small observer-free approach: buttons refresh after mutation via
    // state subscribers.
    auto summary_sub = labels.subscribe([summary](const std::vector<std::string> &data) -> void {
        std::string text = "items.size() = " + std::to_string(data.size()) + " | order: ";
        for (std::size_t i = 0; i < data.size(); ++i) {
            text += (i == 0 ? "" : ", ");
            text += data[i];
        }
        summary->set(au::LocalizedString{text});
    });
    (void)summary_sub;
    au::Node source_stage =
        demo_group({demo_prop_label("external State<vector<string>> mutation: add item / delete first / reverse "
                                    "rebuild Repeater rows and indices automatically"),
                    au::Row{au::Node{add_btn}, au::Node{del_btn}, au::Node{rev_btn}},
                    au::Text{au::TextProps().set_content(*summary)}, au::Node{repeater}},
                   5.0F);

    // 3 Linkages 2: local checked State per row follows the item.
    std::vector<RowItem> initial_rows;
    initial_rows.reserve(3);
    for (int i = 0; i < 3; ++i) {
        initial_rows.push_back(
            RowItem{.label = "Row " + std::to_string(i + 1), .highlighted = std::make_shared<au::State<bool>>(i == 1)});
    }
    auto rows = au::State<std::vector<RowItem>>{initial_rows};
    auto local_list = std::make_shared<au::Repeater<RowItem>>(rows, [](const RowItem &item, int index) -> au::Node {
        auto row = std::make_shared<au::Row>();
        const bool hi = item.highlighted->get();
        auto text = std::make_shared<au::Text>(
            au::LocalizedString{std::to_string(index) + ": " + item.label + (hi ? " [highlighted]" : " [normal]")});
        text->set_modifier(
            au::Modifier{}.background(hi ? pal::AURORA_PRIMARY_SOFT : pal::AURORA_SURFACE).padding(4.0F));
        auto btn = std::make_shared<au::Button>(au::ButtonProps().set_label("toggle highlight"));
        // NOLINTNEXTLINE(bugprone-exception-escape)
        btn->on_click = [item, text, index]() -> void {
            const bool next = !item.highlighted->get();
            item.highlighted->set(next);
            text->set_content(std::to_string(index) + ": " + item.label + (next ? " [highlighted]" : " [normal]"));
            text->set_modifier(
                au::Modifier{}.background(next ? pal::AURORA_PRIMARY_SOFT : pal::AURORA_SURFACE).padding(4.0F));
        };
        row->add(au::Node{text});
        row->add(au::Node{btn});
        row->set_gap(6.0F);
        return au::Node{std::shared_ptr<au::Widget>(row)};
    });
    auto remove_mid = std::make_shared<au::Button>(au::ButtonProps().set_label("remove middle row"));
    remove_mid->on_click = [rows]() -> void {
        auto next = rows.get();
        if (next.size() > 1) {
            next.erase(next.begin() + 1);
            rows.set(next);
        }
    };
    au::Node local_stage = demo_group(
        {demo_prop_label("row template local State: Row 2 starts highlighted; remove middle row then remaining rows "
                         "keep their own highlighted flags (state belongs to item, not index)"),
         au::Node{remove_mid}, au::Node{local_list}},
        5.0F);

    au::Node linkages_body = demo_group({std::move(source_stage), std::move(local_stage)}, 12.0F);
    return run_sections_demo(std::move(default_body), std::move(props_body), std::move(linkages_body),
                             "Repeater · Aurora Demo", 520.0F, 460.0F, "repeater");
}
