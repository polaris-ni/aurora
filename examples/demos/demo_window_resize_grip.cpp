// WindowResizeGrip widget demo (three sections):
//   1 Default    - zero-paint edge gesture container wrapping child chrome (band=6).
//   2 Properties - band default 6 vs explicit 4/12/0/-1, set_band/band(), single-child fill.
//   3 Linkages   - frameless chrome shell, live band switch, WindowOptions frameless + min_size.
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "demo_common.h"

namespace {

auto chrome_body(const std::string &title, const std::string &subtitle, float width, float height) -> au::Node {
    au::Row title_bar{
        au::Text{au::TextProps().set_content(au::LocalizedString{title}).set_font_weight(au::FontWeight::Bold)},
        au::Text{au::TextProps().set_content(au::LocalizedString{"_  []  X"}).set_color(au::Color{100, 116, 139})}};
    title_bar.set_gap(24.0F);
    title_bar.set_modifier(au::Modifier{}
                               .padding(au::EdgeInsets{.left = 10.0F, .top = 6.0F, .right = 10.0F, .bottom = 6.0F})
                               .background(au::Color{224, 231, 255}));
    au::Column body{au::Node{std::move(title_bar)},
                    au::Text{au::TextProps().set_content(au::LocalizedString{subtitle}).set_font_size(12.0F)}};
    body.set_gap(8.0F);
    body.set_modifier(au::Modifier{}
                          .width(width)
                          .height(height)
                          .background(au::Color{248, 250, 252})
                          .border(1.0F, au::Color{71, 85, 105}));
    return au::Node{std::move(body)};
}

auto grip_sample(const std::string &subtitle, float band, float width, float height) -> au::Node {
    au::WindowResizeGrip grip{chrome_body("Frameless Window", subtitle, width, height), band};
    return au::Node{std::move(grip)};
}

}  // namespace

// NOLINTNEXTLINE(bugprone-exception-escape)
auto main() -> int {
    // =================== 1 Default ===================
    au::WindowResizeGrip default_grip{chrome_body("Frameless Window", "default edge band = 6 dp", 360.0F, 110.0F)};
    au::Node default_body = au::Column{
        GradientTitle{"WindowResizeGrip widget"},
        gap(12),
        au::Node{std::move(default_grip)},
        demo_prop_label("wraps chrome content; itself paints nothing, hit-tests the outer edge band (6 dp)"),
    };

    // =================== 2 Properties ===================
    std::vector<au::Node> props;
    props.push_back(demo_prop_pair("band: inherited AURORA_WINDOW_RESIZE_BAND (6) / explicit 12",
                                   grip_sample("default band = 6", 6.0F, 240.0F, 96.0F),
                                   grip_sample("explicit band = 12", 12.0F, 240.0F, 96.0F)));
    props.push_back(demo_prop_pair("band non-positive disables the gesture: 0 / -1",
                                   grip_sample("band = 0 disables resize", 0.0F, 240.0F, 96.0F),
                                   grip_sample("band = -1 disables resize", -1.0F, 240.0F, 96.0F)));
    props.push_back(demo_prop_specimen(
        "band smaller 2 vs larger 16: only the outer ring responds; child stays click-through",
        au::Row{grip_sample("band = 2", 2.0F, 200.0F, 96.0F), grip_sample("band = 16", 16.0F, 200.0F, 96.0F)}));
    props.push_back(
        demo_prop_specimen("cursor_shape() while hovering the band: N/S -> ResizeNS, E/W -> ResizeEW, corners -> "
                           "NWSE/NESW; outside -> nullopt",
                           grip_sample("hover shape is an edge-derived CursorShape", 6.0F, 360.0F, 96.0F)));
    props.push_back(demo_prop_specimen(
        "on_pointer_event(Press, Left) inside band calls WindowChrome::begin_resize(edge) and consumes the event",
        grip_sample("outside band events pass through to children", 6.0F, 360.0F, 96.0F)));

    au::Node props_body = demo_group(std::move(props), 12.0F);

    // =================== 3 Linkages ===================
    std::vector<au::Node> linkages;

    // Linkage 1: composite frameless chrome shell with title bar + content.
    au::Column shell_content{
        au::Text{"In a frameless window WindowResizeGrip wraps the whole self-drawn chrome:"},
        au::Text{"WindowResizeGrip{ Column{ TitleBar{...}, content } }"},
        au::Text{"Dragging an edge or corner starts the native resize loop; interior clicks reach the child."},
    };
    au::Column shell{au::Node{chrome_body("Frameless Window", "self-drawn title bar + content", 380.0F, 130.0F)}};
    shell.set_modifier(au::Modifier{}.padding(8.0F));
    au::WindowResizeGrip shell_grip{au::Node{std::move(shell)}, 8.0F};
    linkages.push_back(
        demo_group({demo_prop_label("typical usage: WindowResizeGrip wraps TitleBar + content in a frameless window"),
                    au::Node{std::move(shell_grip)}, std::move(shell_content)},
                   8.0F));

    // Linkage 2: live set_band switching + band() readback.
    auto live_grip =
        std::make_shared<au::WindowResizeGrip>(chrome_body("Frameless Window", "live set_band", 360.0F, 110.0F), 6.0F);
    auto band_text = std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"band() = 6"});
    const auto set_band = [live_grip, band_text](float band) -> void {
        live_grip->set_band(band);
        band_text->set(au::LocalizedString{"band() = " + std::to_string(static_cast<int>(band))});
    };
    auto b4 = std::make_shared<au::Button>(au::ButtonProps().set_label("band 4"));
    b4->on_click = [set_band]() -> void { set_band(4.0F); };
    auto b6 = std::make_shared<au::Button>(au::ButtonProps().set_label("band 6"));
    b6->on_click = [set_band]() -> void { set_band(6.0F); };
    auto b12 = std::make_shared<au::Button>(au::ButtonProps().set_label("band 12"));
    b12->on_click = [set_band]() -> void { set_band(12.0F); };
    auto b0 = std::make_shared<au::Button>(au::ButtonProps().set_label("disable (0)"));
    b0->on_click = [set_band]() -> void { set_band(0.0F); };
    linkages.push_back(
        demo_group({demo_prop_label("set_band live: 4 / 6 / 12 / 0; band() getter mirrors the installed value"),
                    au::Row{au::Node{b4}, au::Node{b6}, au::Node{b12}, au::Node{b0}},
                    au::Text{au::TextProps().set_content(*band_text)}, au::Node{live_grip}},
                   8.0F));

    // Linkage 3: frameless WindowOptions + min_size clamping illustration.
    au::WindowOptions opts;
    opts.title = "Frameless Aurora";
    opts.style.frameless = true;
    opts.style.resizable = true;
    opts.style.min_size = au::Size{.width = 320.0F, .height = 200.0F};
    const std::string opts_line = "WindowOptions: frameless=" + std::string(opts.style.frameless ? "true" : "false") +
                                  ", resizable=" + std::string(opts.style.resizable ? "true" : "false") +
                                  ", min_size=" + std::to_string(static_cast<int>(opts.style.min_size.width)) + "x" +
                                  std::to_string(static_cast<int>(opts.style.min_size.height));
    linkages.push_back(demo_group(
        {demo_prop_label(
             "frameless WindowOptions + min_size clamp: borderless resize grip with smallest allowed window"),
         au::Text{opts_line},
         au::Row{grip_sample("near min_size 320x200", 12.0F, 180.0F, 100.0F),
                 grip_sample("roomy 460x220", 12.0F, 260.0F, 130.0F)},
         au::Text{"band is bounded by the current surface size, so a thicker band stays usable on small windows."}},
        8.0F));

    au::Node linkages_body = demo_group(std::move(linkages), 18.0F);

    live_grip.reset();
    band_text.reset();
    b4.reset();
    b6.reset();
    b12.reset();
    b0.reset();

    return run_sections_demo(std::move(default_body), std::move(props_body), std::move(linkages_body),
                             "WindowResizeGrip · Aurora Demo", 660.0F, 540.0F, "window_resize_grip");
}
