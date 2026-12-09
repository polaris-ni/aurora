/// 测试类型: integration
/// 目标单元: include/aurora/widget/lazy_list.h（外部数据变更后的下一帧重排）、
///           include/aurora/window/window.h（待重排边界不得被空闲帧判据丢弃）
/// 测试说明: 复现「后台回投改 LazyList 数据后只上屏不重排」这一族缺陷：状态栏计数当帧已变、
///           列表仍停在旧行。用 HeadlessSurface + Window::present_root 驱动帧，判据取
///           `live_item_count()`（条目重建的可见结果）与探针控件的 `on_layout` 次数。

#include <memory>
#include <string>
#include <vector>

#include "aurora/aurora.h"
#include "framework/aurora_test.h"

namespace aurora::test_cases::itest_lazy_list_external_refresh {

namespace {

auto make_window(int w, int h) -> au::Window {
    auto surface = std::make_unique<au::HeadlessSurface>();
    (void)surface->begin_frame(w, h);
    return au::Window{std::move(surface)};
}

auto row_builder() -> au::LazyList::ItemBuilder {
    return [](int i) -> au::Node { return au::Node{std::make_shared<au::Text>("row " + std::to_string(i))}; };
}

/// 只数 `on_layout` 次数的探针：固定 0×0 尺寸（= 自身盒为空的重排边界）。
class LayoutProbe final : public aurora::Widget {
  public:
    int layouts = 0;

    [[nodiscard]] auto type_name() const -> const char * override { return "LayoutProbe"; }

  protected:
    auto on_layout(const aurora::Constraints &c, const aurora::BuildContext & /*ctx*/) -> aurora::Size override {
        ++layouts;
        return c.constrain(aurora::Size{.width = 0.0F, .height = 0.0F});
    }

    auto on_paint(aurora::Painter & /*p*/, const aurora::Rect & /*bounds*/, const aurora::BuildContext & /*ctx*/)
        -> void override {}
};

}  // namespace

AURORA_TEST_CASE(lazy_list_external_set_count_rebuilds_rows_next_frame) {
    auto list = std::make_shared<au::LazyList>(3, row_builder(), 40.0F);
    list->set_modifier(au::Modifier{}.expand());
    auto status = std::make_shared<au::Text>("3");
    status->height(au::Length::fixed(26.0F));
    auto col = std::make_shared<au::Column>(std::vector<au::Node>{au::Node{list}, au::Node{status}});
    col->set_main_axis_size(au::MainAxisSize::Max);
    au::Node root{col};

    au::Window win = make_window(600, 400);
    AURORA_TEST_CHECK(win.present_root(root).ok());
    AURORA_TEST_CHECK_EQ(list->live_item_count(), 3U);

    // 模拟后台回投到主线程：改总数 + 换 builder + 显式失效，全部在帧外发生。
    list->set_count(100);
    status->set_content("100");
    list->set_item_builder(row_builder());
    list->invalidate_items();

    AURORA_TEST_CHECK(win.present_root(root).ok());
    // 视口 374 + 预取 200 → 574/40 ≈ 15 行；判据取「远超旧的 3 行」而非钉死 15，
    // 预取档任何调整都不该让这条用例变成假红。
    AURORA_TEST_CHECK(list->live_item_count() >= 10U);
}

AURORA_TEST_CASE(lazy_list_external_set_count_zero_clears_rows_next_frame) {
    auto list = std::make_shared<au::LazyList>(6, row_builder(), 40.0F);
    list->set_modifier(au::Modifier{}.expand());
    auto col = std::make_shared<au::Column>(std::vector<au::Node>{au::Node{list}});
    col->set_main_axis_size(au::MainAxisSize::Max);
    au::Node root{col};

    au::Window win = make_window(600, 400);
    AURORA_TEST_CHECK(win.present_root(root).ok());
    AURORA_TEST_CHECK_EQ(list->live_item_count(), 6U);

    list->set_count(0);
    list->invalidate_items();
    AURORA_TEST_CHECK(win.present_root(root).ok());
    AURORA_TEST_CHECK_EQ(list->live_item_count(), 0U);
}

AURORA_TEST_CASE(sibling_layout_dirty_does_not_swallow_registered_boundary) {
    // 同一帧两处脏：列表换数据（重排边界，登记进 dirty_boundaries_）+ 状态栏文本布局脏
    // （非边界 → 走整树重排分支）。整树入口在「缓存有效的中间边界」处短路下探，
    // 列表这一支就整帧不被访问，随后 dirty_boundaries_ 被清空 —— 请求彻底丢失。
    auto list = std::make_shared<au::LazyList>(3, row_builder(), 40.0F);
    list->set_modifier(au::Modifier{}.expand());
    auto row = std::make_shared<au::Row>(std::vector<au::Node>{au::Node{list}});
    row->set_modifier(au::Modifier{}.expand());  // 中间边界：缓存命中时下探在此截断
    // 状态栏文本两轴都留 WrapContent：`is_relayout_boundary()` 见非 WrapContent 尺寸意图即判边界，
    // 一旦给它固定高度就会自己登记进 `dirty_boundaries_`、走局部分支，覆不到本例的整树路径。
    auto status = std::make_shared<au::Text>("3");
    auto col = std::make_shared<au::Column>(std::vector<au::Node>{au::Node{row}, au::Node{status}});
    col->set_main_axis_size(au::MainAxisSize::Max);
    au::Node root{col};

    au::Window win = make_window(600, 400);
    AURORA_TEST_CHECK(win.present_root(root).ok());
    AURORA_TEST_CHECK_EQ(list->live_item_count(), 3U);

    list->set_count(100);
    list->set_item_builder(row_builder());
    list->invalidate_items();
    status->set_content("100");
    status->mark_needs_layout();  // 非边界 origin ⇒ 整树重排分支

    AURORA_TEST_CHECK(win.present_root(root).ok());
    AURORA_TEST_CHECK(list->live_item_count() >= 10U);
}

AURORA_TEST_CASE(pending_boundary_relayout_survives_zero_dirty_rect) {
    // 边界重排请求的「绘制脏」可能为空（零尺寸控件 `dirty_bounds()` 是空盒，`dirty_.mark` 直接忽略），
    // 此时只剩 `dirty_boundaries_` 一处记账。帧调度若按「无绘制脏」判空闲，这次重排就被静默丢弃，
    // 要等下一次无关交互才生效——正是「改数据后计数变了、内容还是旧行」的形状之一。
    auto probe = std::make_shared<LayoutProbe>();
    probe->width(au::Length::fixed(0.0F));
    probe->height(au::Length::fixed(0.0F));
    auto col = std::make_shared<au::Column>(std::vector<au::Node>{au::Node{probe}});
    au::Node root{col};

    au::Window win = make_window(200, 120);
    AURORA_TEST_CHECK(win.present_root(root).ok());
    const int layouts_before = probe->layouts;
    AURORA_TEST_CHECK_EQ(layouts_before, 1);

    probe->mark_needs_layout();
    AURORA_TEST_CHECK_TRUE(win.has_pending_dirty());

    AURORA_TEST_CHECK(win.present_root(root).ok());
    AURORA_TEST_CHECK_EQ(probe->layouts, layouts_before + 1);
}

}  // namespace aurora::test_cases::itest_lazy_list_external_refresh
