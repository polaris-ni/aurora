// TitleBar demo (three sections, appended below original top TitleBar inside a bounded Scroll):
//   1 Default    - original Borderless window options, top TitleBar (title/subtitle/Settings action/custom snap
//   action),
//                  GradientTitle/Text and 720x480 window + headless build/demo_title_bar.png fallback preserved.
//   2 Properties - all 5 keys: height own property (28/56 dp via set_height, not base height), title only vs
//   title+subtitle,
//                  window_controls true vs false, snap_action_count derived 0 vs 2 (via add_snap_action), add_action
//                  extras.
//   3 Linkages   - linked TitleBar: toggle window_controls, height 28/56, long title/subtitle squeeze, add_action x N,
//                  add_snap_action x N with live derived counter; all standalone inside scroll (does not touch window
//                  top bar).
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "aurora/widget/title_bar.h"
#include "demo_common.h"

namespace {

auto sample_titlebar(const std::string &title, const std::string &subtitle, float height, bool controls, int actions,
                     int snaps) -> std::shared_ptr<au::TitleBar> {
    auto tb = std::make_shared<au::TitleBar>();
    tb->set_title(title);
    if (!subtitle.empty()) {
        tb->set_subtitle(subtitle);
    }
    tb->set_height(height);
    tb->set_window_controls(controls);
    for (int i = 0; i < actions; ++i) {
        tb->add_action(au::TitleBarAction{.label = "Action " + std::to_string(i + 1), .on_click = []() -> void {}});
    }
    for (int i = 0; i < snaps; ++i) {
        tb->add_snap_action(au::TitleBarAction{.label = "Snap " + std::to_string(i + 1), .on_click = []() -> void {}});
    }
    tb->set_modifier(au::Modifier{}.width(680.0F));
    return tb;
}

}  // namespace

// NOLINTNEXTLINE(bugprone-exception-escape)
auto main() -> int {
    au::enable_dpi_awareness();
    au::init_console();

    constexpr float w = 720.0F;
    constexpr float h = 480.0F;

    // 1 Default: original top TitleBar preserved at the top of the root Column.
    au::TitleBar titlebar;
    titlebar.set_title("Aurora TitleBar Demo")
        .set_subtitle("Borderless + WindowChrome")
        .add_action({.label = "Settings", .on_click = []() -> void { AURORA_LOG_INFO("demo", "settings clicked"); }})
        .add_snap_action({.label = "Left half screen (custom)",
                          .on_click = []() -> void { AURORA_LOG_INFO("demo", "custom snap action"); }});

    // 2 Properties.
    std::vector<au::Node> props;
    props.push_back(
        demo_prop_label("2 Properties - TitleBar.height is own property (not base height): set_height 28 vs 56 dp"));
    props.push_back(
        demo_prop_specimen("height=28, title only", au::Node{sample_titlebar("Short bar", "", 28.0F, true, 0, 0)}));
    props.push_back(demo_prop_specimen("height=56, title + subtitle",
                                       au::Node{sample_titlebar("Tall bar", "secondary subtitle", 56.0F, true, 0, 0)}));
    props.push_back(demo_prop_label("window_controls: true (min/max/close drawn at right) vs false (hidden)"));
    props.push_back(
        demo_prop_specimen("window_controls=true, 2 actions",
                           au::Node{sample_titlebar("With controls", "two action buttons", 36.0F, true, 2, 0)}));
    props.push_back(demo_prop_specimen("window_controls=false, 1 action",
                                       au::Node{sample_titlebar("No controls", "", 36.0F, false, 1, 0)}));
    props.push_back(demo_prop_label(
        "snap_action_count (derived read-only from add_snap_action calls): 0 snaps vs 2 snaps (readout labels below)"));
    auto tb0 = sample_titlebar("Snap count 0", "", 36.0F, true, 0, 0);
    auto tb2 = sample_titlebar("Snap count 2", "", 36.0F, true, 0, 2);
    props.push_back(demo_prop_specimen("0 add_snap_action calls -> derived count 0", au::Node{tb0}));
    props.push_back(demo_prop_specimen("2 add_snap_action calls -> derived count 2", au::Node{tb2}));
    props.push_back(demo_prop_label(
        "add_action(TitleBarAction) adds ordinary buttons; snap_action_count changes only via add_snap_action"));
    au::Node props_body = demo_group(std::move(props), 5.0F);

    // 3 Linkages.
    auto linked = sample_titlebar("Linked title", "short subtitle", 36.0F, true, 1, 0);
    auto linked_status = std::make_shared<au::State<au::LocalizedString>>(
        au::LocalizedString{"TitleBar linked: actions=1 snap_action_count=0"});
    auto action_count = std::make_shared<au::State<int>>(1);
    auto snap_count = std::make_shared<au::State<int>>(0);
    auto update_status = [linked_status, action_count, snap_count](const std::string &msg) -> void {
        linked_status->set(au::LocalizedString{msg + " | actions=" + std::to_string(action_count->get()) +
                                               " snap_action_count=" + std::to_string(snap_count->get())});
    };
    auto b_controls = std::make_shared<au::Button>(au::ButtonProps().set_label("toggle window_controls"));
    b_controls->on_click = [linked, update_status]() -> void {
        static bool on = true;
        on = !on;
        linked->set_window_controls(on);
        update_status(std::string{"window_controls="} + (on ? "true" : "false"));
    };
    auto b_height = std::make_shared<au::Button>(au::ButtonProps().set_label("toggle height 28/56"));
    b_height->on_click = [linked, update_status]() -> void {
        static bool tall = false;
        tall = !tall;
        linked->set_height(tall ? 56.0F : 28.0F);
        update_status(std::string{"height="} + (tall ? "56" : "28"));
    };
    auto b_text = std::make_shared<au::Button>(au::ButtonProps().set_label("toggle long title + subtitle"));
    b_text->on_click = [linked, update_status]() -> void {
        static bool long_text = false;
        long_text = !long_text;
        linked->set_title(long_text ? "Very long document title that should squeeze and ellipsize before actions"
                                    : "Linked title");
        linked->set_subtitle(long_text ? "Long secondary subtitle text testing layout priority" : "short subtitle");
        update_status(long_text ? "title+subtitle=long (squeezed before actions)" : "title+subtitle=short");
    };
    auto b_action = std::make_shared<au::Button>(au::ButtonProps().set_label("add_action"));
    b_action->on_click = [linked, action_count, update_status]() -> void {
        const int n = action_count->get() + 1;
        action_count->set(n);
        linked->add_action(au::TitleBarAction{.label = "Action " + std::to_string(n), .on_click = []() -> void {}});
        update_status("add_action -> " + std::to_string(n) + " actions");
    };
    auto b_snap = std::make_shared<au::Button>(au::ButtonProps().set_label("add_snap_action"));
    b_snap->on_click = [linked, snap_count, update_status]() -> void {
        const int n = snap_count->get() + 1;
        snap_count->set(n);
        linked->add_snap_action(au::TitleBarAction{.label = "Snap " + std::to_string(n), .on_click = []() -> void {}});
        update_status("add_snap_action -> derived snap_action_count " + std::to_string(n));
    };
    auto b_reset = std::make_shared<au::Button>(au::ButtonProps().set_label("reset title/subtitle/height"));
    b_reset->on_click = [linked, update_status]() -> void {
        linked->set_title("Linked title");
        linked->set_subtitle("short subtitle");
        linked->set_height(36.0F);
        linked->set_window_controls(true);
        update_status("reset title/subtitle/height=36 controls=true");
    };
    au::Node linkages_body = demo_group(
        {demo_prop_label(
             "Linked TitleBar: buttons mutate window_controls, own height, long title/subtitle, add_action count and "
             "derived snap_action_count; standalone inside Scroll so borderless window top TitleBar is untouched"),
         au::Row{au::Node{b_controls}, au::Node{b_height}, au::Node{b_text}},
         au::Row{au::Node{b_action}, au::Node{b_snap}, au::Node{b_reset}},
         au::Text{au::TextProps().set_content(*linked_status)}, au::Node{linked}},
        5.0F);

    // Bounded scroll holds appended sections while original titlebar stays at top of the 720x480 window.
    auto appended =
        std::make_shared<au::Scroll>(au::Node{au::Column{demo_prop_label("2 Properties"), std::move(props_body), gap(8),
                                                         demo_prop_label("3 Linkages"), std::move(linkages_body)}});
    appended->set_modifier(au::Modifier{}.width(700.0F).height(330.0F));
    au::Node root = au::Column{
        au::Node{std::move(titlebar)},
        gap(12),
        GradientTitle{"TitleBar"},
        au::Text{"Window actions dispatched via WindowChrome; hover maximize button to try Snap popup"},
        gap(8),
        au::Node{appended},
    };

    au::WindowOptions wopts;
    wopts.size = au::Size{.width = w, .height = h};
    wopts.title = "TitleBar · Aurora Demo";
    wopts.style.decoration = au::DecorationPolicy::Borderless;

    auto win_res = au::create_native_window(wopts);
    if (!win_res) {
        AURORA_LOG_ERROR("demo", "[demo_title_bar] window creation failed: ", win_res.error().message,
                         ", falling back to headless render");
        std::error_code ec;
        std::filesystem::create_directories("build", ec);
        au::Scene scene{root};
        auto r = scene.render_to_png("build/demo_title_bar.png", static_cast<int>(w), static_cast<int>(h));
        if (r) {
            AURORA_LOG_INFO("demo", "[demo_title_bar] rendered build/demo_title_bar.png");
        } else {
            AURORA_LOG_ERROR("demo", "[demo_title_bar] headless render failed: ", r.error().message);
        }
        return 0;
    }

    auto win = std::move(win_res.value());
    AURORA_LOG_INFO("demo", "[demo_title_bar] window shown (close window to exit)");
    au::Application app{au::Scene{root}, std::move(win), wopts};
    app.run();
    return 0;
}
