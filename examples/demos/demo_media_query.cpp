// MediaQueryProvider widget demo (three sections):
//   1 Default    - default environment readback.
//   2 Properties - MediaQuery payload fields: size/screen_size/orientation, scale_factor,
//                  text_scale_factor, padding, platform/device, prefer_reduced_motion, MediaQuery::of.
//   3 Linkages   - DPI + safe-area stage, text scale + orientation, reduced-motion preference.
#include <cmath>
#include <cstdio>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "demo_common.h"

namespace {

auto fmt1(float value) -> std::string {
    char buffer[32] = {};
    std::snprintf(buffer, sizeof(buffer), "%.1f", static_cast<double>(value));
    return buffer;
}

auto platform_name(au::PlatformKind kind) -> const char * {
    switch (kind) {
        case au::PlatformKind::Windows:
            return "Windows";
        case au::PlatformKind::MacOs:
            return "MacOs";
        case au::PlatformKind::Linux:
            return "Linux";
        case au::PlatformKind::Web:
            return "Web";
        case au::PlatformKind::Unknown:
        default:
            return "Unknown";
    }
}

auto device_name(au::DeviceKind kind) -> const char * {
    switch (kind) {
        case au::DeviceKind::Desktop:
            return "Desktop";
        case au::DeviceKind::Mobile:
            return "Mobile";
        case au::DeviceKind::Tablet:
            return "Tablet";
        case au::DeviceKind::Unknown:
        default:
            return "Unknown";
    }
}

class MediaQueryProbe : public au::LeafWidget {
  public:
    explicit MediaQueryProbe(std::string heading, float width = 520.0F) : heading_(std::move(heading)), width_(width) {}

    void collect_signals(au::StateSink & /*out*/) override {}
    [[nodiscard]] auto type_name() const -> const char * override { return "MediaQueryProbe"; }
    [[nodiscard]] auto describe() const -> au::WidgetDescriptor override {
        return au::WidgetDescriptor{.name = "MediaQueryProbe", .children_policy = "none"};
    }
    [[nodiscard]] auto can_cache_layout() const -> bool override { return false; }

  protected:
    auto on_layout(const au::Constraints &c, const au::BuildContext & /*ctx*/) -> au::Size override {
        return c.constrain(au::Size{.width = width_, .height = 52.0F});
    }

    void on_paint(au::Painter &p, const au::Rect &b, const au::BuildContext &ctx) override {
        const auto *mq = ctx.environment<au::MediaQuery>();
        std::string line1;
        std::string line2;
        if (mq == nullptr) {
            line1 = heading_ + " no MediaQueryProvider in environment (ctx.environment == nullptr)";
            line2 = "MediaQuery::of(ctx) falls back to default size=0x0 scale=1.0";
        } else {
            line1 = heading_ + " size=" + std::to_string(static_cast<int>(mq->size.width)) + "x" +
                    std::to_string(static_cast<int>(mq->size.height)) + " scale=" + fmt1(mq->scale_factor) +
                    " text=" + fmt1(mq->text_scale_factor) +
                    " orient=" + (mq->orientation == au::ScreenOrientation::Landscape ? "Landscape" : "Portrait");
            line2 = "screen=" + std::to_string(static_cast<int>(mq->screen_size.width)) + "x" +
                    std::to_string(static_cast<int>(mq->screen_size.height)) + " padding=[" +
                    std::to_string(static_cast<int>(mq->padding.left)) + "," +
                    std::to_string(static_cast<int>(mq->padding.top)) + "," +
                    std::to_string(static_cast<int>(mq->padding.right)) + "," +
                    std::to_string(static_cast<int>(mq->padding.bottom)) + "] platform=" + platform_name(mq->platform) +
                    " device=" + device_name(mq->device) +
                    " reduced_motion=" + (mq->prefer_reduced_motion ? "true" : "false");
        }
        const auto *theme = ctx.environment<au::Theme>();
        const au::Color fg = theme != nullptr ? theme->roles.on_surface : au::Color{17, 24, 39};
        const au::Color bg = theme != nullptr ? theme->roles.surface : au::Color{255, 255, 255};
        p.fill_rect(b, bg);
        p.draw_rect(b, au::Color{203, 213, 225});
        p.draw_text(au::Rect{.origin = au::Point{.x = b.origin.x + 8.0F, .y = b.origin.y + 7.0F},
                             .size = au::Size{.width = b.size.width - 16.0F, .height = 18.0F}},
                    line1, au::Font{.size_pt = 12.0F}, fg);
        p.draw_text(au::Rect{.origin = au::Point{.x = b.origin.x + 8.0F, .y = b.origin.y + 27.0F},
                             .size = au::Size{.width = b.size.width - 16.0F, .height = 18.0F}},
                    line2, au::Font{.size_pt = 12.0F}, fg);
    }

  private:
    std::string heading_;
    float width_;
};

class ScaledTextProbe : public au::LeafWidget {
  public:
    void collect_signals(au::StateSink & /*out*/) override {}
    [[nodiscard]] auto type_name() const -> const char * override { return "ScaledTextProbe"; }
    [[nodiscard]] auto describe() const -> au::WidgetDescriptor override {
        return au::WidgetDescriptor{.name = "ScaledTextProbe", .children_policy = "none"};
    }
    [[nodiscard]] auto can_cache_layout() const -> bool override { return false; }

  protected:
    auto on_layout(const au::Constraints &c, const au::BuildContext &ctx) -> au::Size override {
        const auto *mq = ctx.environment<au::MediaQuery>();
        const float scale = mq != nullptr ? mq->text_scale_factor : 1.0F;
        return c.constrain(au::Size{.width = 360.0F, .height = 26.0F * scale});
    }

    void on_paint(au::Painter &p, const au::Rect &b, const au::BuildContext &ctx) override {
        const auto *mq = ctx.environment<au::MediaQuery>();
        const float scale = mq != nullptr ? mq->text_scale_factor : 1.0F;
        const au::Color bg = au::Color{239, 246, 255};
        p.fill_rect(b, bg);
        const std::string line = "text_scale_factor=" + fmt1(scale) + " -> font 14pt * " + fmt1(scale);
        p.draw_text(au::Rect{.origin = au::Point{.x = b.origin.x + 8.0F, .y = b.origin.y + 4.0F},
                             .size = au::Size{.width = b.size.width - 16.0F, .height = b.size.height - 8.0F}},
                    line, au::Font{.size_pt = 14.0F * scale}, au::Color{30, 64, 175});
    }
};

class MotionProbe : public au::LeafWidget {
  public:
    void collect_signals(au::StateSink & /*out*/) override {}
    [[nodiscard]] auto type_name() const -> const char * override { return "MotionProbe"; }
    [[nodiscard]] auto describe() const -> au::WidgetDescriptor override {
        return au::WidgetDescriptor{.name = "MotionProbe", .children_policy = "none"};
    }
    [[nodiscard]] auto can_cache_layout() const -> bool override { return false; }

  protected:
    auto on_layout(const au::Constraints &c, const au::BuildContext & /*ctx*/) -> au::Size override {
        return c.constrain(au::Size{.width = 380.0F, .height = 40.0F});
    }

    void on_paint(au::Painter &p, const au::Rect &b, const au::BuildContext &ctx) override {
        const auto *mq = ctx.environment<au::MediaQuery>();
        const bool reduced = mq != nullptr && mq->prefer_reduced_motion;
        const float motion_scale = reduced ? 0.0F : 1.0F;
        p.fill_rect(b, reduced ? au::Color{254, 243, 199} : au::Color{220, 252, 231});
        p.draw_rect(b, au::Color{148, 163, 184});
        const std::string line = std::string{"prefer_reduced_motion="} + (reduced ? "true" : "false") +
                                 " | motion scale = " + fmt1(motion_scale) +
                                 " | skeleton duration = " + (reduced ? "0.0 (static)" : "1.2s");
        p.draw_text(au::Rect{.origin = au::Point{.x = b.origin.x + 8.0F, .y = b.origin.y + 11.0F},
                             .size = au::Size{.width = b.size.width - 16.0F, .height = 18.0F}},
                    line, au::Font{.size_pt = 12.0F}, au::Color{17, 24, 39});
    }
};

auto make_mq(float w, float h, float scale = 1.0F) -> au::MediaQuery {
    au::MediaQuery mq;
    mq.size = au::Size{.width = w, .height = h};
    mq.screen_size = au::Size{.width = w, .height = h};
    mq.scale_factor = scale;
    mq.orientation = w >= h ? au::ScreenOrientation::Landscape : au::ScreenOrientation::Portrait;
    return mq;
}

}  // namespace

// NOLINTNEXTLINE(bugprone-exception-escape)
auto main() -> int {
    // =================== 1 Default ===================
    au::Node default_body = au::Column{
        GradientTitle{"MediaQueryProvider widget"},
        gap(12),
        MediaQueryProbe{"no provider:"},
        au::MediaQueryProvider{au::MediaQuery{}, MediaQueryProbe{"default MediaQuery{}:"}},
    };

    // =================== 2 Properties ===================
    std::vector<au::Node> props;
    props.push_back(
        demo_prop_specimen("size / screen_size / orientation: 390x844 Portrait | 844x390 Landscape",
                           au::Column{au::MediaQueryProvider{make_mq(390.0F, 844.0F), MediaQueryProbe{"portrait:"}},
                                      au::MediaQueryProvider{make_mq(844.0F, 390.0F), MediaQueryProbe{"landscape:"}}}));

    au::MediaQuery hi_dpi = make_mq(1280.0F, 800.0F, 2.0F);
    props.push_back(demo_prop_specimen(
        "scale_factor: 1.0 | 2.0 | MediaQuery::of(2.0) factory (other fields default)",
        au::Column{au::MediaQueryProvider{make_mq(1280.0F, 800.0F, 1.0F), MediaQueryProbe{"scale 1.0:"}},
                   au::MediaQueryProvider{hi_dpi, MediaQueryProbe{"scale 2.0:"}},
                   au::MediaQueryProvider{au::MediaQuery::of(2.0F), MediaQueryProbe{"MediaQuery::of(2.0):"}}}));

    au::MediaQuery big_text = make_mq(800.0F, 600.0F);
    big_text.text_scale_factor = 1.4F;
    props.push_back(demo_prop_specimen(
        "text_scale_factor: 1.0 | 1.4 with ScaledTextProbe drawing 14pt * factor",
        au::Row{demo_prop_specimen("1.0", au::MediaQueryProvider{make_mq(800.0F, 600.0F), ScaledTextProbe{}}),
                demo_prop_specimen("1.4", au::MediaQueryProvider{big_text, ScaledTextProbe{}})}));

    au::MediaQuery safe = make_mq(800.0F, 600.0F);
    safe.padding = au::EdgeInsets{.left = 40.0F, .top = 0.0F, .right = 0.0F, .bottom = 34.0F};
    props.push_back(
        demo_prop_specimen("padding (safe area EdgeInsets): zero | left=40 bottom=34",
                           au::Column{au::MediaQueryProvider{make_mq(800.0F, 600.0F), MediaQueryProbe{"padding zero:"}},
                                      au::MediaQueryProvider{safe, MediaQueryProbe{"safe area:"}}}));

    au::MediaQuery win_mq = make_mq(1280.0F, 800.0F);
    win_mq.platform = au::PlatformKind::Windows;
    win_mq.device = au::DeviceKind::Desktop;
    au::MediaQuery mobile_mq = make_mq(390.0F, 844.0F);
    mobile_mq.platform = au::PlatformKind::Linux;
    mobile_mq.device = au::DeviceKind::Mobile;
    props.push_back(demo_prop_specimen("platform / device: Windows+Desktop | Linux+Mobile | Web+Tablet",
                                       au::Column{au::MediaQueryProvider{win_mq, MediaQueryProbe{"win desktop:"}},
                                                  au::MediaQueryProvider{mobile_mq, MediaQueryProbe{"linux mobile:"}},
                                                  au::MediaQueryProvider{[&]() {
                                                                             au::MediaQuery mq =
                                                                                 make_mq(1024.0F, 768.0F);
                                                                             mq.platform = au::PlatformKind::Web;
                                                                             mq.device = au::DeviceKind::Tablet;
                                                                             return mq;
                                                                         }(),
                                                                         MediaQueryProbe{"web tablet:"}}}));

    au::MediaQuery reduced = make_mq(800.0F, 600.0F);
    reduced.prefer_reduced_motion = true;
    props.push_back(demo_prop_specimen(
        "prefer_reduced_motion: false | true",
        au::Column{au::MediaQueryProvider{make_mq(800.0F, 600.0F), MediaQueryProbe{"normal motion:"}},
                   au::MediaQueryProvider{reduced, MediaQueryProbe{"reduced motion:"}}}));

    au::Node props_body = demo_group(std::move(props), 14.0F);

    // =================== 3 Linkages ===================
    std::vector<au::Node> linkages;

    const auto block = [](const char *label) -> au::Node {
        au::Column c{au::Text{label}};
        c.set_modifier(au::Modifier{}.padding(8.0F).background(au::Color{224, 231, 250}));
        return au::Node{std::move(c)};
    };

    // Linkage 1: DPI + safe-area stage.
    auto stage_mq = std::make_shared<au::State<au::MediaQuery>>(make_mq(800.0F, 600.0F));
    auto stage_content = au::Column{au::Text{"content block inside safe area"}};
    stage_content.set_modifier(au::Modifier{}.padding(8.0F).background(au::Color{219, 234, 254}));
    auto stage_box = std::make_shared<au::Column>(
        std::vector<au::Node>{MediaQueryProbe{"stage:"}, au::Node{std::move(stage_content)}});
    auto set_stage = [stage_mq, stage_box](const au::MediaQuery &mq) -> void {
        stage_mq->set(mq);
        stage_box->set_modifier(au::Modifier{}.padding(mq.padding));
    };
    auto btn_default = std::make_shared<au::Button>(au::ButtonProps().set_label("default environment"));
    btn_default->on_click = [set_stage]() -> void { set_stage(make_mq(800.0F, 600.0F)); };
    auto btn_hidpi = std::make_shared<au::Button>(au::ButtonProps().set_label("high DPI scale=2.0"));
    btn_hidpi->on_click = [set_stage]() -> void { set_stage(make_mq(800.0F, 600.0F, 2.0F)); };
    auto btn_safe = std::make_shared<au::Button>(au::ButtonProps().set_label("safe area left=40 bottom=34"));
    btn_safe->on_click = [set_stage]() -> void {
        au::MediaQuery mq = make_mq(800.0F, 600.0F);
        mq.padding = au::EdgeInsets{.left = 40.0F, .top = 0.0F, .right = 0.0F, .bottom = 34.0F};
        set_stage(mq);
    };
    linkages.push_back(demo_group(
        {demo_prop_label("injected MediaQuery buttons x live scale/padding readout x container padding modifier"),
         au::Row{au::Node{btn_default}, au::Node{btn_hidpi}, au::Node{btn_safe}},
         au::MediaQueryProvider{*stage_mq, au::Node{stage_box}}},
        8.0F));

    // Linkage 2: text_scale_factor slider + orientation switch affecting columns.
    auto adaptive_mq = std::make_shared<au::State<au::MediaQuery>>(make_mq(800.0F, 600.0F));
    auto landscape = std::make_shared<au::State<bool>>(false);
    auto portrait = std::make_shared<au::State<bool>>(true);
    auto scale_slider = std::make_shared<au::Slider>();
    scale_slider->set_range(1.0, 2.0);
    scale_slider->set_value(1.0);
    scale_slider->set_on_changed([adaptive_mq](double value) -> void {
        au::MediaQuery next = adaptive_mq->get();
        next.text_scale_factor = static_cast<float>(value);
        adaptive_mq->set(next);
    });
    auto orient_btn = std::make_shared<au::Button>(au::ButtonProps().set_label("toggle Portrait / Landscape layout"));
    orient_btn->on_click = [adaptive_mq, landscape, portrait]() -> void {
        const bool next = !landscape->get();
        landscape->set(next);
        portrait->set(!next);
        au::MediaQuery mq = adaptive_mq->get();
        mq.size = next ? au::Size{.width = 844.0F, .height = 390.0F} : au::Size{.width = 390.0F, .height = 844.0F};
        mq.orientation = next ? au::ScreenOrientation::Landscape : au::ScreenOrientation::Portrait;
        adaptive_mq->set(mq);
    };
    au::Node adaptive_child = au::Column{
        MediaQueryProbe{"adaptive:"},
        ScaledTextProbe{},
        au::Show{*portrait, au::Column{block("portrait list 1"), block("portrait list 2")}},
        au::Show{*landscape, au::Row{block("landscape col 1"), block("landscape col 2"), block("landscape col 3")}},
    };
    linkages.push_back(demo_group(
        {demo_prop_label("text_scale_factor slider (1.0..2.0) x orientation toggle x single/two-column layout"),
         au::Row{au::Node{scale_slider}, au::Node{orient_btn}},
         au::MediaQueryProvider{*adaptive_mq, std::move(adaptive_child)}},
        8.0F));

    // Linkage 3: reduced motion preference switch.
    auto motion_mq = std::make_shared<au::State<au::MediaQuery>>(make_mq(800.0F, 600.0F));
    auto motion_btn = std::make_shared<au::Button>(au::ButtonProps().set_label("toggle reduced motion"));
    motion_btn->on_click = [motion_mq]() -> void {
        au::MediaQuery mq = motion_mq->get();
        mq.prefer_reduced_motion = !mq.prefer_reduced_motion;
        motion_mq->set(mq);
    };
    linkages.push_back(demo_group({demo_prop_label("prefer_reduced_motion toggle x subtree motion scale 1.0 <-> 0.0"),
                                   au::Node{motion_btn}, au::MediaQueryProvider{*motion_mq, MotionProbe{}}},
                                  8.0F));

    au::Node linkages_body = demo_group(std::move(linkages), 18.0F);
    btn_default.reset();
    btn_hidpi.reset();
    btn_safe.reset();
    stage_box.reset();
    scale_slider.reset();
    orient_btn.reset();
    landscape.reset();
    portrait.reset();
    motion_btn.reset();

    return run_sections_demo(std::move(default_body), std::move(props_body), std::move(linkages_body),
                             "MediaQueryProvider · Aurora Demo", 680.0F, 520.0F, "media_query_provider");
}
