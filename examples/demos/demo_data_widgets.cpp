// DataTable / TreeView / ListView data widgets demo (three sections, each widget has its own subsection):
//   1 Default    - original DataTable + TreeView + ListView block preserved.
//   2 Properties - DataTable: columns/row_count/selected_row/sort_column + set_rows;
//                  TreeView: selected_row/visible_count + roots()/toggle();
//                  ListView: items/multi_select + append/remove/select/clear_selection/selection/is_selected.
//   3 Linkages   - per widget sort+select stage, row refresh, column widths;
//                  tree visible index/select/toggle/depth; list single-vs-multi, remove index shift, master-detail.
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "demo_common.h"

namespace {

auto table_node(std::vector<au::DataColumn> cols, std::vector<std::vector<std::string>> rows)
    -> std::shared_ptr<au::DataTable> {
    auto t = std::make_shared<au::DataTable>(std::move(cols), std::move(rows));
    t->set_modifier(au::Modifier{}.width(440.0F));
    return t;
}

auto list_node(std::vector<std::string> items, bool multi) -> std::shared_ptr<au::ListView> {
    auto l = std::make_shared<au::ListView>(std::move(items), multi);
    l->set_modifier(
        au::Modifier{}.width(200.0F).height(120.0F).background(pal::AURORA_SURFACE).border(1.0F, pal::AURORA_BORDER));
    return l;
}

auto join_ints(const std::vector<int> &v) -> std::string {
    std::string out = "[";
    for (std::size_t i = 0; i < v.size(); ++i) {
        if (i > 0) {
            out += ",";
        }
        out += std::to_string(v[i]);
    }
    return out + "]";
}

}  // namespace

// NOLINTNEXTLINE(bugprone-exception-escape)
auto main() -> int {
    // 1 Default: original DataTable / TreeView / ListView block preserved.
    std::vector<au::DataColumn> cols;
    cols.push_back(au::DataColumn{.label = "Name", .width = 100.0F, .sortable = true});
    cols.push_back(au::DataColumn{.label = "Age", .width = 60.0F, .sortable = true});
    au::DataTable table{std::move(cols), {{"Alice", "30"}, {"Bob", "25"}, {"Carol", "35"}}};
    table.set_on_select([](int r) -> void { AURORA_LOG_INFO("demo", "Selected row: ", r); });
    au::TreeItem src;
    src.label = "src";
    src.expanded = true;
    au::TreeItem widgets;
    widgets.label = "widgets";
    widgets.children.push_back(au::TreeItem{.label = "button.h"});
    widgets.children.push_back(au::TreeItem{.label = "text.h"});
    src.children.push_back(std::move(widgets));
    src.children.push_back(au::TreeItem{.label = "main.cpp"});
    std::vector<au::TreeItem> roots;
    roots.push_back(std::move(src));
    au::TreeView tree{std::move(roots)};
    au::ListView list{std::vector<std::string>{"Alpha", "Beta", "Gamma"}, true};
    au::Column default_col{GradientTitle{"DataTable / TreeView / ListView"}, gap(12), std::move(table), gap(12),
                           au::Row{std::move(tree), std::move(list)}};
    au::Node default_body = std::move(default_col);

    // 2 Properties.
    std::vector<au::Node> props;
    // DataTable.
    props.push_back(
        demo_prop_label("DataTable.columns: ctor vector<DataColumn>{label, width, sortable}; no set_columns"));
    auto t_widths =
        table_node({au::DataColumn{.label = "Narrow", .width = 60.0F, .sortable = false},
                    au::DataColumn{.label = "Wide", .width = 220.0F, .sortable = true}},
                   {{"alpha", "long cell text that may wrap or clip inside fixed column width"}, {"beta", "short"}});
    props.push_back(demo_prop_specimen(
        "DataTable columns width 60 / 220 and sortable false / true; row_count derived = 2", au::Node{t_widths}));
    auto t_selected = table_node({au::DataColumn{.label = "Item", .width = 160.0F, .sortable = true},
                                  au::DataColumn{.label = "Qty", .width = 80.0F, .sortable = true}},
                                 {{"Pen", "4"}, {"Book", "12"}, {"Lamp", "2"}});
    t_selected->select_row(1);
    props.push_back(demo_prop_specimen(
        "DataTable selected_row via select_row(1) / selected_row() State<int>; sort_column via sort_by(1)",
        au::Node{t_selected}));
    // TreeView.
    au::TreeItem root2;
    root2.label = "root-expanded";
    root2.expanded = true;
    root2.children.push_back(au::TreeItem{.label = "child-a"});
    root2.children.push_back(au::TreeItem{.label = "child-b"});
    au::TreeItem collapsed;
    collapsed.label = "root-collapsed";
    collapsed.expanded = false;
    collapsed.children.push_back(au::TreeItem{.label = "hidden-child"});
    auto tv = std::make_shared<au::TreeView>(std::vector<au::TreeItem>{root2, collapsed});
    props.push_back(
        demo_prop_specimen("TreeView visible_count: expanded root (3 rows) + collapsed root (1 row) => 4 visible; "
                           "selected_row via select()",
                           au::Node{tv}));
    // ListView.
    auto l_single = list_node({"One", "Two", "Three"}, false);
    l_single->select(1);
    auto l_multi = list_node({"One", "Two", "Three"}, true);
    l_multi->select(0);
    l_multi->select(2);
    props.emplace_back(au::Row{
        demo_prop_specimen("ListView multi_select=false, select(1) => selection [1]", au::Node{l_single}),
        demo_prop_specimen("ListView multi_select=true, select(0)+select(2); append/remove/clear_selection available",
                           au::Node{l_multi})});
    au::Node props_body = demo_group(std::move(props), 6.0F);

    // 3 Linkages: DataTable sort + select + rows refresh.
    auto sort_label =
        std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"sort column: none | selected row: none"});
    auto sort_table = table_node({au::DataColumn{.label = "Name", .width = 140.0F, .sortable = true},
                                  au::DataColumn{.label = "Score", .width = 90.0F, .sortable = true}},
                                 {{"Alice", "90"}, {"Bob", "25"}, {"Carol", "70"}, {"Dan", "50"}});
    sort_table->set_on_sort([sort_label](int col, au::SortOrder order) -> void {
        sort_label->set(au::LocalizedString{"on_sort col=" + std::to_string(col) + " order=" +
                                            (order == au::SortOrder::Ascending
                                                 ? "Ascending"
                                                 : (order == au::SortOrder::Descending ? "Descending" : "None"))});
    });
    sort_table->set_on_select([sort_label](int row) -> void {
        sort_label->set(au::LocalizedString{"on_select row=" + std::to_string(row)});
    });
    auto sort_btn = std::make_shared<au::Button>(au::ButtonProps().set_label("sort_by(1)"));
    sort_btn->on_click = [sort_table]() -> void { sort_table->sort_by(1); };
    auto select_btn = std::make_shared<au::Button>(au::ButtonProps().set_label("select_row(2)"));
    select_btn->on_click = [sort_table]() -> void { sort_table->select_row(2); };
    auto rows_label = std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"row_count = 4"});
    auto add_rows = std::make_shared<au::Button>(au::ButtonProps().set_label("append 3 rows via set_rows"));
    add_rows->on_click = [sort_table, rows_label]() -> void {
        auto rows =
            std::vector<std::vector<std::string>>{{"Alice", "90"}, {"Bob", "25"},   {"Carol", "70"}, {"Dan", "50"},
                                                  {"Eve", "66"},   {"Frank", "81"}, {"Grace", "47"}};
        sort_table->set_rows(rows);
        rows_label->set(au::LocalizedString{"row_count = " + std::to_string(sort_table->row_count()) + " (set_rows)"});
    };
    auto reset_rows = std::make_shared<au::Button>(au::ButtonProps().set_label("reset 3 rows via set_rows"));
    reset_rows->on_click = [sort_table, rows_label]() -> void {
        sort_table->set_rows({{"A", "1"}, {"B", "2"}, {"C", "3"}});
        rows_label->set(au::LocalizedString{"row_count = " + std::to_string(sort_table->row_count()) + " (set_rows)"});
    };
    au::Node table_stage =
        demo_group({demo_prop_label("DataTable: sort_by / header click fires on_sort(col, SortOrder); select_row / row "
                                    "click fires on_select(row); set_rows updates row_count"),
                    au::Row{au::Node{sort_btn}, au::Node{select_btn}, au::Node{add_rows}, au::Node{reset_rows}},
                    au::Text{au::TextProps().set_content(*sort_label)},
                    au::Text{au::TextProps().set_content(*rows_label)}, au::Node{sort_table}},
                   5.0F);

    // TreeView.visible_count / selected_row / toggle + callbacks + depth.
    au::TreeItem a;
    a.label = "A (expanded)";
    a.expanded = true;
    a.children.push_back(au::TreeItem{.label = "A.1"});
    a.children.push_back(au::TreeItem{.label = "A.2"});
    au::TreeItem b;
    b.label = "B (collapsed)";
    b.children.push_back(au::TreeItem{.label = "B.1"});
    au::TreeItem c;
    c.label = "C (three levels)";
    c.expanded = true;
    au::TreeItem c1;
    c1.label = "C.1";
    c1.expanded = true;
    c1.children.push_back(au::TreeItem{.label = "C.1.1"});
    c.children.push_back(std::move(c1));
    auto live_tree = std::make_shared<au::TreeView>(std::vector<au::TreeItem>{a, b, c});
    auto tree_label =
        std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"visible_count=6 | selected_row=-1"});
    auto refresh_tree = [live_tree, tree_label](const std::string &extra) -> void {
        const int sel = live_tree->selected().get();
        const std::string label =
            sel >= 0 ? live_tree->visible_label(sel) + " depth=" + std::to_string(live_tree->visible_depth(sel))
                     : "none";
        tree_label->set(au::LocalizedString{"visible_count=" + std::to_string(live_tree->visible_count()) +
                                            " | selected_row=" + std::to_string(sel) + " | label=" + label + extra});
    };
    live_tree->set_on_select([refresh_tree](int row) -> void { refresh_tree(" | on_select=" + std::to_string(row)); });
    live_tree->set_on_toggle([refresh_tree](int row, bool expanded) -> void {
        refresh_tree(" | on_toggle=" + std::to_string(row) + "," + (expanded ? "true" : "false"));
    });
    auto sel_t = std::make_shared<au::Button>(au::ButtonProps().set_label("select(4)"));
    sel_t->on_click = [live_tree, refresh_tree]() -> void {
        live_tree->select(4);
        refresh_tree("");
    };
    auto tog_t = std::make_shared<au::Button>(au::ButtonProps().set_label("toggle(0)"));
    tog_t->on_click = [live_tree, refresh_tree]() -> void {
        live_tree->toggle(0);
        refresh_tree("");
    };
    live_tree->set_modifier(
        au::Modifier{}.width(380.0F).height(160.0F).background(pal::AURORA_SURFACE).border(1.0F, pal::AURORA_BORDER));
    au::Node tree_stage =
        demo_group({demo_prop_label("TreeView: visible_count changes when toggle collapses/expands; select(row) uses "
                                    "visible row index; on_select and on_toggle are separate callbacks"),
                    au::Row{au::Node{sel_t}, au::Node{tog_t}}, au::Text{au::TextProps().set_content(*tree_label)},
                    au::Node{live_tree}},
                   5.0F);

    // ListView: single vs multi, selection, remove shift, master-detail, on_remove.
    auto single = list_node({"Alpha", "Beta", "Gamma"}, false);
    auto multi = list_node({"Alpha", "Beta", "Gamma"}, true);
    auto sel_label = std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"single=[] | multi=[]"});
    std::function<void(const std::string &)> refresh_list = [single, multi,
                                                             sel_label](const std::string &extra) -> void {
        sel_label->set(au::LocalizedString{"single=" + join_ints(single->selection()) +
                                           " | multi=" + join_ints(multi->selection()) + extra});
    };
    single->set_on_select([refresh_list](int) -> void { refresh_list(""); });
    multi->set_on_select([refresh_list](int) -> void { refresh_list(""); });
    multi->set_on_remove([refresh_list](int row) -> void { refresh_list(" | on_remove=" + std::to_string(row)); });
    auto sel_row = std::make_shared<au::Button>(au::ButtonProps().set_label("multi.select(2)"));
    sel_row->on_click = [multi, refresh_list]() -> void {
        multi->select(2);
        refresh_list("");
    };
    auto rem0 = std::make_shared<au::Button>(au::ButtonProps().set_label("multi.remove(0)"));
    rem0->on_click = [multi, refresh_list]() -> void {
        multi->remove(0);
        refresh_list("");
    };
    au::Node list_stage =
        demo_group({demo_prop_label("ListView: single (multi_select=false) stays mutually exclusive, multi (true) "
                                    "accumulates selection(); remove(0) shifts selected indices"),
                    au::Row{demo_prop_specimen("multi_select=false", au::Node{single}),
                            demo_prop_specimen("multi_select=true", au::Node{multi})},
                    au::Row{au::Node{sel_row}, au::Node{rem0}}, au::Text{au::TextProps().set_content(*sel_label)}},
                   5.0F);

    // ListView master-detail.
    auto items_state = std::make_shared<au::State<std::vector<std::string>>>(std::vector<std::string>{
        "Alpha details: first item", "Beta details: second item", "Gamma details: third item"});
    auto detail = std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"selected detail: click a row"});
    auto master = list_node({"Alpha", "Beta", "Gamma"}, false);
    master->set_on_select([detail, items_state](int row) -> void {
        const auto &items = items_state->get();
        if (row >= 0 && static_cast<std::size_t>(row) < items.size()) {
            detail->set(au::LocalizedString{items[static_cast<std::size_t>(row)]});
        }
    });
    auto add_item = std::make_shared<au::Button>(au::ButtonProps().set_label("append \"Delta\""));
    add_item->on_click = [master, items_state, detail]() -> void {
        auto items = items_state->get();
        items.emplace_back("Delta details: newly appended item");
        items_state->set(items);
        master->append("Delta");
        detail->set(au::LocalizedString{"appended Delta; click it to view its detail"});
    };
    au::Node detail_stage =
        demo_group({demo_prop_label("master-detail: on_select writes row index and updates right detail card; "
                                    "append(adds item) then click new row to refresh detail"),
                    au::Row{demo_prop_specimen("ListView", au::Node{master}),
                            demo_group({au::Node{add_item}, au::Text{au::TextProps().set_content(*detail)}}, 4.0F)}},
                   5.0F);

    au::Node linkages_body = demo_group(
        {std::move(table_stage), std::move(tree_stage), std::move(list_stage), std::move(detail_stage)}, 12.0F);
    return run_sections_demo(std::move(default_body), std::move(props_body), std::move(linkages_body),
                             "DataWidgets · Aurora Demo", 560.0F, 480.0F, "data_widgets");
}
