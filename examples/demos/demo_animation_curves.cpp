// Animation curves, spring physics and timeline composition (non-control, three sections):
//   1 Default      - 15 CurveKind board (14 named + custom stepped closure) driven by one t slider + play/pause; each
//   row shows
//                    thumbnail curve and moving ball with numeric progress at current t.
//   2 Options      - CurveKind full list + Curves factories evaluations; custom Curve clamp semantics; Tween
//   endpoints/curve/setters;
//                    TimelineSpec sequence/parallel/staggered duration + slot intervals; SpringDescription fields,
//                    damping_ratio, SpringSimulation closed-form values and SpringAnimation drive binding.
//   3 Combinations - 1) CurveKind selection board sync playback (all 15 at once); 2) spring stiffness/damping/mass
//   sliders +
//                    damping ratio classification + kick animation with 3 presets; 3) timeline
//                    Sequence/Parallel/Staggered modes arranging four blocks.
#include <algorithm>
#include <chrono>
#include <cmath>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "aurora/animation/easing.h"
#include "aurora/animation/spring.h"
#include "aurora/animation/timeline.h"
#include "demo_common.h"

namespace {

auto mk_btn(const std::string &label, std::function<void()> fn) -> au::Node {
    auto b = std::make_shared<au::Button>(au::ButtonProps().set_label(label));
    b->on_click = std::move(fn);
    return au::Node{b};
}

struct NamedCurve {
    std::string name;
    au::Curve curve;
};

auto all_curves() -> std::vector<NamedCurve> {
    std::vector<NamedCurve> v;
    for (auto k : {au::CurveKind::Linear, au::CurveKind::EaseIn, au::CurveKind::EaseOut, au::CurveKind::EaseInOut,
                   au::CurveKind::EaseInSine, au::CurveKind::EaseOutSine, au::CurveKind::EaseInOutSine,
                   au::CurveKind::EaseInQuad, au::CurveKind::EaseOutQuad, au::CurveKind::EaseInOutQuad,
                   au::CurveKind::EaseInCubic, au::CurveKind::EaseOutCubic, au::CurveKind::EaseInOutCubic,
                   au::CurveKind::BounceOut}) {
        v.push_back({.name = std::string{au::to_string(k)}, .curve = au::Curve{k}});
    }
    v.push_back({.name = "Custom(step)", .curve = au::Curve{[](double t) -> double { return t < 0.5 ? 0.0 : 1.0; }}});
    return v;
}

// One row per curve: label, miniature curve thumbnail, moving ball, numeric value.
class CurveBoard : public au::Widget {
  public:
    CurveBoard(std::shared_ptr<au::State<double>> t) : t_(std::move(t)), curves_(all_curves()) { set_focusable(false); }
    [[nodiscard]] auto type_name() const -> const char * override { return "CurveBoard"; }
    auto collect_signals(au::StateSink &out) -> void override {
        if (t_) {
            out.push(*t_);
        }
    }

  protected:
    auto on_layout(const au::Constraints &c, const au::BuildContext & /*ctx*/) -> au::Size override {
        return c.constrain(au::Size{.width = 840.0F, .height = (15.0F * 30.0F) + 24.0F});
    }
    auto on_paint(au::Painter &p, const au::Rect &b, const au::BuildContext & /*ctx*/) -> void override {
        const double t = t_ ? t_->get() : 0.0;
        p.fill_rounded_rect(b, 8.0F, pal::AURORA_SURFACE);
        p.draw_rounded_border(b, 8.0F, 1.0F, pal::AURORA_BORDER);
        for (std::size_t i = 0; i < curves_.size(); ++i) {
            const float y = b.origin.y + 10.0F + (static_cast<float>(i) * 30.0F);
            const au::Rect row{.origin = au::Point{.x = b.origin.x + 8.0F, .y = y},
                               .size = au::Size{.width = b.size.width - 16.0F, .height = 26.0F}};
            if ((i % 2U) == 0U) {
                p.fill_rounded_rect(row, 4.0F, au::Color{248, 250, 252});
            }
            p.draw_text(au::Rect{.origin = au::Point{.x = row.origin.x + 4.0F, .y = y + 5.0F},
                                 .size = au::Size{.width = 140.0F, .height = 18.0F}},
                        curves_[i].name, au::Font{.size_pt = 10.0F}, pal::AURORA_TEXT);
            // thumbnail t -> transform(t)
            const au::Rect thumb{.origin = au::Point{.x = row.origin.x + 150.0F, .y = y + 4.0F},
                                 .size = au::Size{.width = 90.0F, .height = 18.0F}};
            p.fill_rect(thumb, au::Color{241, 245, 249});
            std::vector<au::Point> pts;
            for (int s = 0; s <= 20; ++s) {
                const double u = static_cast<double>(s) / 20.0;
                const double cv = curves_[i].curve.transform(u);
                pts.push_back(au::Point{.x = thumb.origin.x + (static_cast<float>(u) * thumb.size.width),
                                        .y = thumb.origin.y + (static_cast<float>(1.0 - cv) * thumb.size.height)});
            }
            p.stroke_polyline(pts, 1.5F, pal::AURORA_PRIMARY);
            // track and ball
            const au::Rect track{.origin = au::Point{.x = row.origin.x + 260.0F, .y = y + 11.0F},
                                 .size = au::Size{.width = 400.0F, .height = 4.0F}};
            p.fill_rounded_rect(track, 2.0F, au::Color{226, 232, 240});
            const double tv = curves_[i].curve.transform(t);
            const float bx = track.origin.x + (static_cast<float>(tv) * track.size.width);
            p.fill_ellipse(au::Rect{.origin = au::Point{.x = bx - 6.0F, .y = track.origin.y - 4.0F},
                                    .size = au::Size{.width = 12.0F, .height = 12.0F}},
                           pal::AURORA_ACCENT);
            char buf[64];
            std::snprintf(buf, sizeof(buf), "t=%.2f -> %.2f", t,
                          tv);  // NOLINT(cppcoreguidelines-pro-type-vararg,hicpp-vararg)
            p.draw_text(au::Rect{.origin = au::Point{.x = row.origin.x + 676.0F, .y = y + 5.0F},
                                 .size = au::Size{.width = 150.0F, .height = 18.0F}},
                        buf, au::Font{.size_pt = 10.0F}, pal::AURORA_MUTED);
        }
    }

  private:
    std::shared_ptr<au::State<double>> t_;
    std::vector<NamedCurve> curves_;
};

class SpringBoard : public au::Widget {
  public:
    SpringBoard(std::shared_ptr<au::State<double>> v) : v_(std::move(v)) { set_focusable(false); }
    [[nodiscard]] auto type_name() const -> const char * override { return "SpringBoard"; }
    auto collect_signals(au::StateSink &out) -> void override {
        if (v_) {
            out.push(*v_);
        }
    }

  protected:
    auto on_layout(const au::Constraints &c, const au::BuildContext & /*ctx*/) -> au::Size override {
        return c.constrain(au::Size{.width = 600.0F, .height = 56.0F});
    }
    auto on_paint(au::Painter &p, const au::Rect &b, const au::BuildContext & /*ctx*/) -> void override {
        const double v = v_ ? v_->get() : 0.0;
        p.fill_rounded_rect(b, 8.0F, pal::AURORA_SURFACE);
        p.draw_rounded_border(b, 8.0F, 1.0F, pal::AURORA_BORDER);
        const float x0 = b.origin.x + 24.0F;
        const float w = b.size.width - 48.0F;
        p.fill_rounded_rect(au::Rect{.origin = au::Point{.x = x0, .y = b.origin.y + 26.0F},
                                     .size = au::Size{.width = w, .height = 4.0F}},
                            2.0F, au::Color{226, 232, 240});
        const float cx = x0 + (static_cast<float>(std::clamp(v, -0.5, 1.5)) * w);
        p.fill_ellipse(au::Rect{.origin = au::Point{.x = cx - 9.0F, .y = b.origin.y + 19.0F},
                                .size = au::Size{.width = 18.0F, .height = 18.0F}},
                       pal::AURORA_PRIMARY);
        char buf[96];
        std::snprintf(buf, sizeof(buf), "spring value = %.4f (target 1.0, overshoot visible when Under-damped)",
                      v);  // NOLINT
        p.draw_text(au::Rect{.origin = au::Point{.x = b.origin.x + 12.0F, .y = b.origin.y + 6.0F},
                             .size = au::Size{.width = b.size.width - 24.0F, .height = 16.0F}},
                    buf, au::Font{.size_pt = 10.0F}, pal::AURORA_TEXT);
    }

  private:
    std::shared_ptr<au::State<double>> v_;
};

class TimelineBoard : public au::Widget {
  public:
    TimelineBoard(std::shared_ptr<au::State<double>> t) : t_(std::move(t)) {
        set_focusable(false);
        set_spec(au::TimelineSpec::sequence().add(0.2).add(0.3).add(0.3).add(0.2).build(),
                 "TimelineSpec::sequence().add(0.2).add(0.3).add(0.3).add(0.2)");
    }
    [[nodiscard]] auto type_name() const -> const char * override { return "TimelineBoard"; }
    auto collect_signals(au::StateSink &out) -> void override {
        if (t_) {
            out.push(*t_);
        }
    }
    auto set_spec(au::TimelineResolved resolved, std::string desc) -> void {
        resolved_ = std::move(resolved);
        desc_ = std::move(desc);
        mark_needs_paint();
    }
    auto desc() const -> const std::string & { return desc_; }

  protected:
    auto on_layout(const au::Constraints &c, const au::BuildContext & /*ctx*/) -> au::Size override {
        return c.constrain(au::Size{.width = 620.0F, .height = 182.0F});
    }
    auto on_paint(au::Painter &p, const au::Rect &b, const au::BuildContext & /*ctx*/) -> void override {
        const double t = t_ ? t_->get() : 0.0;
        p.fill_rounded_rect(b, 8.0F, pal::AURORA_SURFACE);
        p.draw_rounded_border(b, 8.0F, 1.0F, pal::AURORA_BORDER);
        p.draw_text(au::Rect{.origin = au::Point{.x = b.origin.x + 10.0F, .y = b.origin.y + 8.0F},
                             .size = au::Size{.width = b.size.width - 20.0F, .height = 18.0F}},
                    desc_ + "  duration=" + std::to_string(resolved_.duration()) + "s", au::Font{.size_pt = 10.0F},
                    pal::AURORA_MUTED);
        const std::size_t n = std::min<std::size_t>(resolved_.slot_count(), 4U);
        for (std::size_t i = 0; i < n; ++i) {
            const auto in = resolved_.interval(i);
            const double local = in.local(t);
            const float y = b.origin.y + 36.0F + (static_cast<float>(i) * 34.0F);
            // interval timeline bar
            const float bar_x = b.origin.x + 14.0F;
            const float bar_w = b.size.width - 28.0F;
            p.fill_rect(au::Rect{.origin = au::Point{.x = bar_x, .y = y + 8.0F},
                                 .size = au::Size{.width = bar_w, .height = 14.0F}},
                        au::Color{241, 245, 249});
            p.fill_rounded_rect(
                au::Rect{.origin = au::Point{.x = bar_x + (static_cast<float>(in.begin) * bar_w), .y = y + 8.0F},
                         .size = au::Size{.width = std::max(4.0F, static_cast<float>(in.end - in.begin) * bar_w),
                                          .height = 14.0F}},
                3.0F, pal::AURORA_PRIMARY_SOFT);
            // moving block: x glides as slot progress advances, color fades from soft to accent
            const float bx = bar_x + (static_cast<float>(in.begin + ((in.end - in.begin) * local)) * bar_w) - 8.0F;
            const auto col = au::lerp(au::Color{147, 197, 253}, pal::AURORA_PRIMARY, local);
            p.fill_rounded_rect(au::Rect{.origin = au::Point{.x = bx, .y = y + 4.0F},
                                         .size = au::Size{.width = 16.0F, .height = 22.0F}},
                                4.0F, col);
            char buf[80];
            std::snprintf(buf, sizeof(buf), "slot %zu [%.2f, %.2f] local=%.2f", i, in.begin, in.end, local);  // NOLINT
            p.draw_text(au::Rect{.origin = au::Point{.x = bar_x + 4.0F, .y = y - 3.0F},
                                 .size = au::Size{.width = 220.0F, .height = 12.0F}},
                        buf, au::Font{.size_pt = 8.0F}, pal::AURORA_TEXT);
        }
    }

  private:
    std::shared_ptr<au::State<double>> t_;
    au::TimelineResolved resolved_;
    std::string desc_;
};

}  // namespace

// NOLINTNEXTLINE(bugprone-exception-escape)
auto main() -> int {
    // 1 Default
    auto def_t = std::make_shared<au::State<double>>(0.5);
    auto def_board = std::make_shared<CurveBoard>(def_t);
    auto def_playing = std::make_shared<bool>(false);
    auto def_readout =
        std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"t = 0.50 (drag slider or press Play)"});
    auto def_slider = std::make_shared<au::Slider>(*def_t, [def_t, def_readout](double v) -> void {
        def_t->set(v);
        char buf[48];
        std::snprintf(buf, sizeof(buf), "t = %.3f", v);  // NOLINT
        def_readout->set(au::LocalizedString{buf});
    });
    def_slider->set_range(0.0, 1.0);
    def_slider->set_modifier(au::Modifier{}.width(420.0F));
    auto def_timer = std::make_shared<au::Timer>(
        std::chrono::milliseconds(16),
        [](const au::ReadOnlyState<int> &) -> au::Node { return au::Node{au::Text{""}}; },
        [def_t, def_playing, def_readout](int) -> void {
            if (!*def_playing) {
                return;
            }
            double next = def_t->get() + 0.008;
            if (next > 1.0) {
                next = 0.0;
            }
            def_t->set(next);
            char buf[48];
            std::snprintf(buf, sizeof(buf), "t = %.3f (playing)", next);  // NOLINT
            def_readout->set(au::LocalizedString{buf});
        });
    au::Node default_body = au::Column{
        GradientTitle{"Animation curves and springs"},
        au::Text{"1 Default - all 15 curves evaluated at the same t: thumbnail t -> transform(t) plus track ball and "
                 "numeric progress."},
        au::Row{mk_btn("Play / Pause", [def_playing]() { *def_playing = !*def_playing; }), au::Node{def_slider}},
        au::Text{au::TextProps().set_content(*def_readout)},
        au::Node{def_board},
        au::Node{def_timer},
    };

    // 2 Options
    std::vector<au::Node> props;
    props.push_back(
        demo_prop_label("2 Options 1 - CurveKind all 15 values: 14 named kinds + Custom (closure "
                        "Curve(std::function<double(double)>); no lookup table)"));
    {
        const auto curves = all_curves();
        for (const auto &nc : curves) {
            const auto r = nc.curve.transform(0.5);
            char buf[64];
            std::snprintf(buf, sizeof(buf), "%.3f", r);  // NOLINT
            props.emplace_back(au::Text{"CurveKind::" + nc.name + " (kind=" +
                                        std::string{au::to_string(nc.curve.kind())} + ") transform(0.5)=" + buf});
        }
    }
    props.push_back(
        demo_prop_label("2 Options 2 - Curves static factories + Curve clamping + Tween<double/Color/Point>"));
    {
        struct Factory {
            const char *name;
            au::Curve (*fn)();
        };
        const Factory factories[] = {
            {.name = "Curves::linear()", .fn = &au::Curves::linear},
            {.name = "Curves::ease_in()", .fn = &au::Curves::ease_in},
            {.name = "Curves::ease_out()", .fn = &au::Curves::ease_out},
            {.name = "Curves::ease_in_out()", .fn = &au::Curves::ease_in_out},
            {.name = "Curves::ease_in_sine()", .fn = &au::Curves::ease_in_sine},
            {.name = "Curves::ease_out_sine()", .fn = &au::Curves::ease_out_sine},
            {.name = "Curves::ease_in_out_sine()", .fn = &au::Curves::ease_in_out_sine},
            {.name = "Curves::ease_in_quad()", .fn = &au::Curves::ease_in_quad},
            {.name = "Curves::ease_out_quad()", .fn = &au::Curves::ease_out_quad},
            {.name = "Curves::ease_in_out_quad()", .fn = &au::Curves::ease_in_out_quad},
            {.name = "Curves::ease_in_cubic()", .fn = &au::Curves::ease_in_cubic},
            {.name = "Curves::ease_out_cubic()", .fn = &au::Curves::ease_out_cubic},
            {.name = "Curves::ease_in_out_cubic()", .fn = &au::Curves::ease_in_out_cubic},
            {.name = "Curves::bounce_out()", .fn = &au::Curves::bounce_out},
        };
        std::string line;
        for (const auto &f : factories) {
            char buf[64];
            std::snprintf(buf, sizeof(buf), "%s=%.2f ", f.name, f.fn().transform(0.25));  // NOLINT
            line += buf;
        }
        props.emplace_back(au::Text{"14 Curves factories @t=0.25: " + line});
        const au::Curve custom([](double t) -> double { return t * t * t; });
        const au::Curve unset(au::CurveKind::Custom);
        props.emplace_back(au::Text{
            "Curve(closure t^3): kind=" + std::string{au::to_string(custom.kind())} +
            " transform(0.5)=" + std::to_string(custom.transform(0.5)) + "; input clamp transform(-0.5)=" +
            std::to_string(custom.transform(-0.5)) + " transform(1.5)=" + std::to_string(custom.transform(1.5)) +
            "; Curve(Custom) with empty fn falls back linear transform(0.3)=" + std::to_string(unset.transform(0.3))});
        au::Tween<double> td(0.0, 100.0, au::Curve{au::CurveKind::EaseIn});
        const double mid = td.value(0.5);
        td.set_begin(20.0);
        td.set_end(120.0);
        td.set_curve(au::Curves::linear());
        props.emplace_back(
            au::Text{"Tween<double>(0,100,EaseIn).value(0.5)=" + std::to_string(mid) +
                     "; set_begin(20) set_end(120) set_curve(linear) -> value(0.25)=" + std::to_string(td.value(0.25)) +
                     " begin=" + std::to_string(td.begin()) + " end=" + std::to_string(td.end())});
        au::Tween<au::Color> tc(au::Color{0, 0, 0}, au::Color{255, 255, 255});
        const auto cmid = tc.value(0.5);
        au::Tween<au::Point> tp(au::Point{.x = 0.0F, .y = 10.0F}, au::Point{.x = 100.0F, .y = 50.0F});
        const auto pmid = tp.value(0.5);
        props.emplace_back(au::Text{
            "Tween<Color> lerp at 0.5 -> rgb(" + std::to_string(cmid.r) + "," + std::to_string(cmid.g) + "," +
            std::to_string(cmid.b) + "); Tween<Point> at 0.5 -> (" + std::to_string(static_cast<int>(pmid.x)) + "," +
            std::to_string(static_cast<int>(pmid.y)) + "); lerp overloads: double/Point/Size/Color/EdgeInsets/Rect"});
    }
    props.push_back(
        demo_prop_label("2 Options 3 - TimelineSpec composition (actual API; Sequence/Parallel/Staggered are "
                        "TimelineSpec combinators)"));
    {
        const auto seq =
            au::TimelineSpec::sequence().add(0.2).add(au::TimelineSpec::parallel().add(0.3).add(0.5)).add(0.1).build();
        const auto par = au::TimelineSpec::parallel().add(0.3).add(0.6).add(0.4).build();
        const auto stag = au::TimelineSpec::staggered(0.25, 0.1, 4).build();
        std::string s;
        for (std::size_t i = 0; i < seq.slot_count(); ++i) {
            char buf[64];
            std::snprintf(buf, sizeof(buf), "[%.2f,%.2f] ", seq.interval(i).begin, seq.interval(i).end);  // NOLINT
            s += buf;
        }
        props.emplace_back(au::Text{"TimelineSpec::sequence().add(0.2).add(parallel(0.3,0.5)).add(0.1): duration=" +
                                    std::to_string(seq.duration()) + " slots=" + std::to_string(seq.slot_count()) +
                                    " " + s});
        props.emplace_back(
            au::Text{"TimelineSpec::parallel().add(0.3).add(0.6).add(0.4): duration=" + std::to_string(par.duration()) +
                     " slots=" + std::to_string(par.slot_count()) + "; TimelineSpec::staggered(0.25,0.1,4): duration=" +
                     std::to_string(stag.duration()) + " slots=" + std::to_string(stag.slot_count()) + " slot3=[" +
                     std::to_string(stag.interval(3).begin) + "," + std::to_string(stag.interval(3).end) + "]"});
        props.emplace_back(
            au::Text{"TimelineInterval{begin,end}: contains(t) / local(t) clamps outside interval (before -> 0, after "
                     "-> 1), zero-width degenerates to earlier/later extremes"});
    }
    props.push_back(
        demo_prop_label("2 Options 4 - SpringDescription fields + damping_ratio + SpringSimulation closed form + "
                        "SpringAnimation driver"));
    {
        const au::SpringDescription d;
        const au::SpringDescription ud{.stiffness = 200.0, .damping = 6.0, .mass = 1.0};
        const auto ratio_d = d.damping_ratio();
        const auto ratio_u = ud.damping_ratio();
        const char *cls_d = ratio_d < 1.0 ? "Under" : (ratio_d > 1.0 ? "Over" : "Critical");
        const char *cls_u = ratio_u < 1.0 ? "Under" : (ratio_u > 1.0 ? "Over" : "Critical");
        const au::SpringSimulation sim(ud, 0.0, 1.0);
        props.emplace_back(au::Text{"SpringDescription defaults: stiffness=" + std::to_string(d.stiffness) +
                                    " damping=" + std::to_string(d.damping) + " mass=" + std::to_string(d.mass) +
                                    " -> natural_frequency=" + std::to_string(d.natural_frequency()) +
                                    " damping_ratio=" + std::to_string(ratio_d) + " class=" + cls_d});
        props.emplace_back(
            au::Text{"SpringDescription(200,6,1): damping_ratio=" + std::to_string(ratio_u) + " class=" + cls_u +
                     "; SpringSimulation(0->1) value(0)=" + std::to_string(sim.value(0.0)) +
                     " value(0.1)=" + std::to_string(sim.value(0.1)) + " value(0.5)=" + std::to_string(sim.value(0.5)) +
                     " is_settled(3.0)=" + (sim.is_settled(3.0) ? "true" : "false")});
        props.emplace_back(au::Text{
            "SpringAnimation(const State<double>& target): animate_to(target, spring, initial_velocity, tolerance) -> "
            "tick(dt) or attach(Animator&); set_range(lo,hi) clamps overshoot; is_settled stops frames"});
    }
    au::Node props_body = demo_group(std::move(props), 4.0F);

    // 3 Combinations
    std::vector<au::Node> comb;

    // 3.1 curve board with play slider (same board reused)
    comb.push_back(
        demo_prop_label("3 Combinations 1 - 15-curve synchronized selection board (play/pause + t slider; compare "
                        "EaseIn slow start vs EaseOut fast start vs BounceOut)"));
    auto comb_t = std::make_shared<au::State<double>>(0.5);
    auto comb_board = std::make_shared<CurveBoard>(comb_t);
    auto comb_playing = std::make_shared<bool>(false);
    auto comb_slider = std::make_shared<au::Slider>(*comb_t, [comb_t](double v) { comb_t->set(v); });
    comb_slider->set_range(0.0, 1.0);
    comb_slider->set_modifier(au::Modifier{}.width(360.0F));
    auto comb_timer = std::make_shared<au::Timer>(
        std::chrono::milliseconds(16),
        [](const au::ReadOnlyState<int> &) -> au::Node { return au::Node{au::Text{""}}; },
        [comb_t, comb_playing](int) -> void {
            if (!*comb_playing) {
                return;
            }
            double n = comb_t->get() + 0.008;
            comb_t->set(n > 1.0 ? 0.0 : n);
        });
    comb.emplace_back(
        au::Row{mk_btn("Play / Pause", [comb_playing]() { *comb_playing = !*comb_playing; }), au::Node{comb_slider}});
    comb.emplace_back(comb_board);
    comb.emplace_back(comb_timer);

    // 3.2 spring tuning
    comb.push_back(demo_prop_label(
        "3 Combinations 2 - spring stiffness/damping/mass sliders + damping ratio classification + kick"));
    auto k_state = std::make_shared<au::State<double>>(170.0);
    auto c_state = std::make_shared<au::State<double>>(26.0);
    auto m_state = std::make_shared<au::State<double>>(1.0);
    auto spring_val = std::make_shared<au::State<double>>(0.0);
    auto spring_anim = std::make_shared<au::SpringAnimation>(*spring_val);
    auto spring_board = std::make_shared<SpringBoard>(spring_val);
    auto spring_label = std::make_shared<au::State<au::LocalizedString>>(
        au::LocalizedString{"spring: stiffness=170 damping=26 mass=1 ratio=0.997 class=Under"});
    auto spring_target = std::make_shared<double>(1.0);
    auto spring_refresh = [k_state, c_state, m_state, spring_label]() -> void {
        const au::SpringDescription d{.stiffness = k_state->get(), .damping = c_state->get(), .mass = m_state->get()};
        const double ratio = d.damping_ratio();
        const char *cls = ratio < 0.999 ? "Under" : (ratio > 1.001 ? "Over" : "Critical");
        char buf[160];
        std::snprintf(buf, sizeof(buf),
                      "spring: stiffness=%.0f damping=%.1f mass=%.2f ratio=%.3f class=%s (natural_frequency=%.2f)",
                      d.stiffness, d.damping, d.mass, ratio, cls, d.natural_frequency());  // NOLINT
        spring_label->set(au::LocalizedString{buf});
    };
    auto mk_slider = [](const std::shared_ptr<au::State<double>> &st, double lo, double hi, double step,
                        const std::function<void()> &refresh) -> au::Node {
        auto s = std::make_shared<au::Slider>(*st, [st, refresh](double v) -> void {
            st->set(v);
            if (refresh) {
                refresh();
            }
        });
        s->set_range(lo, hi);
        s->set_step(step);
        s->set_modifier(au::Modifier{}.width(260.0F));
        return au::Node{s};
    };
    auto kick = [k_state, c_state, m_state, spring_anim, spring_target, spring_label]() -> void {
        const au::SpringDescription d{.stiffness = k_state->get(), .damping = c_state->get(), .mass = m_state->get()};
        *spring_target = (*spring_target > 0.5) ? 0.0 : 1.0;
        spring_anim->animate_to(*spring_target, d, 0.0, 0.01);
        char buf[160];
        std::snprintf(buf, sizeof(buf), "kick -> target %.0f (stiffness=%.0f damping=%.1f mass=%.2f ratio=%.3f)",
                      *spring_target, d.stiffness, d.damping, d.mass, d.damping_ratio());  // NOLINT
        spring_label->set(au::LocalizedString{buf});
    };
    auto preset = [k_state, c_state, m_state, spring_refresh](double k, double c, double m) -> void {
        k_state->set(k);
        c_state->set(c);
        m_state->set(m);
        spring_refresh();
    };
    spring_refresh();
    auto spring_timer = std::make_shared<au::Timer>(
        std::chrono::milliseconds(16),
        [](const au::ReadOnlyState<int> &) -> au::Node { return au::Node{au::Text{""}}; },
        [spring_anim](int) -> void { spring_anim->tick(1.0 / 60.0); });
    comb.emplace_back(au::Text{"stiffness 50..400 (Slider)"});
    comb.push_back(mk_slider(k_state, 50.0, 400.0, 10.0, spring_refresh));
    comb.emplace_back(au::Text{"damping 2..50 (Slider)"});
    comb.push_back(mk_slider(c_state, 2.0, 50.0, 1.0, spring_refresh));
    comb.emplace_back(au::Text{"mass 0.5..4 (Slider)"});
    comb.push_back(mk_slider(m_state, 0.5, 4.0, 0.25, spring_refresh));
    comb.emplace_back(au::Row{mk_btn("kick (animate_to)", kick),
                              mk_btn("preset default (170,26,1)", [preset]() { preset(170.0, 26.0, 1.0); }),
                              mk_btn("preset low damping (200,6,1)", [preset]() { preset(200.0, 6.0, 1.0); }),
                              mk_btn("preset high damping (120,40,1)", [preset]() { preset(120.0, 40.0, 1.0); })});
    comb.emplace_back(au::Text{au::TextProps().set_content(*spring_label)});
    comb.emplace_back(spring_board);
    comb.emplace_back(spring_timer);

    // 3.3 timeline compositions
    comb.push_back(demo_prop_label(
        "3 Combinations 3 - TimelineSpec Sequence / Parallel / Staggered driving four blocks on one shared t"));
    auto tl_t = std::make_shared<au::State<double>>(0.35);
    auto tl_board = std::make_shared<TimelineBoard>(tl_t);
    auto tl_playing = std::make_shared<bool>(false);
    auto tl_slider = std::make_shared<au::Slider>(*tl_t, [tl_t](double v) { tl_t->set(v); });
    tl_slider->set_range(0.0, 1.0);
    tl_slider->set_modifier(au::Modifier{}.width(360.0F));
    auto tl_timer = std::make_shared<au::Timer>(
        std::chrono::milliseconds(16),
        [](const au::ReadOnlyState<int> &) -> au::Node { return au::Node{au::Text{""}}; },
        [tl_t, tl_playing](int) -> void {
            if (!*tl_playing) {
                return;
            }
            double n = tl_t->get() + 0.008;
            tl_t->set(n > 1.0 ? 0.0 : n);
        });
    auto mode_seq = mk_btn("Sequence (0.2,0.3,0.3,0.2)", [tl_board]() {
        tl_board->set_spec(au::TimelineSpec::sequence().add(0.2).add(0.3).add(0.3).add(0.2).build(),
                           "Sequence four segments back-to-back");
    });
    auto mode_par = mk_btn("Parallel (0.4,0.7,0.5,0.8)", [tl_board]() {
        tl_board->set_spec(au::TimelineSpec::parallel().add(0.4).add(0.7).add(0.5).add(0.8).build(),
                           "Parallel all start at 0, group length max");
    });
    auto mode_stag = mk_btn("Staggered (0.25, gap 0.1, count 4)", [tl_board]() {
        tl_board->set_spec(au::TimelineSpec::staggered(0.25, 0.1, 4).build(), "Staggered waves: i*(item+gap)");
    });
    comb.emplace_back(au::Row{mode_seq, mode_par, mode_stag});
    comb.emplace_back(
        au::Row{mk_btn("Play / Pause", [tl_playing]() { *tl_playing = !*tl_playing; }), au::Node{tl_slider}});
    comb.emplace_back(tl_board);
    comb.emplace_back(tl_timer);
    comb.emplace_back(
        au::Text{"Keyframes and AnimationController repeat/reverse basics are covered by the preserved animation demo; "
                 "this board focuses on Curve/Tween/TimelineSpec/Spring."});

    return run_sections_demo(std::move(default_body), std::move(props_body), demo_group(std::move(comb), 5.0F),
                             "Animation curves · Aurora Demo", 960.0F, 1260.0F, "animation_curves");
}
