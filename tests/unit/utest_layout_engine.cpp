/// 测试类型: unit
/// 目标单元: include/aurora/layout/layout_engine.h
/// 测试说明: 覆盖布局引擎三入口——layout 驱动父控件经 Node::set_bounds 落定子盒、layout_to_box 产出
/// LayoutBox 树、build_box 由已布局树收集几何（几何权威在 Node::bounds_，根由调用方定位）；
/// 并覆盖 Node / Widget 双形态根入口的逐盒等价性

#include <memory>

#include "aurora/aurora.h"
#include "aurora/layout/layout_engine.h"
#include "framework/aurora_test.h"

namespace aurora::test_cases::utest_layout_engine {

namespace {

auto box(float w, float h) -> Node {
    auto t = std::make_shared<Text>(".");
    t->width(px(w));
    t->height(px(h));
    return Node{t};
}

auto column_of_two() -> Node {
    auto col = std::make_shared<Column>();
    col->add(box(100.0F, 20.0F));
    col->add(box(100.0F, 20.0F));
    return Node{col};
}

auto fixed_constraints(float max_w = 300.0F, float max_h = 100.0F) -> Constraints {
    return Constraints{.min = Size{.width = 0.0F, .height = 0.0F}, .max = Size{.width = max_w, .height = max_h}};
}

}  // namespace

AURORA_TEST_CASE(layout_places_children_bounds_via_parent) {
    // 几何权威收敛在 Node::bounds_：布局后子盒由父控件（Column）写入，含真实 origin。
    Node root = column_of_two();
    LayoutEngine::layout(root.widget(), fixed_constraints());

    const auto &kids = root.widget().child_nodes();
    AURORA_TEST_REQUIRE_EQ(kids.size(), 2U);
    const Rect &first = kids[0].bounds();
    const Rect &second = kids[1].bounds();
    AURORA_TEST_CHECK_NEAR(first.origin.x, 0.0F, 1e-4F);
    AURORA_TEST_CHECK_NEAR(first.origin.y, 0.0F, 1e-4F);
    AURORA_TEST_CHECK_NEAR(first.size.width, 100.0F, 1e-4F);
    AURORA_TEST_CHECK_NEAR(second.origin.y, 20.0F, 1e-4F);
    AURORA_TEST_CHECK_NEAR(second.size.height, 20.0F, 1e-4F);
}

AURORA_TEST_CASE(layout_to_box_produces_geometry_tree) {
    Node root = column_of_two();
    // 根节点没有父级：渲染管线由调用方对根定位（此处模拟之），子级由布局写入。
    root.set_bounds(Rect{.origin = Point{.x = 0.0F, .y = 0.0F}, .size = Size{.width = 100.0F, .height = 40.0F}});

    const LayoutBox tree = LayoutEngine::layout_to_box(root, fixed_constraints());

    AURORA_TEST_CHECK_NEAR(tree.rect.size.width, 100.0F, 1e-4F);
    AURORA_TEST_CHECK_NEAR(tree.rect.size.height, 40.0F, 1e-4F);
    AURORA_TEST_REQUIRE_EQ(tree.children.size(), 2U);
    AURORA_TEST_CHECK_NEAR(tree.children[0].rect.origin.y, 0.0F, 1e-4F);
    AURORA_TEST_CHECK_NEAR(tree.children[1].rect.origin.y, 20.0F, 1e-4F);
    AURORA_TEST_CHECK_NEAR(tree.children[1].rect.size.width, 100.0F, 1e-4F);
    AURORA_TEST_CHECK_TRUE(tree.children[0].children.empty());
}

AURORA_TEST_CASE(build_box_collects_after_layout_without_relayout) {
    auto col = std::make_shared<Column>();
    col->add(box(80.0F, 30.0F));
    Node root{col};

    LayoutEngine::layout(root.widget(), fixed_constraints());
    root.set_bounds(Rect{.origin = Point{.x = 0.0F, .y = 0.0F}, .size = Size{.width = 80.0F, .height = 30.0F}});
    const LayoutBox tree = LayoutEngine::build_box(root);

    // build_box 只收集不布局：几何与布局结果一致。
    AURORA_TEST_CHECK_NEAR(tree.rect.size.width, 80.0F, 1e-4F);
    AURORA_TEST_REQUIRE_EQ(tree.children.size(), 1U);
    AURORA_TEST_CHECK_NEAR(tree.children[0].rect.size.width, 80.0F, 1e-4F);
    AURORA_TEST_CHECK_NEAR(tree.children[0].rect.origin.y, 0.0F, 1e-4F);
}

AURORA_TEST_CASE(size_intent_change_signals_parent_for_relayout) {
    // 定尺寸控件（width 为 Fixed）天然满足 is_relayout_boundary()：其**内部内容**变化无需
    // 父侧重排。但**尺寸意图本身**变化会改变父分给它的盒，必须让父侧重排——否则父侧 Node 几何
    // 停留旧值（`window_bounds()` 读到过期盒，原生子视图几何据此下发即不跟随）。
    // 判据：子树脏汇聚回调须以**父（Column）**为 origin 触发一次布局脏；若只以子控件为 origin
    // （boundary 短路吞掉了父侧失效），即回归。
    // 本用例即「boundary 祖先重排传播」的现役覆盖，勿再以「缺单测」为由另起一条。
    auto col = std::make_shared<Column>();
    auto child = std::make_shared<Text>("x");
    child->width(px(50.0F));
    child->height(px(20.0F));
    col->add(Node{child});
    Node root{col};
    LayoutEngine::layout(root.widget(), fixed_constraints());

    AURORA_TEST_CHECK_TRUE(child->is_relayout_boundary());  // 前提：定尺寸 ⇒ 重排边界

    bool parent_signalled = false;
    root.widget().on_subtree_dirty = [&parent_signalled, &col](Widget &origin, bool layout) -> void {
        if (layout && &origin == col.get()) {
            parent_signalled = true;
        }
    };

    child->width(px(120.0F));  // 改尺寸意图

    AURORA_TEST_CHECK_TRUE(parent_signalled);
}

AURORA_TEST_CASE(node_root_layout_matches_widget_root_layout) {
    // 统一入口：layout 对 Node& 与 Widget& 两种根形态驱动同一布局，子盒几何逐项一致。
    Node node_root = column_of_two();
    LayoutEngine::layout(node_root, fixed_constraints());

    auto col = std::make_shared<Column>();
    col->add(box(100.0F, 20.0F));
    col->add(box(100.0F, 20.0F));
    LayoutEngine::layout(*col, fixed_constraints());

    const auto &a = node_root.widget().child_nodes();
    const auto &b = col->child_nodes();
    AURORA_TEST_REQUIRE_EQ(a.size(), b.size());
    AURORA_TEST_REQUIRE_EQ(a.size(), 2U);
    for (std::size_t i = 0; i < a.size(); ++i) {
        AURORA_TEST_CHECK_NEAR(a[i].bounds().origin.x, b[i].bounds().origin.x, 1e-4F);
        AURORA_TEST_CHECK_NEAR(a[i].bounds().origin.y, b[i].bounds().origin.y, 1e-4F);
        AURORA_TEST_CHECK_NEAR(a[i].bounds().size.width, b[i].bounds().size.width, 1e-4F);
        AURORA_TEST_CHECK_NEAR(a[i].bounds().size.height, b[i].bounds().size.height, 1e-4F);
    }
    AURORA_TEST_CHECK_NEAR(node_root.widget().child_nodes()[1].bounds().origin.y, 20.0F, 1e-4F);
}

AURORA_TEST_CASE(widget_root_box_entries_match_node_root_box_entries) {
    // 统一入口：layout_to_box / build_box 对 Widget& 与 Node& 产出同形几何树。
    // Node 根由调用方定位为 (0,0,100x40)，与 Widget 根布局后的 size() 同口径。
    Node node_root = column_of_two();
    node_root.set_bounds(Rect{.origin = Point{.x = 0.0F, .y = 0.0F}, .size = Size{.width = 100.0F, .height = 40.0F}});
    const LayoutBox node_tree = LayoutEngine::layout_to_box(node_root, fixed_constraints());

    auto col = std::make_shared<Column>();
    col->add(box(100.0F, 20.0F));
    col->add(box(100.0F, 20.0F));
    const LayoutBox widget_tree = LayoutEngine::layout_to_box(*col, fixed_constraints());

    AURORA_TEST_CHECK_NEAR(widget_tree.rect.origin.x, 0.0F, 1e-4F);
    AURORA_TEST_CHECK_NEAR(widget_tree.rect.origin.y, 0.0F, 1e-4F);
    AURORA_TEST_CHECK_NEAR(widget_tree.rect.size.width, node_tree.rect.size.width, 1e-4F);
    AURORA_TEST_CHECK_NEAR(widget_tree.rect.size.height, node_tree.rect.size.height, 1e-4F);
    AURORA_TEST_REQUIRE_EQ(widget_tree.children.size(), node_tree.children.size());
    AURORA_TEST_REQUIRE_EQ(widget_tree.children.size(), 2U);
    for (std::size_t i = 0; i < widget_tree.children.size(); ++i) {
        AURORA_TEST_CHECK_NEAR(widget_tree.children[i].rect.origin.x, node_tree.children[i].rect.origin.x, 1e-4F);
        AURORA_TEST_CHECK_NEAR(widget_tree.children[i].rect.origin.y, node_tree.children[i].rect.origin.y, 1e-4F);
        AURORA_TEST_CHECK_NEAR(widget_tree.children[i].rect.size.width, node_tree.children[i].rect.size.width, 1e-4F);
        AURORA_TEST_CHECK_NEAR(widget_tree.children[i].rect.size.height, node_tree.children[i].rect.size.height, 1e-4F);
    }

    // build_box 两种根形态：Widget 根取 (0,0)+size，Node 根取 bounds，同尺寸输入下逐盒一致。
    const LayoutBox node_built = LayoutEngine::build_box(node_root);
    const LayoutBox widget_built = LayoutEngine::build_box(*col);
    AURORA_TEST_CHECK_NEAR(widget_built.rect.size.width, node_built.rect.size.width, 1e-4F);
    AURORA_TEST_CHECK_NEAR(widget_built.rect.size.height, node_built.rect.size.height, 1e-4F);
    AURORA_TEST_REQUIRE_EQ(widget_built.children.size(), node_built.children.size());
    AURORA_TEST_REQUIRE_EQ(widget_built.children.size(), 2U);
    AURORA_TEST_CHECK_NEAR(widget_built.children[1].rect.origin.y, node_built.children[1].rect.origin.y, 1e-4F);
    AURORA_TEST_CHECK_NEAR(widget_built.children[1].rect.size.width, node_built.children[1].rect.size.width, 1e-4F);
}

}  // namespace aurora::test_cases::utest_layout_engine
