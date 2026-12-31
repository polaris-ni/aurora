// VideoPlayer widget demo (three sections):
//   1 Default    - ImageSequenceSource + default VideoControls in Contain fit.
//   2 Properties - all seven BoxFit values, show_controls true/false, set_controls, set_on_tap/set_on_double_tap.
//   3 Linkages   - external buttons + built-in controls bidirectional sync, fit/seek/volume/mute, source swap.
#include <chrono>
#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "aurora/media/image_sequence_source.h"
#include "aurora/media/video_controls.h"
#include "aurora/media/video_player.h"
#include "demo_common.h"

namespace {

auto make_pattern_frames(int n) -> std::vector<au::Image> {
    constexpr int w = 160;
    constexpr int h = 90;
    std::vector<au::Image> frames;
    frames.reserve(static_cast<std::size_t>(n));
    for (int i = 0; i < n; ++i) {
        std::vector<std::uint8_t> px(static_cast<std::size_t>(w) * h * 4U, 255U);
        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                const std::size_t p = ((static_cast<std::size_t>(y) * w) + x) * 4U;
                const bool right = x >= w / 2;
                const bool bottom = y >= h / 2;
                std::uint8_t r = right ? 34 : 220;
                std::uint8_t g = bottom ? 40 : 190;
                std::uint8_t b = right ? (bottom ? 210 : 60) : (bottom ? 190 : 50);
                const bool bar = (x >= 8 + (i * 5) && x < 18 + (i * 5));
                if (bar) {
                    r = 255;
                    g = 255;
                    b = 255;
                }
                px.at(p) = r;
                px.at(p + 1U) = g;
                px.at(p + 2U) = b;
                px.at(p + 3U) = 255U;
            }
        }
        frames.emplace_back(w, h, std::move(px));
    }
    return frames;
}

auto make_source() -> std::shared_ptr<au::ImageSequenceSource> {
    return std::make_shared<au::ImageSequenceSource>(make_pattern_frames(24), 24.0);
}

class StillPlayer : public au::VideoPlayer {
  public:
    StillPlayer(std::shared_ptr<au::VideoSource> source, const au::Image &first) : au::VideoPlayer(std::move(source)) {
        on_frame(first);
    }
};

class LoopingPlayer : public au::VideoPlayer {
  public:
    explicit LoopingPlayer(std::shared_ptr<au::VideoSource> source) : au::VideoPlayer(std::move(source)) {}

  protected:
    auto on_playback_tick(std::chrono::steady_clock::time_point now) -> void override {
        const bool was_playing = is_playing();
        au::VideoPlayer::on_playback_tick(now);
        if (was_playing && !is_playing() && position_fraction() >= 1.0) {
            seek(std::chrono::microseconds{0});
            play();
        }
    }
};

auto make_still(float width, float height, au::BoxFit fit, bool show_controls) -> std::shared_ptr<au::VideoPlayer> {
    auto frames = make_pattern_frames(24);
    const au::Image first = frames.front();
    auto player =
        std::make_shared<StillPlayer>(std::make_shared<au::ImageSequenceSource>(std::move(frames), 24.0), first);
    player->set_fit(fit);
    player->set_show_controls(show_controls);
    player->width(au::px(width));
    player->height(au::px(height));
    return player;
}

auto make_live(float width, float height, au::BoxFit fit, bool show_controls) -> std::shared_ptr<LoopingPlayer> {
    auto player = std::make_shared<LoopingPlayer>(make_source());
    player->set_fit(fit);
    player->set_show_controls(show_controls);
    player->width(au::px(width));
    player->height(au::px(height));
    return player;
}

auto player_node(std::shared_ptr<au::VideoPlayer> player) -> au::Node {
    au::Column box{au::Node{std::move(player)}};
    box.set_modifier(
        au::Modifier{}.padding(4.0F).background(au::Color{15, 23, 42}).border(1.0F, au::Color{71, 85, 105}));
    return au::Node{std::move(box)};
}

}  // namespace

// NOLINTNEXTLINE(bugprone-exception-escape)
auto main() -> int {
    // =================== 1 Default ===================
    auto default_player = make_live(400.0F, 225.0F, au::BoxFit::Contain, true);
    default_player->play();
    au::Node default_body = au::Column{
        GradientTitle{"VideoPlayer widget"},
        gap(12),
        player_node(default_player),
        demo_prop_label("default Contain fit + default VideoControls (Play / progress / time / Mute / volume)"),
    };

    // =================== 2 Properties ===================
    std::vector<au::Node> props;

    const auto fit_specimen = [](const char *name, au::BoxFit fit) -> au::Node {
        return demo_prop_specimen(std::string{"fit = "} + name, player_node(make_still(180.0F, 116.0F, fit, false)));
    };
    props.push_back(demo_group(
        {demo_prop_label(
             "fit: all seven BoxFit values — Fill | Contain | Cover | FitWidth | FitHeight | None | ScaleDown"),
         au::Row{fit_specimen("Fill", au::BoxFit::Fill), fit_specimen("Contain", au::BoxFit::Contain)},
         au::Row{fit_specimen("Cover", au::BoxFit::Cover), fit_specimen("FitWidth", au::BoxFit::FitWidth)},
         au::Row{fit_specimen("FitHeight", au::BoxFit::FitHeight), fit_specimen("None", au::BoxFit::None)},
         au::Row{fit_specimen("ScaleDown", au::BoxFit::ScaleDown)}},
        8.0F));

    props.push_back(demo_prop_pair("show_controls: default true / explicit false",
                                   player_node(make_still(250.0F, 141.0F, au::BoxFit::Contain, true)),
                                   player_node(make_still(250.0F, 141.0F, au::BoxFit::Contain, false))));

    auto custom_controls_player = make_still(280.0F, 158.0F, au::BoxFit::Contain, true);
    custom_controls_player->set_controls(nullptr);
    custom_controls_player->set_show_controls(true);
    props.push_back(
        demo_prop_specimen("set_controls(nullptr) removes the overlay entirely while show_controls stays true",
                           player_node(custom_controls_player)));

    auto no_source_player = std::make_shared<au::VideoPlayer>();
    no_source_player->width(au::px(280.0F));
    no_source_player->height(au::px(158.0F));
    props.push_back(demo_prop_specimen(
        "VideoPlayer() without source paints a dark placeholder; set_source(shared_ptr<VideoSource>) attaches content",
        player_node(no_source_player)));

    props.push_back(
        demo_prop_label("set_on_tap / set_on_double_tap: override pointer gestures (default tap toggles play, double "
                        "tap toggles Contain/Cover)"));

    au::Node props_body = demo_group(std::move(props), 12.0F);

    // =================== 3 Linkages ===================
    std::vector<au::Node> linkages;

    // Linkage 1: external buttons and built-in VideoControls stay in sync through VideoController.
    auto live = make_live(360.0F, 202.0F, au::BoxFit::Contain, true);
    live->play();
    const auto state_line = au::computed([live]() -> au::LocalizedString {
        return au::LocalizedString{
            std::string{"playing="} + (live->playing_signal().get() ? "true" : "false") +
            ", progress=" + std::to_string(static_cast<int>(live->progress_signal().get() * 100.0)) +
            "%, volume=" + std::to_string(static_cast<int>(live->volume_signal().get() * 100.0)) +
            "%, muted=" + (live->muted_signal().get() ? "true" : "false")};
    });
    auto play_btn = std::make_shared<au::Button>(au::ButtonProps().set_label("toggle_play (external)"));
    play_btn->on_click = [live]() -> void { live->toggle_play(); };
    auto seek_btn = std::make_shared<au::Button>(au::ButtonProps().set_label("seek 50%"));
    seek_btn->on_click = [live]() -> void { live->seek_fraction(0.5); };
    auto vol_btn = std::make_shared<au::Button>(au::ButtonProps().set_label("volume 30%"));
    vol_btn->on_click = [live]() -> void { live->set_volume(0.3); };
    auto mute_btn = std::make_shared<au::Button>(au::ButtonProps().set_label("toggle mute"));
    mute_btn->on_click = [live]() -> void { live->set_muted(!live->muted()); };
    auto fit_btn = std::make_shared<au::Button>(au::ButtonProps().set_label("cycle fit Contain/Cover"));
    fit_btn->on_click = [live]() -> void {
        live->set_fit(live->fit() == au::BoxFit::Contain ? au::BoxFit::Cover : au::BoxFit::Contain);
        live->seek_fraction(live->position_fraction());  // request repaint after fit change
    };
    linkages.push_back(demo_group(
        {demo_prop_label("external buttons and overlay controls share VideoController signals in both directions"),
         au::Row{au::Node{play_btn}, au::Node{seek_btn}, au::Node{vol_btn}},
         au::Row{au::Node{mute_btn}, au::Node{fit_btn}}, au::Text{au::TextProps().set_content(state_line)},
         player_node(live)},
        8.0F));

    // Linkage 2: tap/double-tap callbacks update a readout and coordinate with fit/playing state.
    auto tap_player = make_live(360.0F, 202.0F, au::BoxFit::Contain, true);
    auto tap_line = std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"gesture: none"});
    auto *tap_raw = tap_player.get();
    tap_player->set_on_tap([tap_raw, tap_line]() -> void {
        tap_raw->toggle_play();
        tap_line->set(au::LocalizedString{"on_tap -> toggle_play, playing=" +
                                          std::string{tap_raw->is_playing() ? "true" : "false"}});
    });
    tap_player->set_on_double_tap([tap_raw, tap_line]() -> void {
        tap_raw->set_fit(tap_raw->fit() == au::BoxFit::Contain ? au::BoxFit::Cover : au::BoxFit::Contain);
        tap_raw->seek_fraction(tap_raw->position_fraction());
        tap_line->set(au::LocalizedString{std::string{"on_double_tap -> fit="} +
                                          (tap_raw->fit() == au::BoxFit::Contain ? "Contain" : "Cover")});
    });
    tap_player->play();
    linkages.push_back(
        demo_group({demo_prop_label(
                        "tap / double_tap callbacks replace default gestures: click or double-click the video surface"),
                    au::Text{au::TextProps().set_content(*tap_line)}, player_node(tap_player)},
                   8.0F));

    // Linkage 3: live source swap + show_controls toggle.
    auto swap_player = make_live(360.0F, 202.0F, au::BoxFit::Contain, true);
    swap_player->play();
    auto swap_line =
        std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"source = pattern A, controls = on"});
    auto swap_btn = std::make_shared<au::Button>(au::ButtonProps().set_label("set_source(pattern B)"));
    auto controls_source = std::make_shared<bool>(true);
    swap_btn->on_click = [swap_player, swap_line, controls_source]() -> void {
        swap_player->set_source(make_source());
        swap_player->play();
        swap_line->set(au::LocalizedString{std::string{"source = fresh pattern, controls = "} +
                                           (*controls_source ? "on" : "off")});
    };
    auto controls_btn = std::make_shared<au::Button>(au::ButtonProps().set_label("toggle show_controls"));
    controls_btn->on_click = [swap_player, swap_line, controls_source]() -> void {
        *controls_source = !(*controls_source);
        swap_player->set_show_controls(*controls_source);
        swap_line->set(
            au::LocalizedString{std::string{"source = current, controls = "} + (*controls_source ? "on" : "off")});
    };
    linkages.push_back(demo_group(
        {demo_prop_label("set_source(shared) swaps decoded content; set_show_controls toggles the overlay live"),
         au::Row{au::Node{swap_btn}, au::Node{controls_btn}}, au::Text{au::TextProps().set_content(*swap_line)},
         player_node(swap_player)},
        8.0F));

    au::Node linkages_body = demo_group(std::move(linkages), 18.0F);

    default_player.reset();
    custom_controls_player.reset();
    no_source_player.reset();
    live.reset();
    play_btn.reset();
    seek_btn.reset();
    vol_btn.reset();
    mute_btn.reset();
    fit_btn.reset();
    tap_player.reset();
    tap_line.reset();
    swap_player.reset();
    swap_line.reset();
    swap_btn.reset();
    controls_btn.reset();
    controls_source.reset();

    return run_sections_demo(std::move(default_body), std::move(props_body), std::move(linkages_body),
                             "VideoPlayer · Aurora Demo", 660.0F, 540.0F, "video_player_modes");
}
