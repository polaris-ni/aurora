// VideoControls widget demo (three sections):
//   1 Default    - VideoPlayer with the built-in VideoControls overlay bound to its VideoController.
//   2 Properties - VideoControls() unbound degenerate, VideoControls(controller) bound, custom
//                  build_children subclass, protected play_btn_/time_text_ access, tick_gestures refresh.
//   3 Linkages   - external buttons + overlay sync, default vs custom controls swap, unbound vs bound.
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

auto make_frames(int n) -> std::vector<au::Image> {
    constexpr int w = 160;
    constexpr int h = 90;
    std::vector<au::Image> frames;
    frames.reserve(static_cast<std::size_t>(n));
    for (int i = 0; i < n; ++i) {
        std::vector<std::uint8_t> px(static_cast<std::size_t>(w) * h * 4U, 255U);
        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                const std::size_t p = ((static_cast<std::size_t>(y) * w) + x) * 4U;
                px.at(p) = static_cast<std::uint8_t>(x < w / 2 ? 30 : 210);
                px.at(p + 1U) = static_cast<std::uint8_t>(y < h / 2 ? 60 : 180);
                px.at(p + 2U) = static_cast<std::uint8_t>(x < w / 2 ? 200 : 90);
                px.at(p + 3U) = 255U;
                if (x >= i * 5 && x < (i * 5) + 12) {
                    px.at(p) = 255;
                    px.at(p + 1U) = 255;
                    px.at(p + 2U) = 255;
                }
            }
        }
        frames.emplace_back(w, h, std::move(px));
    }
    return frames;
}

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

auto make_player(float w, float h) -> std::shared_ptr<LoopingPlayer> {
    auto p = std::make_shared<LoopingPlayer>(std::make_shared<au::ImageSequenceSource>(make_frames(24), 24.0));
    p->width(au::px(w));
    p->height(au::px(h));
    p->play();
    return p;
}

auto format_ms(long long ms) -> std::string {
    const long long sec = ms / 1000;
    return std::to_string(sec / 60) + ":" + (sec % 60 < 10 ? "0" : "") + std::to_string(sec % 60);
}

// Custom overlay subclass: overrides build_children and updates protected play_btn_ / time_text_
// every tick from the bound VideoController.
class MinimalControls : public au::VideoControls {
  public:
    explicit MinimalControls(au::VideoController *controller) : au::VideoControls(controller) {
        MinimalControls::build_children();
    }

  protected:
    auto build_children() -> void override {
        auto play = std::make_unique<au::Button>(au::ButtonProps().set_label("Play"));
        play->set_on_click([this]() -> void {
            if (controller_ != nullptr) {
                controller_->toggle_play();
            }
        });
        auto time = std::make_unique<au::Text>(au::TextProps().set_content("0:00 / 0:00"));
        time->color(au::Color{255, 255, 255});
        au::Row row{au::Node{std::move(play)}, au::Node{std::move(time)}};
        row.set_gap(8.0F);
        adopt_children({au::Node{std::make_unique<au::Row>(std::move(row))}});
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-static-cast-downcast)
        auto &row_widget = static_cast<au::Row &>(children_[0].widget());
        play_btn_ = &dynamic_cast<au::Button &>(row_widget.child(0).widget());
        time_text_ = &dynamic_cast<au::Text &>(row_widget.child(1).widget());
        mute_btn_ = nullptr;
    }

    auto tick_gestures(std::chrono::steady_clock::time_point now) -> void override {
        if (controller_ != nullptr) {
            if (play_btn_ != nullptr) {
                play_btn_->set_label(controller_->is_playing() ? "Pause" : "Play");
            }
            if (time_text_ != nullptr) {
                const auto dur = controller_->duration();
                const long long total_ms = dur.count() / 1000;
                const long long cur_ms =
                    static_cast<long long>(controller_->position_fraction() * static_cast<double>(dur.count())) / 1000;
                time_text_->set_content(format_ms(cur_ms) + " / " + format_ms(total_ms));
            }
        }
        au::VideoControls::tick_gestures(now);
    }
};

auto box_player(std::shared_ptr<au::VideoPlayer> player) -> au::Node {
    au::Column box{au::Node{std::move(player)}};
    box.set_modifier(au::Modifier{}.padding(4.0F).background(au::Color{15, 23, 42}));
    return au::Node{std::move(box)};
}

}  // namespace

// NOLINTNEXTLINE(bugprone-exception-escape)
auto main() -> int {
    // =================== 1 Default ===================
    auto default_player = make_player(400.0F, 225.0F);
    au::Node default_body = au::Column{
        GradientTitle{"VideoControls widget"},
        gap(12),
        box_player(default_player),
        demo_prop_label("default overlay: [Play] [seek] [time] [Mute] [volume], bound to VideoController"),
    };

    // =================== 2 Properties ===================
    std::vector<au::Node> props;

    auto unbound = std::make_shared<au::VideoControls>();
    auto unbound_box = std::make_shared<au::Column>(std::vector<au::Node>{au::Node{unbound}});
    unbound_box->set_modifier(au::Modifier{}
                                  .width(320.0F)
                                  .height(40.0F)
                                  .background(au::Color{241, 245, 249})
                                  .border(1.0F, au::Color{148, 163, 184}));
    props.push_back(
        demo_prop_specimen("VideoControls() default ctor: unbound, no children assembled -> on_layout returns 0x0",
                           au::Node{unbound_box}));

    auto bound_player = make_player(280.0F, 158.0F);
    props.push_back(
        demo_prop_specimen("VideoControls(VideoController*): bound ctor calls build_children() with all five controls",
                           box_player(bound_player)));

    auto custom_player = make_player(280.0F, 158.0F);
    auto *custom_raw = custom_player.get();
    custom_player->set_controls(std::make_unique<MinimalControls>(custom_raw));
    props.push_back(
        demo_prop_specimen("subclass overrides build_children(): protected play_btn_/time_text_/mute_btn_ access; "
                           "tick_gestures refreshes them",
                           box_player(custom_player)));

    auto paused_player = make_player(280.0F, 158.0F);
    paused_player->pause();
    props.push_back(demo_prop_specimen(
        "tick_gestures reads controller facts each tick: paused player shows Play and frozen 0:00 time",
        box_player(paused_player)));

    props.push_back(demo_prop_specimen(
        "set_controls(unique_ptr<Widget>): VideoPlayer adopts the overlay and forwards show_controls state",
        box_player(make_player(280.0F, 158.0F))));

    au::Node props_body = demo_group(std::move(props), 12.0F);

    // =================== 3 Linkages ===================
    std::vector<au::Node> linkages;

    // Linkage 1: external buttons and overlay stay synchronized via controller signals.
    auto sync_player = make_player(360.0F, 202.0F);
    const auto sync_line = au::computed([sync_player]() -> au::LocalizedString {
        return au::LocalizedString{
            std::string{"playing="} + (sync_player->playing_signal().get() ? "true" : "false") +
            ", time=" + std::to_string(static_cast<int>(sync_player->progress_signal().get() * 100.0)) +
            "%, volume=" + std::to_string(static_cast<int>(sync_player->volume_signal().get() * 100.0)) +
            "%, muted=" + (sync_player->muted_signal().get() ? "true" : "false")};
    });
    auto ext_play = std::make_shared<au::Button>(au::ButtonProps().set_label("external toggle_play"));
    ext_play->on_click = [sync_player]() -> void { sync_player->toggle_play(); };
    auto ext_mute = std::make_shared<au::Button>(au::ButtonProps().set_label("external toggle mute"));
    ext_mute->on_click = [sync_player]() -> void { sync_player->set_muted(!sync_player->muted()); };
    auto ext_vol = std::make_shared<au::Button>(au::ButtonProps().set_label("external volume 40%"));
    ext_vol->on_click = [sync_player]() -> void { sync_player->set_volume(0.4); };
    auto ext_seek = std::make_shared<au::Button>(au::ButtonProps().set_label("external seek 60%"));
    ext_seek->on_click = [sync_player]() -> void { sync_player->seek_fraction(0.6); };
    linkages.push_back(demo_group(
        {demo_prop_label("external buttons call VideoController commands; built-in overlay reflects the same signals"),
         au::Row{au::Node{ext_play}, au::Node{ext_mute}}, au::Row{au::Node{ext_vol}, au::Node{ext_seek}},
         au::Text{au::TextProps().set_content(sync_line)}, box_player(sync_player)},
        8.0F));

    // Linkage 2: swap default vs custom overlay on the same player.
    auto swap_player = make_player(360.0F, 202.0F);
    auto *swap_raw = swap_player.get();
    auto swap_line =
        std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"overlay = default VideoControls"});
    auto to_default = std::make_shared<au::Button>(au::ButtonProps().set_label("set_controls(default)"));
    to_default->on_click = [swap_raw, swap_line]() -> void {
        swap_raw->set_controls(std::make_unique<au::VideoControls>(static_cast<au::VideoController *>(swap_raw)));
        swap_line->set(au::LocalizedString{"overlay = default VideoControls"});
    };
    auto to_custom = std::make_shared<au::Button>(au::ButtonProps().set_label("set_controls(minimal subclass)"));
    to_custom->on_click = [swap_raw, swap_line]() -> void {
        swap_raw->set_controls(std::make_unique<MinimalControls>(static_cast<au::VideoController *>(swap_raw)));
        swap_line->set(au::LocalizedString{"overlay = MinimalControls subclass"});
    };
    auto to_none = std::make_shared<au::Button>(au::ButtonProps().set_label("set_controls(nullptr)"));
    to_none->on_click = [swap_raw, swap_line]() -> void {
        swap_raw->set_controls(nullptr);
        swap_line->set(au::LocalizedString{"overlay = nullptr (no controls)"});
    };
    linkages.push_back(
        demo_group({demo_prop_label("replace the overlay live with set_controls: default / custom subclass / nullptr"),
                    au::Row{au::Node{to_default}, au::Node{to_custom}, au::Node{to_none}},
                    au::Text{au::TextProps().set_content(*swap_line)}, box_player(swap_player)},
                   8.0F));

    // Linkage 3: unbound degenerate vs bound controls hidden/shown.
    auto hide_player = make_player(360.0F, 202.0F);
    auto overlay_on = std::make_shared<bool>(true);
    auto toggle_overlay = std::make_shared<au::Button>(au::ButtonProps().set_label("toggle show_controls"));
    auto hide_line = std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"show_controls = true"});
    toggle_overlay->on_click = [hide_player, overlay_on, hide_line]() -> void {
        *overlay_on = !(*overlay_on);
        hide_player->set_show_controls(*overlay_on);
        hide_line->set(au::LocalizedString{std::string{"show_controls = "} + (*overlay_on ? "true" : "false")});
    };
    auto unbound_demo = std::make_shared<au::VideoControls>();
    auto unbound_stage = std::make_shared<au::Column>(std::vector<au::Node>{au::Node{unbound_demo}});
    unbound_stage->set_modifier(au::Modifier{}
                                    .width(320.0F)
                                    .height(36.0F)
                                    .background(au::Color{241, 245, 249})
                                    .border(1.0F, au::Color{148, 163, 184}));
    linkages.push_back(demo_group(
        {demo_prop_label(
             "non-controller VideoControls() stays empty; bound player hides overlay with show_controls=false"),
         au::Row{au::Node{toggle_overlay}, au::Text{au::TextProps().set_content(*hide_line)}},
         au::Row{box_player(hide_player), au::Node{unbound_stage}}},
        8.0F));

    au::Node linkages_body = demo_group(std::move(linkages), 18.0F);

    default_player.reset();
    unbound.reset();
    unbound_box.reset();
    bound_player.reset();
    custom_player.reset();
    paused_player.reset();
    sync_player.reset();
    ext_play.reset();
    ext_mute.reset();
    ext_vol.reset();
    ext_seek.reset();
    swap_player.reset();
    swap_line.reset();
    to_default.reset();
    to_custom.reset();
    to_none.reset();
    hide_player.reset();
    overlay_on.reset();
    toggle_overlay.reset();
    hide_line.reset();
    unbound_demo.reset();
    unbound_stage.reset();

    return run_sections_demo(std::move(default_body), std::move(props_body), std::move(linkages_body),
                             "VideoControls · Aurora Demo", 660.0F, 540.0F, "video_controls");
}
