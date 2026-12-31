/// 测试类型: integration
/// 目标单元: include/aurora/widget/dialog.h（可见态与焦点作用域）、include/aurora/event/focus.h
///            （按根权威实例解析）、src/aurora/app/window_host.cpp（宿主登记）
/// 测试说明: 覆盖「可见态切换必须重绘」与「派发栈外开合必须压/弹宿主自己的作用域栈」两条契约。
///           前者用 HeadlessSurface 设备像素判定：关闭帧的窗口中心区必须全透明（基内容只在左上角），
///           打开帧被遮罩整片盖住（全不透明），关闭帧必须逐字节回到打开前的样子——只标布局脏、
///           不标绘制脏时，第二、三次开合会在这条路径上重放旧显示列表。
///           后者用 `Application` + headless Window 断言：主队列回调/异步结果回投里调 `show()`
///           解析到的焦点管理器必须是宿主那一份（`app.focus()`），否则压栈压到兜底实例上，
///           派发器遍历的仍是宿主栈，焦点陷阱对键盘无效（缺口 AI-010 的真实根因）。

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <utility>
#include <vector>

#include "aurora/aurora.h"
#include "framework/aurora_test.h"

namespace aurora::test_cases::itest_dialog_visibility {

namespace {

/// @brief 中心取样矩形（相对图像中心的半宽 / 半高，单位像素）。
/// @return 半宽 / 半高；取函数形态而非命名空间级常量，命名规则只约束全局常量的 CASE。
constexpr auto center_half_w() -> int { return 30; }
constexpr auto center_half_h() -> int { return 20; }

// HeadlessSurface 尺寸由首次 begin_frame 确立（无头后端随库恒编入）。
auto make_window(int w, int h) -> au::Window {
    auto surface = std::make_unique<au::HeadlessSurface>();
    (void)surface->begin_frame(w, h);
    return au::Window{std::move(surface)};
}

/// @brief 取一帧设备像素快照（`Surface::data()` 是裸指针，转成可安全索引的容器）。
/// @param src 设备像素缓冲（RGBA 紧凑排布）。
/// @param n 字节数。
/// @return 快照副本。
auto copy_pixels(const std::uint8_t *src, size_t n) -> std::vector<std::uint8_t> {
    std::vector<std::uint8_t> out(n);
    if (src != nullptr) {
        std::memcpy(out.data(), src, n);
    }
    return out;
}

/// @brief 统计窗口中心矩形内已落墨的像素数（alpha > 0；直 alpha 语义下遮罩半透明也计入，
///        关闭帧该区应全透明）。
/// @param px 整帧 RGBA 快照。
/// @param w 图像宽。
/// @param h 图像高。
/// @return 中心取样区内 `alpha != 0` 的像素个数。
auto painted_pixels_at_center(const std::vector<std::uint8_t> &px, int w, int h) -> size_t {
    size_t n = 0;
    for (int y = (h / 2) - center_half_h(); y < (h / 2) + center_half_h(); ++y) {
        for (int x = (w / 2) - center_half_w(); x < (w / 2) + center_half_w(); ++x) {
            const size_t i = ((static_cast<size_t>(y) * static_cast<size_t>(w)) + static_cast<size_t>(x)) * 4U;
            if (px.at(i + 3U) != 0U) {
                ++n;
            }
        }
    }
    return n;
}

/// @brief 取中心矩形的原始字节（用于「关闭后逐字节回到打开前」的判定）。
auto center_bytes(const std::vector<std::uint8_t> &px, int w, int h) -> std::vector<std::uint8_t> {
    std::vector<std::uint8_t> out;
    out.reserve(static_cast<size_t>(center_half_w()) * static_cast<size_t>(center_half_h()) * 16U);
    for (int y = (h / 2) - center_half_h(); y < (h / 2) + center_half_h(); ++y) {
        for (int x = (w / 2) - center_half_w(); x < (w / 2) + center_half_w(); ++x) {
            const size_t i = ((static_cast<size_t>(y) * static_cast<size_t>(w)) + static_cast<size_t>(x)) * 4U;
            for (std::size_t c = 0; c < 4U; ++c) {
                out.push_back(px.at(i + c));
            }
        }
    }
    return out;
}

/// @brief 组装「基内容 + 一个 Dialog 浮层」的场景根（AuroraZip 的实际装配形态）。
///
/// 句柄全是**非拥有**裸指针：树由 `root` 单一持有。测试侧再各留一份 shared_ptr 会让子树活过
/// 布局父的析构（宿主拆壳时把「子控件仍存活」的 WRN 打出来，严格模式下即致命）。
struct DialogScene {
    au::Node root;
    au::OverlayHost *host = nullptr;
    au::Dialog *dialog = nullptr;
    au::Button *ok = nullptr;
};

auto make_dialog_scene() -> DialogScene {
    auto ok = std::make_shared<au::Button>("OK");
    auto dialog = std::make_shared<au::Dialog>(au::Node{std::static_pointer_cast<au::Widget>(ok)});
    dialog->set_modifier(au::Modifier{}.expand());
    auto host = std::make_shared<au::OverlayHost>(au::Node{std::make_shared<au::Button>("base")});
    host->set_modifier(au::Modifier{}.expand());
    (void)host->add_overlay(au::Node{std::static_pointer_cast<au::Widget>(dialog)});
    DialogScene scene{.root = au::Node{std::static_pointer_cast<au::Widget>(host)},
                      .host = host.get(),
                      .dialog = dialog.get(),
                      .ok = ok.get()};
    return scene;  // 局部 shared_ptr 出作用域，所有权唯一落到 root
}

}  // namespace

AURORA_TEST_CASE(visibility_flip_repaints_the_next_frame) {
    constexpr int w = 240;
    constexpr int h = 180;
    constexpr size_t frame_bytes = static_cast<size_t>(w) * static_cast<size_t>(h) * 4U;
    constexpr size_t center_pixel_count =
        static_cast<size_t>(center_half_w()) * 2U * static_cast<size_t>(center_half_h()) * 2U;

    auto win = make_window(w, h);
    auto scene = make_dialog_scene();

    // 帧 1：关闭态。基内容是左上角的 intrinsic 尺寸按钮，中心区必须全透明。
    AURORA_TEST_CHECK(win.present_root(scene.root).ok());
    auto const &hs = dynamic_cast<au::HeadlessSurface &>(win.surface());
    const auto closed_frame = copy_pixels(hs.data(), frame_bytes);
    AURORA_TEST_CHECK_EQ(painted_pixels_at_center(closed_frame, w, h), 0U);
    const auto closed_center = center_bytes(closed_frame, w, h);

    // 帧 2：`show()` 后只发生「开」这一次可见态切换，本帧必须整片落遮罩。
    scene.dialog->show();
    AURORA_TEST_CHECK_TRUE(scene.dialog->is_open());
    AURORA_TEST_CHECK(win.present_root(scene.root).ok());
    const auto open_frame = copy_pixels(hs.data(), frame_bytes);
    AURORA_TEST_CHECK_EQ(painted_pixels_at_center(open_frame, w, h), center_pixel_count);

    // 帧 3：`close()` 后必须逐字节回到关闭态，不留遮罩残影。
    scene.dialog->close();
    AURORA_TEST_CHECK_FALSE(scene.dialog->is_open());
    AURORA_TEST_CHECK(win.present_root(scene.root).ok());
    const auto closed_again = copy_pixels(hs.data(), frame_bytes);
    AURORA_TEST_CHECK_EQ(painted_pixels_at_center(closed_again, w, h), 0U);
    AURORA_TEST_CHECK(center_bytes(closed_again, w, h) == closed_center);

    // 帧 4/5：再开再关一次，确认不是「只有第一次切换生效」。
    scene.dialog->show();
    AURORA_TEST_CHECK(win.present_root(scene.root).ok());
    AURORA_TEST_CHECK_EQ(painted_pixels_at_center(copy_pixels(hs.data(), frame_bytes), w, h), center_pixel_count);
    scene.dialog->close();
    AURORA_TEST_CHECK(win.present_root(scene.root).ok());
    AURORA_TEST_CHECK(center_bytes(copy_pixels(hs.data(), frame_bytes), w, h) == closed_center);
}

AURORA_TEST_CASE(show_outside_dispatch_uses_the_host_focus_manager) {
    constexpr float win_w = 240.0F;
    constexpr float win_h = 180.0F;

    au::HeadlessOptions opts;
    opts.title = "dialog-focus-scope";
    opts.size = au::Size{.width = win_w, .height = win_h};
    opts.power_saving = false;  // 无 OS 等待通道：忙轮询，帧数确定
    opts.max_frames = 2;  // 帧 1 挂载，帧 2 完成布局（layout_parent 在布局入口设置）
    auto window = au::create_window(opts);
    AURORA_TEST_REQUIRE_TRUE(static_cast<bool>(window));

    auto scene = make_dialog_scene();
    au::Application app{au::Scene{scene.root}, std::move(window.value()), opts};
    app.run();

    AURORA_TEST_REQUIRE_TRUE(scene.dialog->layout_parent() != nullptr);
    // 派发栈外解析必须命中宿主那一份，而不是另建的兜底实例。
    AURORA_TEST_CHECK_EQ(au::resolve_focus_manager(*scene.dialog), &app.focus());
    AURORA_TEST_CHECK_EQ(app.focus().scope_depth(), 0U);

    // 主队列回调 / 异步结果回投的真实形态：无派发栈时开弹窗。
    scene.dialog->show();
    AURORA_TEST_CHECK_TRUE(scene.dialog->is_open());
    AURORA_TEST_CHECK_EQ(app.focus().scope_depth(), 1U);  // 宿主栈真的被压了一帧
    AURORA_TEST_CHECK_TRUE(app.focus().focused() != nullptr);  // 焦点自动移入内容
    AURORA_TEST_CHECK_TRUE(app.focus().has_focus(scene.ok));  // 落在弹窗内首个可聚焦控件

    scene.dialog->close();
    AURORA_TEST_CHECK_FALSE(scene.dialog->is_open());
    AURORA_TEST_CHECK_EQ(app.focus().scope_depth(), 0U);

    // 关掉后焦点作用域不残留，Tab 序回到整棵树（焦点可被清空或回落，均不为弹窗子树）。
    AURORA_TEST_CHECK_FALSE(app.focus().has_focus(scene.ok));
}

AURORA_TEST_CASE(unmounted_dialog_show_does_not_push_a_scope) {
    // 未入树（无布局父）时 `show()` 只置位：压到兜底实例上只会留下一段无人弹的栈帧，
    // 等它挂载后宿主那份栈里仍没有这一帧，焦点陷阱形同没开。
    auto dialog = std::make_shared<au::Dialog>(au::Node{std::make_shared<au::Button>("OK")});
    dialog->show();
    AURORA_TEST_CHECK_TRUE(dialog->is_open());
    dialog->close();  // 未压过栈 ⇒ 只置位，不得去弹别人的
    AURORA_TEST_CHECK_FALSE(dialog->is_open());
}

}  // namespace aurora::test_cases::itest_dialog_visibility
