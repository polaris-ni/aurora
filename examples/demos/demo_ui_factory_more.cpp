// UI factories remaining-9 demo (non-control, three sections):
//   1 Default      - basic au::ui::label/button/input/checkbox/slider + vbox/hbox factory tree.
//   2 Options      - remaining 9 factories: vbox, hbox, stack, grid, scroll, lazy_list, lazy_row, bottom_nav_bar,
//   make_add. 3 Combinations - build a mini screen combining hbox/vbox/grid/stack/scroll/lazy_list/bottom_nav_bar and
//   dump_tree_rich.
#include <algorithm>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "aurora/ui/factories.h"
#include "demo_common.h"

namespace {

const auto AURORA_DUMMY_ICON = [](au::Painter &p, const au::Rect &r, bool selected) {
    p.fill_rounded_rect(r, 4.0F, selected ? pal::AURORA_PRIMARY : pal::AURORA_MUTED);
};

auto nav_item(const std::string &label) -> au::BottomNavItem {
    au::BottomNavItem item;
    item.icon = AURORA_DUMMY_ICON;
    item.label = label;
    item.key = label;
    return item;
}

}  // namespace

// NOLINTNEXTLINE(bugprone-exception-escape)
auto main() -> int {
    // 1 Default
    au::Column def_root;
    au::ui::label(def_root, "1 Default - au::ui factories create widgets directly in a parent Container");
    auto *box = au::ui::vbox(def_root);
    auto *line = au::ui::hbox(*box);
    au::ui::label(*line, "hbox: label + button + checkbox");
    au::ui::button(*line, "Factory Button");
    au::ui::checkbox(*line, true);
    au::ui::input(*box, "input factory value");
    au::ui::slider(*box, 0.4);
    au::Node default_body = au::Node{std::make_shared<au::Column>(std::move(def_root))};

    // 2 Options
    std::vector<au::Node> props;
    props.push_back(demo_prop_label("2 Options - remaining 9 factories from include/aurora/ui/factories.h"));
    props.emplace_back(
        au::Text{"make_add<T>(parent, args...) -> T* : base helper of every factory; constructs widget in place into "
                 "parent Container and returns raw non-owning pointer (parent owns it)"});
    props.emplace_back(
        au::Text{"vbox(parent, ColumnProps={}) -> Column* vertical container; hbox(parent, RowProps={}) -> Row* "
                 "horizontal container; both return raw pointer for further chained factory calls"});
    props.emplace_back(au::Text{
        "stack(parent, Alignment=TopLeft) -> Stack* layers children on top of each other with alignment; grid(parent, "
        "GridProps{columns, gap}) -> Grid*; scroll(parent, Node child, ScrollProps={}) -> Scroll*"});
    props.emplace_back(
        au::Text{"lazy_list(parent, count, LazyList::ItemBuilder, item_extent=48) -> LazyList* / lazy_list(parent, "
                 "LazyListProps) ; builder(index)->Node only materializes visible rows"});
    props.emplace_back(
        au::Text{"lazy_row(parent, count, LazyRow::ItemBuilder, item_extent=96) -> LazyRow* / lazy_row(parent, "
                 "LazyRowProps); horizontal lazy list"});
    props.emplace_back(
        au::Text{"bottom_nav_bar(parent, vector<BottomNavItem>, BottomNavBarProps={}) -> BottomNavBar*; items have "
                 "icon Painter callback + label + optional stable key (BottomNavItem::localized)"});
    {
        au::Column live;
        au::ui::label(live,
                      "Live factory results below (created via "
                      "au::ui::vbox/hbox/stack/grid/scroll/lazy_list/lazy_row/bottom_nav_bar):");
        auto *v = au::ui::vbox(live);
        auto *h = au::ui::hbox(*v);
        au::ui::label(*h, "vbox->hbox child A");
        au::ui::label(*h, "child B");
        auto *st = au::ui::stack(*v, au::Alignment::Center);
        au::ui::label(*st, "stack layer 1");
        au::ui::label(*st, "stack layer 2");
        auto *gr = au::ui::grid(*v, au::GridProps().set_columns(2));
        for (int i = 0; i < 4; ++i) {
            au::ui::label(*gr, "grid cell " + std::to_string(i));
        }
        auto *sc =
            au::ui::scroll(*v, au::Node{std::make_shared<au::Column>(au::Column{au::Text{"scroll content row"}})});
        (void)sc;
        auto *ll = au::ui::lazy_list(*v, 100, [](int i) -> au::Node {
            return au::Node{std::make_shared<au::Text>(au::Text{"lazy_list row " + std::to_string(i)})};
        });
        (void)ll;
        auto *lr = au::ui::lazy_row(*v, 20, [](int i) -> au::Node {
            return au::Node{std::make_shared<au::Text>(au::Text{"lazy_row col " + std::to_string(i)})};
        });
        (void)lr;
        auto *nav = au::ui::bottom_nav_bar(*v, {nav_item("Home"), nav_item("Search"), nav_item("Profile")});
        (void)nav;
        auto *added = au::ui::detail::make_add<au::Text>(
            live, au::TextProps().set_content("make_add<Text>(live, props) -> raw pointer"));
        if (added != nullptr) {
            added->set_accessibility_label("make_add probe");
        }
        props.emplace_back(au::Text{
            "live build: vbox/hbox/stack/grid(2 cols, 4 cells)/scroll/lazy_list(100)/lazy_row(20)/bottom_nav_bar(3 "
            "items)/make_add<Text> all constructed"});
        auto node = au::Node{std::make_shared<au::Column>(std::move(live))};
        props.emplace_back(au::Text{au::dump_tree_rich(node).substr(0, 300) + "..."});
    }
    auto props_body = demo_group(std::move(props), 4.0F);

    // 3 Combinations
    std::vector<au::Node> comb;
    comb.push_back(demo_prop_label("3 Combinations - mini screen assembling factories + rich dump observability"));
    {
        au::Column root;
        auto *top = au::ui::hbox(root);
        au::ui::label(*top, "Aurora Factory Screen");
        au::ui::button(*top, "Action");
        auto *mid = au::ui::hbox(root);
        auto *left = au::ui::vbox(*mid);
        auto *grid = au::ui::grid(*left, au::GridProps().set_columns(2));
        au::ui::label(*grid, "card 1");
        au::ui::label(*grid, "card 2");
        au::ui::label(*grid, "card 3");
        au::ui::label(*grid, "card 4");
        auto *list = au::ui::lazy_list(*left, 50, [](int i) -> au::Node {
            return au::Node{std::make_shared<au::Text>(au::Text{"feed item " + std::to_string(i)})};
        });
        (void)list;
        auto *right = au::ui::stack(*mid, au::Alignment::TopRight);
        au::ui::label(*right, "overlay badge");
        au::ui::bottom_nav_bar(root, {nav_item("Home"), nav_item("Feed"), nav_item("Me")});
        auto node = au::Node{std::make_shared<au::Column>(std::move(root))};
        const std::string rich = au::dump_tree_rich(node);
        comb.emplace_back(
            au::Text{"assembled hbox header + hbox(vbox(grid + lazy_list) + stack badge) + bottom_nav_bar"});
        comb.emplace_back(au::Text{"dump_tree_rich length=" + std::to_string(rich.size()) +
                                   " lines=" + std::to_string(1 + std::count(rich.begin(), rich.end(), '\n')) +
                                   " (AI-readable structural dump)"});
    }
    comb.emplace_back(
        au::Text{"Factory pattern: parents own children; raw pointers are for immediate configuration only, never "
                 "store across rebuilds. mix freely with au::Node{shared_ptr} declarative style."});

    return run_sections_demo(std::move(default_body), std::move(props_body), demo_group(std::move(comb), 5.0F),
                             "UI Factory More · Aurora Demo", 980.0F, 1080.0F, "ui_factory_more");
}
