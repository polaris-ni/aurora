// Gesture recognizers demo (non-control, three sections):
//   1 Default    - DragRecognizer moves a card once pointer travel exceeds default slop 8dp (axis auto-detected).
//   2 Options    - DragRecognizer slop options 4/20/40; PinchRecognizer scale(); RotationRecognizer angle_delta();
//                  DragToDismiss(DragAxis, travel, SpringDescription): DragAxis None/Horizontal/Vertical, set_travel,
//                  progress, on_release, on_dismissed, tick, is_animating/is_dragging/axis.
//   3 Combinations - slop slider + axis/delta readout; synthetic two-finger TouchEvent sequences (open/close/rotate)
//   drive
//                  Pinch/Rotation and scale/rotate a card with finger dots + connecting line; DragToDismiss horizontal
//                  swipe with travel 80/160, opacity/offset bound to progress, spring tick, reset after dismissed.
#include <algorithm>
#include <chrono>
#include <cmath>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "aurora/animation/spring.h"
#include "aurora/app/scheduler.h"
#include "aurora/event/event.h"
#include "aurora/event/gesture.h"
#include "demo_common.h"

namespace {

class DragPanel : public au::Widget {
  public:
    DragPanel(std::string caption, double slop, float w, float h) : caption_(std::move(caption)), w_(w), h_(h) {
        rec = std::make_shared<au::DragRecognizer>();
        rec->slop = slop;
        out = std::make_shared<au::State<au::LocalizedString>>(
            au::LocalizedString{"DragRecognizer: idle (slop=" + std::to_string(static_cast<int>(slop)) + "dp)"});
    }
    std::shared_ptr<au::DragRecognizer> rec;
    std::shared_ptr<au::State<au::LocalizedString>> out;
    [[nodiscard]] auto type_name() const -> const char * override { return "DragPanel"; }
    void refresh() {
        const au::Point d = rec->delta();
        out->set(au::LocalizedString{
            std::string{"dragging="} + (rec->is_dragging() ? "true" : "false") + " axis=" +
            std::string{au::to_string(rec->axis())} + " delta=(" + std::to_string(static_cast<int>(d.x)) + "," +
            std::to_string(static_cast<int>(d.y)) + ")" + " slop=" + std::to_string(static_cast<int>(rec->slop))});
        mark_needs_paint();
    }

  protected:
    auto on_layout(const au::Constraints &c, const au::BuildContext & /*ctx*/) -> au::Size override {
        return c.constrain(au::Size{.width = w_, .height = h_});
    }
    auto on_paint(au::Painter &p, const au::Rect &b, const au::BuildContext & /*ctx*/) -> void override {
        p.fill_rounded_rect(b, 8.0F, pal::AURORA_BG);
        p.draw_rounded_border(b, 8.0F, 1.0F, pal::AURORA_BORDER);
        p.draw_text(au::Rect{.origin = au::Point{.x = b.origin.x + 8.0F, .y = b.origin.y + 6.0F},
                             .size = au::Size{.width = b.size.width - 16.0F, .height = 16.0F}},
                    caption_, au::Font{.size_pt = 10.0F}, pal::AURORA_MUTED);
        const au::Point d = rec->delta();
        float cx = b.origin.x + ((b.size.width - 96.0F) / 2.0F) + std::clamp(d.x * 0.5F, -40.0F, 40.0F);
        float cy = b.origin.y + 34.0F + std::clamp(d.y * 0.5F, -8.0F, std::max(-8.0F, b.size.height - 76.0F));
        cx = std::clamp(cx, b.origin.x + 4.0F, b.origin.x + b.size.width - 100.0F);
        const au::Rect card{.origin = au::Point{.x = cx, .y = cy}, .size = au::Size{.width = 96.0F, .height = 40.0F}};
        p.fill_rounded_rect(card, 8.0F, rec->is_dragging() ? pal::AURORA_ACCENT : pal::AURORA_PRIMARY);
        p.draw_text(au::Rect{.origin = au::Point{.x = cx + 8.0F, .y = cy + 11.0F},
                             .size = au::Size{.width = 80.0F, .height = 18.0F}},
                    rec->is_dragging() ? "drag" : "drag me", au::Font{.size_pt = 11.0F}, pal::AURORA_TEXT);
    }
    auto on_pointer_event(au::MouseEvent &e) -> void override {
        rec->on_mouse(e);
        refresh();
        e.is_handled = true;
    }

  private:
    std::string caption_;
    float w_;
    float h_;
};

class TouchDots : public au::Widget {
  public:
    TouchDots(std::shared_ptr<std::vector<au::TouchPoint>> pts) : pts_(std::move(pts)) {}
    [[nodiscard]] auto type_name() const -> const char * override { return "TouchDots"; }

  protected:
    auto on_layout(const au::Constraints &c, const au::BuildContext & /*ctx*/) -> au::Size override {
        return c.constrain(au::Size{.width = 320.0F, .height = 190.0F});
    }
    auto on_paint(au::Painter &p, const au::Rect &b, const au::BuildContext & /*ctx*/) -> void override {
        p.fill_rounded_rect(b, 8.0F, pal::AURORA_BG);
        p.draw_rounded_border(b, 8.0F, 1.0F, pal::AURORA_BORDER);
        if (pts_->size() >= 2) {
            const au::Point a{.x = b.origin.x + (*pts_)[0].position.x, .y = b.origin.y + (*pts_)[0].position.y};
            const au::Point c{.x = b.origin.x + (*pts_)[1].position.x, .y = b.origin.y + (*pts_)[1].position.y};
            constexpr int steps = 24;
            for (int i = 0; i <= steps; ++i) {
                const float t = static_cast<float>(i) / static_cast<float>(steps);
                p.fill_rect(au::Rect{.origin = au::Point{.x = a.x + ((c.x - a.x) * t), .y = a.y + ((c.y - a.y) * t)},
                                     .size = au::Size{.width = 2.0F, .height = 2.0F}},
                            pal::AURORA_MUTED);
            }
            p.fill_rounded_rect(au::Rect{.origin = au::Point{.x = a.x - 10.0F, .y = a.y - 10.0F},
                                         .size = au::Size{.width = 20.0F, .height = 20.0F}},
                                10.0F, pal::AURORA_PRIMARY);
            p.fill_rounded_rect(au::Rect{.origin = au::Point{.x = c.x - 10.0F, .y = c.y - 10.0F},
                                         .size = au::Size{.width = 20.0F, .height = 20.0F}},
                                10.0F, pal::AURORA_ACCENT);
        }
        if (!pts_->empty() && pts_->size() < 2) {
            const au::Point a{.x = b.origin.x + (*pts_)[0].position.x, .y = b.origin.y + (*pts_)[0].position.y};
            p.fill_rounded_rect(au::Rect{.origin = au::Point{.x = a.x - 9.0F, .y = a.y - 9.0F},
                                         .size = au::Size{.width = 18.0F, .height = 18.0F}},
                                9.0F, pal::AURORA_PRIMARY);
        }
    }

  private:
    std::shared_ptr<std::vector<au::TouchPoint>> pts_;
};

class DismissSurface : public au::Widget {
  public:
    explicit DismissSurface(std::shared_ptr<au::State<au::LocalizedString>> out) : out_(std::move(out)) { make(); }
    [[nodiscard]] auto type_name() const -> const char * override { return "DismissSurface"; }
    void set_travel(double t) {
        travel_ = t;
        if (dtd_) {
            dtd_->set_travel(t);
        }
        refresh();
    }
    double travel() const { return travel_; }
    void reset_card() {
        dismissed_ = false;
        make();
        refresh();
        mark_needs_paint();
    }

  protected:
    auto on_layout(const au::Constraints &c, const au::BuildContext & /*ctx*/) -> au::Size override {
        return c.constrain(au::Size{.width = 360.0F, .height = 120.0F});
    }
    void on_mount(const au::BuildContext &ctx) override {
        au::Widget::on_mount(ctx);
        if (auto *s = au::Scheduler::current(); s != nullptr) {
            timer_ = s->set_interval(std::chrono::milliseconds(16), [this]() -> void {
                if (dtd_ && dtd_->is_animating()) {
                    dtd_->tick(0.016);
                    refresh();
                    mark_needs_paint();
                }
            });
        }
    }
    void on_unmount(const au::BuildContext &ctx) override {
        timer_.cancel();
        au::Widget::on_unmount(ctx);
    }
    auto on_paint(au::Painter &p, const au::Rect &b, const au::BuildContext & /*ctx*/) -> void override {
        p.fill_rounded_rect(b, 8.0F, pal::AURORA_BG);
        p.draw_rounded_border(b, 8.0F, 1.0F, pal::AURORA_BORDER);
        p.draw_text(au::Rect{.origin = au::Point{.x = b.origin.x + 10.0F, .y = b.origin.y + 6.0F},
                             .size = au::Size{.width = 300.0F, .height = 16.0F}},
                    "DragToDismiss: press and drag card horizontally, release to dismiss/spring back",
                    au::Font{.size_pt = 10.0F}, pal::AURORA_MUTED);
        if (dismissed_) {
            p.draw_text(au::Rect{.origin = au::Point{.x = b.origin.x + 90.0F, .y = b.origin.y + 50.0F},
                                 .size = au::Size{.width = 200.0F, .height = 24.0F}},
                        "dismissed! press Reset card", au::Font{.size_pt = 14.0F}, pal::AURORA_DANGER);
            return;
        }
        const double prog = dtd_ ? dtd_->progress().get() : 0.0;
        const float dx = static_cast<float>(prog) * 250.0F;
        const au::Rect card{.origin = au::Point{.x = b.origin.x + 16.0F + dx, .y = b.origin.y + 38.0F},
                            .size = au::Size{.width = 120.0F, .height = 58.0F}};
        const auto alpha = static_cast<std::uint8_t>(255.0 * (1.0 - (prog * 0.7)));
        p.fill_rounded_rect(card, 10.0F, pal::AURORA_PRIMARY.with_alpha(alpha));
        p.draw_text(au::Rect{.origin = au::Point{.x = card.origin.x + 8.0F, .y = card.origin.y + 18.0F},
                             .size = au::Size{.width = 104.0F, .height = 20.0F}},
                    "swipe me", au::Font{.size_pt = 12.0F}, pal::AURORA_TEXT.with_alpha(alpha));
    }
    auto on_pointer_event(au::MouseEvent &e) -> void override {
        if (!dtd_ || dismissed_) {
            return;
        }
        dtd_->on_mouse(e);
        if (e.action == au::MouseAction::Release) {
            dtd_->on_release();
        } else if (e.action == au::MouseAction::Press) {
            dismissed_ = false;
        }
        refresh();
        mark_needs_paint();
        e.is_handled = true;
    }

  private:
    void make() {
        dtd_ = std::make_shared<au::DragToDismiss>(au::DragAxis::Horizontal, travel_, au::SpringDescription{});
        dtd_->on_dismissed([this]() -> void {
            dismissed_ = true;
            ++dismissed_count_;
            if (out_) {
                out_->set(au::LocalizedString{"DISMISSED count=" + std::to_string(dismissed_count_) + " progress=1.0"});
            }
            mark_needs_paint();
        });
    }
    void refresh() {
        if (!out_ || !dtd_) {
            return;
        }
        std::string state = "progress=" + std::to_string(static_cast<int>(dtd_->progress().get() * 100.0)) + "%";
        state += " dragging=" + std::string(dtd_->is_dragging() ? "true" : "false");
        state += " animating=" + std::string(dtd_->is_animating() ? "true" : "false");
        state += " axis=" + std::string{au::to_string(dtd_->axis())};
        state += " travel=" + std::to_string(static_cast<int>(travel_));
        state += " dismissed_count=" + std::to_string(dismissed_count_);
        if (!dismissed_) {
            out_->set(au::LocalizedString{state});
        }
    }
    std::shared_ptr<au::State<au::LocalizedString>> out_;
    std::shared_ptr<au::DragToDismiss> dtd_;
    au::TimerHandle timer_;
    double travel_ = 120.0;
    bool dismissed_ = false;
    int dismissed_count_ = 0;
};

auto feed_two_fingers(au::PinchRecognizer &pinch, au::RotationRecognizer &rot, std::vector<au::TouchPoint> &pts,
                      float angle_rad, float radius) -> void {
    const au::Point center{.x = 160.0F, .y = 95.0F};
    const float x1 = center.x + (radius * std::cos(angle_rad));
    const float y1 = center.y + (radius * std::sin(angle_rad));
    const float x2 = center.x - (radius * std::cos(angle_rad));
    const float y2 = center.y - (radius * std::sin(angle_rad));
    au::TouchEvent e;
    e.points.push_back(au::TouchPoint{.id = 1,
                                      .position = au::Point{.x = x1, .y = y1},
                                      .prev_position = au::Point{.x = x1, .y = y1},
                                      .is_active = true});
    e.points.push_back(au::TouchPoint{.id = 2,
                                      .position = au::Point{.x = x2, .y = y2},
                                      .prev_position = au::Point{.x = x2, .y = y2},
                                      .is_active = true});
    pts.assign(e.points.begin(), e.points.end());
    pinch.on_touch(e);
    rot.on_touch(e);
}

}  // namespace

// NOLINTNEXTLINE(bugprone-exception-escape)
auto main() -> int {
    // 1 Default
    auto def_panel =
        std::make_shared<DragPanel>("1 Default - DragRecognizer (slop=8dp, auto axis)", 8.0, 360.0F, 130.0F);
    au::Node default_body = au::Column{
        GradientTitle{"Gesture recognizers"},
        au::Text{"1 Default - press and drag the card; position follows once travel exceeds default slop (8dp)"},
        au::Node{def_panel},
        au::Text{au::TextProps().set_content(*def_panel->out)},
    };

    // 2 Options
    std::vector<au::Node> props;
    props.push_back(
        demo_prop_label("2 Options - DragRecognizer slop 4 / 20 / 40 dp (axis() derived from actual movement)"));
    for (double slop : {4.0, 20.0, 40.0}) {
        auto panel = std::make_shared<DragPanel>("DragRecognizer slop=" + std::to_string(static_cast<int>(slop)), slop,
                                                 300.0F, 116.0F);
        props.emplace_back(au::Row{au::Node{panel}, au::Text{au::TextProps().set_content(*panel->out)}});
    }
    props.push_back(
        demo_prop_label("PinchRecognizer.scale() / RotationRecognizer.angle_delta() synthetic touch result"));
    au::PinchRecognizer sample_pinch;
    au::RotationRecognizer sample_rot;
    std::vector<au::TouchPoint> sample_pts;
    feed_two_fingers(sample_pinch, sample_rot, sample_pts, 0.0F, 40.0F);
    feed_two_fingers(sample_pinch, sample_rot, sample_pts, 0.5F, 80.0F);
    props.emplace_back(
        au::Text{"synthetic pinch: 40dp -> 80dp => scale()=" + std::to_string(sample_pinch.scale()) +
                 " is_active=" + (sample_pinch.is_active() ? "true" : "false") +
                 " | synthetic rotation 0 -> 0.5rad => angle_delta()=" + std::to_string(sample_rot.angle_delta()) +
                 " is_active=" + (sample_rot.is_active() ? "true" : "false")});
    props.push_back(demo_prop_label("DragToDismiss(DragAxis, travel_distance_dp, SpringDescription)"));
    props.emplace_back(
        au::Text{"DragAxis enum: None | Horizontal | Vertical; constructor: DragToDismiss(axis, travel_distance_dp, "
                 "SpringDescription{stiffness=170, damping=26, mass=1})"});
    props.emplace_back(
        au::Text{"methods: set_travel(double) | progress() const State<double>& | on_release() | on_dismissed(cb) | "
                 "tick(dt_seconds) | is_animating() | is_dragging() | axis()"});
    props.emplace_back(
        au::Text{"sample instances: DragToDismiss(Horizontal, 80, spring) and (Horizontal, 160, spring); Vertical -> "
                 "None axis only changes travel projection"});
    au::Node props_body = demo_group(std::move(props), 6.0F);

    // 3 Combinations
    auto slop_state = std::make_shared<au::State<double>>(30.0);
    auto slop_panel = std::make_shared<DragPanel>("slop slider control", 8.0, 340.0F, 126.0F);
    auto slop_apply = [slop_state, slop_panel]() -> void {
        slop_panel->rec->slop = 4.0 + (slop_state->get() * 0.36);
        slop_panel->refresh();
    };
    auto slop_slider = std::make_shared<au::Slider>(*slop_state, [slop_apply](double) -> void { slop_apply(); });
    slop_slider->set_modifier(au::Modifier{}.width(220.0F));
    auto reset_drag =
        std::make_shared<au::Button>(au::ButtonProps().set_label("reset DragRecognizer (slop reset display)"));
    reset_drag->on_click = [slop_panel]() -> void {
        (*slop_panel->rec).reset();
        slop_panel->refresh();
    };

    auto synth_pts = std::make_shared<std::vector<au::TouchPoint>>();
    auto dots = std::make_shared<TouchDots>(synth_pts);
    auto pinch_rec = std::make_shared<au::PinchRecognizer>();
    auto rot_rec = std::make_shared<au::RotationRecognizer>();
    auto tf_card = std::make_shared<au::Text>("two-finger card");
    auto tf_label = std::make_shared<au::State<au::LocalizedString>>(
        au::LocalizedString{"simulated two-finger: scale=1.00 angle=0.0deg"});
    auto tf_apply = [tf_card, tf_label](float sc, float deg) -> void {
        tf_card->set_modifier(au::Modifier{}
                                  .size(150.0F, 64.0F)
                                  .padding(10.0F)
                                  .background(pal::AURORA_PRIMARY_SOFT)
                                  .scale(std::clamp(sc, 0.6F, 1.8F))
                                  .rotate(deg));
        tf_label->set(au::LocalizedString{"simulated two-finger: scale=" + std::to_string(sc).substr(0, 4) +
                                          " angle=" + std::to_string(static_cast<int>(deg)) + "deg"});
    };
    auto active_timer = std::make_shared<au::TimerHandle>();
    auto start_sim = [=](int mode) -> void {  // mode 0 open, 1 close, 2 rotate cw
        active_timer->cancel();
        (*pinch_rec).reset();
        (*rot_rec).reset();
        const int total_steps = 12;
        auto step = std::make_shared<int>(0);
        auto *sched = au::Scheduler::current();
        if (sched == nullptr) {
            feed_two_fingers(*pinch_rec, *rot_rec, *synth_pts, mode == 2 ? 1.0472F : 0.0F, mode == 1 ? 24.0F : 80.0F);
            tf_apply(pinch_rec->scale(), rot_rec->angle_delta() * 57.2958F);
            dots->mark_needs_paint();
            return;
        }
        *active_timer = sched->set_interval(std::chrono::milliseconds(20), [=]() -> void {
            if (*step >= total_steps) {
                active_timer->cancel();
                return;
            }
            const float t = static_cast<float>(*step) / static_cast<float>(total_steps - 1);
            float radius = 40.0F;
            float angle = 0.0F;
            if (mode == 0) {
                radius = 40.0F + (40.0F * t);
            } else if (mode == 1) {
                radius = 80.0F - (40.0F * t);
            } else {
                angle = 1.0472F * t;
            }
            feed_two_fingers(*pinch_rec, *rot_rec, *synth_pts, angle, radius);
            tf_apply(pinch_rec->scale(), rot_rec->angle_delta() * 57.2958F);
            dots->mark_needs_paint();
            ++*step;
        });
    };
    auto btn_open = std::make_shared<au::Button>(au::ButtonProps().set_label("simulate two-finger spread (scale up)"));
    btn_open->on_click = [start_sim]() -> void { start_sim(0); };
    auto btn_close =
        std::make_shared<au::Button>(au::ButtonProps().set_label("simulate two-finger pinch (scale down)"));
    btn_close->on_click = [start_sim]() -> void { start_sim(1); };
    auto btn_rot = std::make_shared<au::Button>(au::ButtonProps().set_label("simulate two-finger clockwise rotate"));
    btn_rot->on_click = [start_sim]() -> void { start_sim(2); };

    auto dismiss_out = std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{
        "DragToDismiss: progress=0% dragging=false animating=false axis=Horizontal travel=120 dismissed_count=0"});
    auto dismiss_surface = std::make_shared<DismissSurface>(dismiss_out);
    auto travel_btn = std::make_shared<au::Button>(au::ButtonProps().set_label("toggle travel 120 / 80 / 160 dp"));
    travel_btn->on_click = [dismiss_surface]() -> void {
        const double cur = dismiss_surface->travel();
        dismiss_surface->set_travel(cur == 120.0 ? 80.0 : (cur == 80.0 ? 160.0 : 120.0));
    };
    auto reset_card = std::make_shared<au::Button>(au::ButtonProps().set_label("reset dismissed card"));
    reset_card->on_click = [dismiss_surface]() -> void { dismiss_surface->reset_card(); };

    au::Node linkages_body = au::Column{
        demo_prop_label("3 Combinations 1 - slop slider (4..40dp) + axis/delta/is_dragging readout"),
        au::Row{au::Node{slop_slider}, au::Node{reset_drag}},
        au::Node{slop_panel},
        au::Text{au::TextProps().set_content(*slop_panel->out)},
        demo_prop_label(
            "3 Combinations 2 - synthetic two-finger TouchEvent sequences drive Pinch/Rotation + scale/rotate card"),
        au::Row{au::Node{btn_open}, au::Node{btn_close}, au::Node{btn_rot}},
        au::Row{au::Node{dots}, au::Node{tf_card}},
        au::Text{au::TextProps().set_content(*tf_label)},
        demo_prop_label(
            "3 Combinations 3 - DragToDismiss progress-bound opacity/offset + spring tick + dismissed reset"),
        au::Node{dismiss_surface},
        au::Row{au::Node{travel_btn}, au::Node{reset_card}},
        au::Text{au::TextProps().set_content(*dismiss_out)},
    };
    au::Node linkages_wrapped = demo_group({std::move(linkages_body)}, 5.0F);

    return run_sections_demo(std::move(default_body), std::move(props_body), std::move(linkages_wrapped),
                             "Gesture recognizers · Aurora Demo", 960.0F, 900.0F, "gestures");
}
