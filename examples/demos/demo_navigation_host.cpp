// NavigatorHost + TransitionLayer widget demo (three sections):
//   1 Default    - NavigatorHost(Animator&) showing the initial route, driven by NavigatorHost::push/pop.
//   2 Properties - stack operations (push / push_replacement / pop / pop_to_root / open_uri),
//                  navigator().set_max_depth, interactive pop trio, edge-swipe setters, and
//                  TransitionLayer construction (kind x progress x reverse x old/new roots x hero registry).
//   3 Linkages   - route tree structure (Provider wrapper vs TransitionLayer during flight),
//                  fast pop/re-push during an in-flight slow transition, focus probe across route switches.
#include <chrono>
#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "aurora/animation/animator.h"
#include "aurora/navigation/hero.h"
#include "aurora/navigation/navigator_host.h"
#include "aurora/navigation/route.h"
#include "aurora/navigation/transition_layer.h"
#include "aurora/widget/text_input.h"
#include "aurora/widget/timer.h"
#include "demo_common.h"

namespace {

// Full-bleed colored page leaf used inside NavigatorHost routes and TransitionLayer previews.
class PagePlate : public au::LeafWidget {
  public:
    PagePlate(std::string label, au::Color fill, au::Color text_color = au::Color{255, 255, 255}, float size_pt = 17.0F)
        : label_(std::move(label)), fill_(fill), text_color_(text_color), size_pt_(size_pt) {
        set_focusable(false);
    }

    void collect_signals(au::StateSink & /*out*/) override {}
    [[nodiscard]] auto type_name() const -> const char * override { return "PagePlate"; }
    [[nodiscard]] auto describe() const -> au::WidgetDescriptor override {
        return au::WidgetDescriptor{.name = "PagePlate", .children_policy = "none"};
    }

  protected:
    auto on_layout(const au::Constraints &c, const au::BuildContext & /*ctx*/) -> au::Size override {
        const float w = c.max.has_finite_width() ? c.max.width : 200.0F;
        const float h = c.max.has_finite_height() ? c.max.height : 100.0F;
        return c.constrain(au::Size{.width = w, .height = h});
    }

    void on_paint(au::Painter &p, const au::Rect &bounds, const au::BuildContext & /*ctx*/) override {
        p.fill_rect(bounds, fill_);
        const float th = aurora::render::FontEngine::measure_height(au::Font{.size_pt = size_pt_});
        const au::Rect text_rect{.origin = au::Point{.x = bounds.origin.x + 10.0F,
                                                     .y = bounds.origin.y + ((bounds.size.height - th) * 0.5F)},
                                 .size = au::Size{.width = std::max(1.0F, bounds.size.width - 20.0F), .height = th}};
        p.draw_text(text_rect, label_, au::Font{.size_pt = size_pt_}, text_color_);
    }

  private:
    std::string label_;
    au::Color fill_;
    au::Color text_color_;
    float size_pt_;
};

// Paints a full-bleed background behind a single child (used for focus-probe pages).
class PageShell : public au::SingleChild {
  public:
    PageShell(au::Node child, au::Color fill) : SingleChild(std::move(child)), fill_(fill) { set_focusable(false); }

    [[nodiscard]] auto type_name() const -> const char * override { return "PageShell"; }

  protected:
    auto on_layout(const au::Constraints &c, const au::BuildContext &ctx) -> au::Size override {
        if (child_) {
            child_.widget().layout(c, ctx);
        }
        const float w = c.max.has_finite_width() ? c.max.width : 300.0F;
        const float h = c.max.has_finite_height() ? c.max.height : 160.0F;
        return c.constrain(au::Size{.width = w, .height = h});
    }

    void on_paint(au::Painter &p, const au::Rect &bounds, const au::BuildContext &ctx) override {
        p.fill_rect(bounds, fill_);
        au::SingleChild::on_paint(p, bounds, ctx);
    }

  private:
    au::Color fill_;
};

// Fixed-size box that gives a NavigatorHost bounded layout constraints when embedded in a scroll page.
class FixedBox : public au::SingleChild {
  public:
    FixedBox(au::Node child, float width, float height)
        : SingleChild(std::move(child)), width_(width), height_(height) {
        set_focusable(false);
    }

    [[nodiscard]] auto type_name() const -> const char * override { return "FixedBox"; }

  protected:
    auto on_layout(const au::Constraints &c, const au::BuildContext &ctx) -> au::Size override {
        au::Constraints inner;
        inner.min = au::Size{.width = 0.0F, .height = 0.0F};
        inner.max = au::Size{.width = width_, .height = height_};
        if (child_) {
            child_.widget().layout(inner, ctx);
        }
        return c.constrain(au::Size{.width = width_, .height = height_});
    }

  private:
    float width_;
    float height_;
};

// TransitionLayer subclass that is usable standalone: fixes its stage size and subscribes to progress.
class PreviewLayer : public au::TransitionLayer {
  public:
    PreviewLayer(au::Node old_root, au::Node new_root, au::State<double> *progress, au::TransitionKind kind,
                 bool reverse, float width, float height)
        : au::TransitionLayer(std::move(old_root), std::move(new_root), progress, kind, reverse), progress_(progress),
          width_(width), height_(height) {}

    auto collect_signals(au::StateSink &out) -> void override {
        if (progress_ != nullptr) {
            out.push(*progress_);
        }
    }

  protected:
    auto on_layout(const au::Constraints &c, const au::BuildContext &ctx) -> au::Size override {
        au::Constraints inner;
        inner.min = au::Size{.width = width_, .height = height_};
        inner.max = au::Size{.width = width_, .height = height_};
        au::TransitionLayer::on_layout(inner, ctx);
        return c.constrain(au::Size{.width = width_, .height = height_});
    }

  private:
    au::State<double> *progress_;
    float width_;
    float height_;
};

// TextInput probe that reports focus changes with its owning route name.
class FocusInput : public au::TextInput {
  public:
    FocusInput(au::TextInputProps props, std::shared_ptr<au::State<au::LocalizedString>> sink, std::string page)
        : au::TextInput(std::move(props)), sink_(std::move(sink)), page_(std::move(page)) {}

  protected:
    auto on_focus_change(bool focused) -> void override {
        au::TextInput::on_focus_change(focused);
        if (sink_) {
            sink_->set(au::LocalizedString{focused ? "focus page = " + page_ + " (TextInput focused)"
                                                   : "focus page = none (" + page_ + " blurred)"});
        }
    }

  private:
    std::shared_ptr<au::State<au::LocalizedString>> sink_;
    std::string page_;
};

auto make_plate(const std::string &label, au::Color fill, float size_pt = 17.0F) -> au::Node {
    return au::Node{std::make_shared<PagePlate>(label, fill, au::Color{255, 255, 255}, size_pt)};
}

auto make_named_page(const std::string &name, au::Color fill) -> au::Node {
    return make_plate(name + " page", fill, 20.0F);
}

auto make_route(const std::string &name, au::Color fill, bool animated = false,
                au::TransitionKind kind = au::TransitionKind::Fade, double duration = 0.3) -> au::Route {
    au::RouteTransition tr;
    tr.animated = animated;
    tr.kind = kind;
    tr.curve = au::Curves::ease_in_out();
    tr.duration_seconds = duration;
    return au::Route{make_named_page(name, fill), name, tr};
}

auto stack_names(const au::NavigatorHost &host) -> std::string {
    std::string out{"["};
    const auto &stk = host.navigator().stack();
    for (std::size_t i = 0; i < stk.size(); ++i) {
        if (i != 0) {
            out += ", ";
        }
        out += stk.at(i).name();
    }
    out += "]";
    return out;
}

auto host_child_type(const au::NavigatorHost &host) -> std::string {
    std::string type{"(none)"};
    host.for_each_child([&type](const au::Widget &w) -> void { type = w.type_name(); });
    return type;
}

auto make_host_status(const std::shared_ptr<au::State<au::LocalizedString>> &status,
                      const std::shared_ptr<au::NavigatorHost> &host, const std::string &prefix = "",
                      const std::string &suffix = "") -> void {
    const std::string text =
        prefix + "depth=" + std::to_string(host->navigator().depth()) +
        ", top=" + (host->navigator().stack().empty() ? std::string{"(none)"} : host->navigator().current().name()) +
        ", stack=" + stack_names(*host) + ", child=" + host_child_type(*host) + suffix;
    status->set(au::LocalizedString{text});
}

auto make_focus_page(const std::string &name, au::Color fill,
                     const std::shared_ptr<au::State<au::LocalizedString>> &focus_state) -> au::Node {
    auto title = std::make_shared<au::Text>(au::TextProps()
                                                .set_content(au::LocalizedString{name + " page (focus probe)"})
                                                .set_font_size(18.0F)
                                                .set_font_weight(au::FontWeight::Bold)
                                                .set_color(au::Color{255, 255, 255}));
    auto input = std::make_shared<FocusInput>(au::TextInputProps().set_value("click to focus " + name + " input"),
                                              focus_state, name);
    input->width(au::px(300.0F));
    au::Column col{au::Node{title}, gap(10.0F), au::Node{input}};
    col.set_modifier(au::Modifier{}.padding(16.0F));
    auto shell = std::make_shared<PageShell>(au::Node{std::move(col)}, fill);
    return au::Node{shell};
}

auto make_ticker(au::Animator &anim) -> au::Node {
    auto ticker = std::make_shared<au::Timer>(
        std::chrono::milliseconds(16),
        [](const au::ReadOnlyState<int> & /*t*/) -> au::Node { return au::Node{au::Text{""}}; },
        [&anim](int /*n*/) -> void { anim.tick(1.0 / 60.0); });
    return au::Node{ticker};
}

auto make_button(const std::string &label, std::function<void()> click) -> au::Node {
    auto button = std::make_shared<au::Button>(au::ButtonProps().set_label(label));
    button->set_on_click([cb = std::move(click)]() -> void { cb(); });
    return au::Node{button};
}

}  // namespace

// NOLINTNEXTLINE(bugprone-exception-escape)
auto main() -> int {
    au::Animator anim;
    const au::Color home_color{37, 99, 235};
    const au::Color detail_color{22, 163, 74};
    const au::Color settings_color{147, 51, 234};

    // =================== 1 Default ===================
    auto default_host = std::make_shared<au::NavigatorHost>(anim);
    auto default_status = std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{});
    default_host->set_on_route_changed([&]() -> void { make_host_status(default_status, default_host); });
    default_host->push(make_route("home", home_color));
    make_host_status(default_status, default_host);

    auto default_push = make_button("push detail (no animation)", [&]() -> void {
        default_host->push(make_route("detail", detail_color));
        make_host_status(default_status, default_host);
    });
    auto default_pop = make_button("pop", [&]() -> void {
        (void)default_host->pop();
        make_host_status(default_status, default_host);
    });

    auto default_ticker = make_ticker(anim);
    au::Column default_col{
        GradientTitle{"NavigatorHost + TransitionLayer widget"},
        demo_prop_label(
            "NavigatorHost(Animator&) hosts Navigator + TransitionLayer; initial route home is displayed below."),
        au::Row{std::move(default_push), std::move(default_pop)},
        au::Text{au::TextProps().set_content(*default_status)},
        au::Node{std::make_shared<FixedBox>(au::Node{default_host}, 430.0F, 190.0F)},
        std::move(default_ticker),
    };
    default_col.set_gap(8.0F);
    au::Node default_body{std::move(default_col)};

    // =================== 2 Properties ===================
    std::vector<au::Node> props;

    // 2.1 NavigatorHost stack operations + config setters.
    auto ops_host = std::make_shared<au::NavigatorHost>(anim);
    auto ops_status = std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{});
    auto ops_extra = std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"last action = none"});
    auto mark_ops = [&ops_host, &ops_status, &ops_extra](const std::string &action) -> void {
        make_host_status(ops_status, ops_host);
        ops_extra->set(au::LocalizedString{
            "last action = " + action + ", interactive=" + (ops_host->is_interactive_transition() ? "true" : "false") +
            ", edge_swipe=" + (ops_host->edge_swipe_back_enabled() ? "true" : "false") +
            ", max_depth=" + std::to_string(ops_host->navigator().max_depth())});
    };
    ops_host->set_on_route_changed([&ops_host, &ops_status]() -> void { make_host_status(ops_status, ops_host); });
    ops_host->push(make_route("home", home_color));
    mark_ops("initial push(home)");

    au::RouteRegistry registry;
    registry["home"] = [&](const std::string &) -> au::Route { return make_route("home", home_color); };
    registry["detail"] = [&](const std::string &) -> au::Route { return make_route("detail", detail_color); };
    registry["settings"] = [&](const std::string &) -> au::Route { return make_route("settings", settings_color); };

    auto ops_push = make_button("push(detail)", [&]() -> void {
        ops_host->push(make_route("detail", detail_color));
        mark_ops("push(detail)");
    });
    auto ops_replace = make_button("push_replacement(settings)", [&]() -> void {
        ops_host->push_replacement(make_route("settings", settings_color));
        mark_ops("push_replacement(settings)");
    });
    auto ops_pop = make_button("pop()", [&]() -> void {
        const bool ok = ops_host->pop();
        mark_ops(ok ? "pop() returned true" : "pop() returned false (root only)");
    });
    auto ops_root = make_button("pop_to_root()", [&]() -> void {
        ops_host->pop_to_root();
        mark_ops("pop_to_root()");
    });
    auto ops_uri = make_button("open_uri(home/detail/settings, registry)", [&]() -> void {
        ops_host->open_uri("home/detail/settings", registry);
        mark_ops("open_uri via RouteRegistry");
    });
    auto ops_max = make_button("navigator().set_max_depth(2)", [&]() -> void {
        ops_host->navigator().set_max_depth(2);
        ops_host->push(make_route("detail", detail_color));
        ops_host->push(make_route("settings", settings_color));
        mark_ops("set_max_depth(2) then push twice (third rejected)");
    });
    auto ops_edge = make_button("edge swipe back enable(true, band 26)", [&]() -> void {
        ops_host->set_edge_swipe_back_enabled(true, 26.0);
        ops_host->set_edge_swipe_commit_threshold(0.6);
        mark_ops("edge swipe enabled, band=26, commit threshold=0.6");
    });

    // Interactive pop trio.
    auto begin_i = make_button("begin_interactive_pop()", [&]() -> void {
        const bool ok = ops_host->begin_interactive_pop();
        mark_ops(ok ? "begin_interactive_pop returned true" : "begin_interactive_pop returned false");
    });
    auto progress_i = make_button("set_interactive_progress(0.5)", [&]() -> void {
        ops_host->set_interactive_progress(0.5);
        mark_ops("set_interactive_progress(0.5)");
    });
    auto commit_i = make_button("finish_interactive_pop(true)", [&]() -> void {
        ops_host->finish_interactive_pop(true);
        mark_ops("finish_interactive_pop(commit=true)");
    });
    auto cancel_i = make_button("finish_interactive_pop(false)", [&]() -> void {
        ops_host->finish_interactive_pop(false);
        mark_ops("finish_interactive_pop(commit=false)");
    });

    props.push_back(demo_group(
        {demo_prop_label("NavigatorHost(Animator&): push / push_replacement / pop / pop_to_root / open_uri"),
         au::Row{ops_push, ops_replace, ops_pop}, au::Row{ops_root, ops_uri, ops_max}, au::Row{ops_edge},
         demo_prop_label(
             "interactive pop trio: begin_interactive_pop / set_interactive_progress / finish_interactive_pop"),
         au::Row{begin_i, progress_i, commit_i, cancel_i}, au::Text{au::TextProps().set_content(*ops_status)},
         au::Text{au::TextProps().set_content(*ops_extra)},
         au::Node{std::make_shared<FixedBox>(au::Node{ops_host}, 430.0F, 190.0F)}},
        6.0F));

    // 2.2 TransitionLayer construction: kind / reverse / progress / null roots / hero registry.
    auto shared_progress = std::make_shared<au::State<double>>(0.5);
    auto progress_label = std::make_shared<au::State<au::LocalizedString>>();
    auto refresh_progress = [&shared_progress, &progress_label]() -> void {
        progress_label->set(au::LocalizedString{"progress = " + std::to_string(shared_progress->get()) +
                                                " (0 = old visible, 1 = new visible)"});
    };
    refresh_progress();
    auto slider = std::make_shared<au::Slider>(*shared_progress, [refresh_progress](double v) -> void {
        (void)v;
        refresh_progress();
    });
    slider->width(au::px(260.0F));

    const auto make_preview = [](const std::string &old_label, const std::string &new_label,
                                 au::State<double> *progress, au::TransitionKind kind,
                                 bool reverse) -> std::shared_ptr<PreviewLayer> {
        auto layer = std::make_shared<PreviewLayer>(make_plate(old_label, au::Color{71, 85, 105}, 15.0F),
                                                    make_plate(new_label, au::Color{37, 99, 235}, 15.0F), progress,
                                                    kind, reverse, 196.0F, 92.0F);
        return layer;
    };

    auto fade_layer = make_preview("OLD (Fade)", "NEW (Fade)", shared_progress.get(), au::TransitionKind::Fade, false);
    auto slide_layer =
        make_preview("OLD (Slide)", "NEW (Slide)", shared_progress.get(), au::TransitionKind::Slide, false);
    auto cupertino_layer =
        make_preview("OLD (Cupertino)", "NEW (Cupertino)", shared_progress.get(), au::TransitionKind::Cupertino, false);
    auto zoom_layer = make_preview("OLD (Zoom)", "NEW (Zoom)", shared_progress.get(), au::TransitionKind::Zoom, false);
    auto containers_layer = make_preview("OLD (Containers)", "NEW (Containers)", shared_progress.get(),
                                         au::TransitionKind::ContainersTransform, false);
    // set_hero_registry(shared_ptr<HeroRegistry>, morphing set ptr): Host injects its own registry;
    // standalone users may attach one for source/target capture.
    containers_layer->set_hero_registry(std::make_shared<au::HeroRegistry>(), nullptr);

    const auto kind_row = [](const std::string &kind_name, const std::shared_ptr<PreviewLayer> &layer) -> au::Node {
        return demo_prop_specimen("kind = " + kind_name, au::Node{layer});
    };

    auto reverse_state = std::make_shared<au::State<double>>(0.4);
    auto reverse_fwd =
        make_preview("OLD (forward)", "NEW (forward)", reverse_state.get(), au::TransitionKind::Slide, false);
    auto reverse_rev =
        make_preview("OLD (reverse)", "NEW (reverse)", reverse_state.get(), au::TransitionKind::Slide, true);
    auto null_old = std::make_shared<PreviewLayer>(au::Node{}, make_plate("NEW only", au::Color{37, 99, 235}, 15.0F),
                                                   reverse_state.get(), au::TransitionKind::Fade, false, 196.0F, 92.0F);

    props.push_back(demo_group(
        {demo_prop_label("TransitionLayer(old_root, new_root, progress*, kind, reverse=false) — constructor fields"),
         demo_prop_label("kind: five TransitionKind values share one progress slider (0.5 initial)"),
         au::Row{kind_row("Fade", fade_layer), kind_row("Slide", slide_layer)},
         au::Row{kind_row("Cupertino", cupertino_layer), kind_row("Zoom", zoom_layer)},
         au::Row{kind_row("ContainersTransform", containers_layer)},
         au::Row{au::Node{slider}, au::Text{au::TextProps().set_content(*progress_label)}},
         demo_prop_label("reverse: Slide forward (false) vs reverse (true) at progress 0.4"),
         au::Row{demo_prop_specimen("reverse = false", au::Node{reverse_fwd}),
                 demo_prop_specimen("reverse = true", au::Node{reverse_rev})},
         demo_prop_specimen("old_root may be empty Node: only new page is painted", au::Node{null_old}),
         demo_prop_label("set_hero_registry(registry, morphing): NavigatorHost injects its own HeroRegistry")},
        8.0F));

    au::Node props_body = demo_group(std::move(props), 14.0F);

    // =================== 3 Linkages ===================
    std::vector<au::Node> linkages;

    // Linkage 1: fast pop / re-push during a slow in-flight transition.
    auto flight_host = std::make_shared<au::NavigatorHost>(anim);
    auto flight_status = std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{});
    auto flight_action = std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"last action = none"});
    auto flight_mark = [&flight_host, &flight_status, &flight_action](const std::string &action) -> void {
        make_host_status(flight_status, flight_host);
        flight_action->set(
            au::LocalizedString{"last action = " + action + ", child now = " + host_child_type(*flight_host)});
    };
    flight_host->set_on_route_changed(
        [&flight_host, &flight_status]() -> void { make_host_status(flight_status, flight_host); });
    flight_host->push(make_route("home", home_color));
    flight_mark("initial push(home)");
    auto slow_push = make_button("push(detail, Slide 1.2s)", [&]() -> void {
        flight_host->push(make_route("detail", detail_color, true, au::TransitionKind::Slide, 1.2));
        flight_mark("push(detail, Slide 1.2s animated)");
    });
    auto fast_push = make_button("push(settings, Fade 0.25s)", [&]() -> void {
        flight_host->push(make_route("settings", settings_color, true, au::TransitionKind::Fade, 0.25));
        flight_mark("push(settings, Fade 0.25s) while previous may still be running");
    });
    auto immediate_pop = make_button("pop() immediately", [&]() -> void {
        const bool ok = flight_host->pop();
        flight_mark(ok ? "pop() during in-flight transition" : "pop() rejected (root only)");
    });
    auto immediate_replace = make_button("push_replacement(home, Cupertino 0.8s)", [&]() -> void {
        flight_host->push_replacement(make_route("home", home_color, true, au::TransitionKind::Cupertino, 0.8));
        flight_mark("push_replacement(home, Cupertino 0.8s)");
    });
    linkages.push_back(demo_group(
        {demo_prop_label("during a transition host child is TransitionLayer; idle is Provider-wrapped page; fast "
                         "actions replace both layers cleanly"),
         au::Row{slow_push, fast_push}, au::Row{immediate_pop, immediate_replace},
         au::Text{au::TextProps().set_content(*flight_status)}, au::Text{au::TextProps().set_content(*flight_action)},
         au::Node{std::make_shared<FixedBox>(au::Node{flight_host}, 430.0F, 170.0F)}},
        8.0F));

    // Linkage 2: focus probe across route switches.
    auto focus_host = std::make_shared<au::NavigatorHost>(anim);
    auto focus_state = std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"focus page = none"});
    auto focus_status = std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{});
    focus_host->set_on_route_changed([&]() -> void { make_host_status(focus_status, focus_host); });
    focus_host->push(au::Route{make_focus_page("home", home_color, focus_state), "home"});
    make_host_status(focus_status, focus_host);
    auto focus_push = make_button("push focus detail", [&]() -> void {
        focus_host->push(au::Route{make_focus_page("detail", detail_color, focus_state), "detail"});
        make_host_status(focus_status, focus_host);
    });
    auto focus_pop = make_button("pop focus detail", [&]() -> void {
        (void)focus_host->pop();
        make_host_status(focus_status, focus_host);
    });
    linkages.push_back(demo_group(
        {demo_prop_label(
             "click a page TextInput to focus; navigate with push/pop and observe FocusManager blur the old page"),
         au::Row{focus_push, focus_pop}, au::Text{au::TextProps().set_content(*focus_state)},
         au::Text{au::TextProps().set_content(*focus_status)},
         au::Node{std::make_shared<FixedBox>(au::Node{focus_host}, 430.0F, 160.0F)}},
        8.0F));

    au::Node linkages_body = demo_group(std::move(linkages), 18.0F);

    return run_sections_demo(std::move(default_body), std::move(props_body), std::move(linkages_body),
                             "NavigatorHost + TransitionLayer · Aurora Demo", 660.0F, 560.0F, "navigation_host");
}
