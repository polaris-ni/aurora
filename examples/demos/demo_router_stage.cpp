// Navigation stack, routing table and page transitions (non-control, three sections):
//   1 Default      - Router builds home/detail pages, embedded NavigatorHost really renders pages; push/pop buttons +
//   live stack readout. 2 Options      - Navigator stack ops
//   (push/push_replacement/pop/pop_to_root/depth/path/restore/open_uri), Route fields,
//                    PageRouteBuilder fluent config, Router/RouteRegistry lookup (has/build/build_root),
//                    RouteTransition fields and all TransitionKind values.
//   3 Combinations - 1) visual stack push/pop/replace stage + empty-stack pop boundary; 2) transition
//   kind/duration/animated
//                    stage; 3) missing route and parameter path handling (registry lookup miss + manual user/:id
//                    parse).
#include <chrono>
#include <cmath>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "aurora/navigation/navigator.h"
#include "aurora/navigation/navigator_host.h"
#include "aurora/navigation/route.h"
#include "aurora/navigation/router.h"
#include "demo_common.h"

namespace {

auto mk_btn(const std::string &label, std::function<void()> fn) -> au::Node {
    auto b = std::make_shared<au::Button>(au::ButtonProps().set_label(label));
    b->on_click = std::move(fn);
    return au::Node{b};
}

class PageBox : public au::SingleChild {
  public:
    PageBox(au::Node child, au::Color fill) : SingleChild(std::move(child)), fill_(fill) { set_focusable(false); }
    [[nodiscard]] auto type_name() const -> const char * override { return "PageBox"; }

  protected:
    auto on_layout(const au::Constraints &c, const au::BuildContext &ctx) -> au::Size override {
        au::Constraints inner;
        inner.min = au::Size{.width = 0.0F, .height = 0.0F};
        inner.max =
            au::Size{.width = std::max(0.0F, c.max.width - 24.0F), .height = std::max(0.0F, c.max.height - 24.0F)};
        if (child_) {
            child_.widget().layout(inner, ctx);
        }
        return c.constrain(au::Size{.width = c.max.width, .height = c.max.height});
    }
    auto on_paint(au::Painter &p, const au::Rect &bounds, const au::BuildContext &ctx) -> void override {
        p.fill_rounded_rect(bounds, 8.0F, fill_);
        au::SingleChild::on_paint(p, bounds, ctx);
    }

  private:
    au::Color fill_;
};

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

auto make_page(const std::string &name, const std::string &detail, au::Color fill) -> au::Node {
    auto title = std::make_shared<au::Text>(au::TextProps()
                                                .set_content(name)
                                                .set_font_size(20.0F)
                                                .set_font_weight(au::FontWeight::Bold)
                                                .set_color(au::Color{255, 255, 255}));
    auto body = std::make_shared<au::Text>(
        au::TextProps().set_content(detail).set_font_size(12.0F).set_color(au::Color{230, 240, 255}));
    auto col = std::make_shared<au::Column>(std::initializer_list<au::Node>{au::Node{title}, au::Node{body}});
    col->set_modifier(au::Modifier{}.padding(16.0F));
    return au::Node{std::make_shared<PageBox>(au::Node{col}, fill)};
}

auto make_ticker(au::Animator &anim) -> au::Node {
    auto ticker = std::make_shared<au::Timer>(
        std::chrono::milliseconds(16),
        [](const au::ReadOnlyState<int> &) -> au::Node { return au::Node{au::Text{""}}; },
        [&anim](int) -> void { anim.tick(1.0 / 60.0); });
    return au::Node{ticker};
}

auto path_text(const au::Navigator &nav) -> std::string {
    std::string s = "[";
    const auto names = nav.path();
    for (std::size_t i = 0; i < names.size(); ++i) {
        s += (i == 0 ? "" : ", ") + names[i];
    }
    return s + "]";
}

auto make_route(const std::string &name, const std::string &detail, au::Color fill, const au::RouteTransition &tr = {})
    -> au::Route {
    return au::PageRouteBuilder(make_page(name, detail, fill), name)
        .set_animated(tr.animated)
        .set_kind(tr.kind)
        .set_curve(tr.curve)
        .set_duration(tr.duration_seconds)
        .build();
}

}  // namespace

// NOLINTNEXTLINE(bugprone-exception-escape)
auto main() -> int {
    au::Animator anim_def;
    au::Animator anim_opt;
    const au::Color c_home{37, 99, 235};
    const au::Color c_detail{22, 163, 74};
    const au::Color c_settings{147, 51, 234};

    // 1 Default
    au::Router default_router;
    default_router.register_route(
        "home", [c_home]() { return make_route("home", "Home page rendered by NavigatorHost", c_home); });
    default_router.register_route(
        "detail", [c_detail]() { return make_route("detail", "Detail page rendered by NavigatorHost", c_detail); });
    auto def_host = std::make_shared<au::NavigatorHost>(anim_def);
    auto def_status = std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{});
    auto def_refresh = [def_status, def_host]() -> void {
        def_status->set(au::LocalizedString{"depth=" + std::to_string(def_host->navigator().depth()) + " current='" +
                                            def_host->navigator().current().name() +
                                            "' stack=" + path_text(def_host->navigator()) +
                                            " can_pop=" + (def_host->navigator().can_pop() ? "true" : "false")});
    };
    def_host->set_on_route_changed(def_refresh);
    if (const auto home = default_router.build("home"); home.has_value()) {
        def_host->push(*home);
    }
    def_refresh();
    au::Node default_body = au::Column{
        GradientTitle{"Navigator / Router / Route"},
        au::Text{"1 Default - named routes built by Router, rendered inside NavigatorHost; push detail and pop back."},
        au::Row{
            mk_btn("push('detail')",
                   [&]() {
                       if (auto r = default_router.build("detail"); r.has_value()) {
                           def_host->push(*r);
                       }
                       def_refresh();
                   }),
            mk_btn("pop()",
                   [&]() {
                       (void)def_host->pop();
                       def_refresh();
                   }),
        },
        au::Text{au::TextProps().set_content(*def_status)},
        au::Node{std::make_shared<FixedBox>(au::Node{def_host}, 620.0F, 170.0F)},
        make_ticker(anim_def),
    };

    // 2 Options
    std::vector<au::Node> props;
    props.push_back(demo_prop_label("2 Options - Navigator stack operations (independent probe instance)"));
    {
        au::Navigator nav;
        auto mk = [](const std::string &n) { return au::Route(au::Node{au::Text{"page " + n}}, n); };
        nav.push(mk("home"));
        const std::size_t d1 = nav.depth();
        nav.push(mk("detail"));
        nav.push_replacement(mk("settings"));
        const std::size_t d2 = nav.depth();
        const std::string cur = nav.current().name();
        const auto st = nav.stack();
        const bool popped = nav.pop();
        const std::size_t d3 = nav.depth();
        const bool can_pop_after = nav.can_pop();
        const bool pop_root = nav.pop();
        const bool can_pop_root = nav.can_pop();
        nav.pop_to_root();
        nav.open_uri("home/detail/", [&](const std::string &n) { return mk(n); });
        props.emplace_back(au::Text{std::string{"push(home)->depth="} + std::to_string(d1) +
                                    "; push(detail)+push_replacement(settings)->depth=" + std::to_string(d2) +
                                    " current='" + cur + "' stack.size=" + std::to_string(st.size())});
        props.emplace_back(au::Text{std::string{"pop()="} + (popped ? "true" : "false") +
                                    "->depth=" + std::to_string(d3) + " can_pop=" + (can_pop_after ? "true" : "false") +
                                    "; pop at root=" + (pop_root ? "true" : "false") +
                                    " can_pop=" + (can_pop_root ? "true" : "false")});
        props.emplace_back(
            au::Text{"pop_to_root + open_uri('home/detail/') -> path=" + path_text(nav) +
                     " depth=" + std::to_string(nav.depth()) +
                     "; restore(names, build) rebuilds stack; set_max_depth / max_depth guard deep stacks"});
    }
    props.push_back(
        demo_prop_label("2 Options - Route fields, PageRouteBuilder fluent setters and RouteTransition values"));
    {
        au::Route empty;
        au::RouteTransition tr;
        tr.animated = true;
        tr.kind = au::TransitionKind::Slide;
        tr.curve = au::Curves::ease_in_out();
        tr.duration_seconds = 0.25;
        const au::Route r(au::Node{au::Text{"page"}}, "detail", tr);
        const auto built = au::PageRouteBuilder(au::Node{au::Text{"page"}}, "detail")
                               .set_animated(true)
                               .set_kind(au::TransitionKind::Cupertino)
                               .set_curve(au::Curves::ease_out())
                               .set_duration(0.4)
                               .build();
        props.emplace_back(au::Text{
            "Route(root, name, transition): name='" + r.name() + "' empty=" + (r.empty() ? "true" : "false") +
            "; default Route().empty=" + (empty.empty() ? "true" : "false") + "; PageRouteBuilder build -> name='" +
            built.name() + "' animated=" + (built.transition().animated ? "true" : "false") +
            " kind=" + std::string{au::to_string(built.transition().kind)} +
            " duration=" + std::to_string(built.transition().duration_seconds)});
        std::string kinds;
        for (auto k : {au::TransitionKind::Fade, au::TransitionKind::Slide, au::TransitionKind::Cupertino,
                       au::TransitionKind::Zoom, au::TransitionKind::ContainersTransform}) {
            kinds += (kinds.empty() ? "" : ", ") + std::string{au::to_string(k)};
        }
        props.emplace_back(au::Text{"RouteTransition{animated, kind, curve, duration_seconds}: animated=" +
                                    std::string{tr.animated ? "true" : "false"} +
                                    " kind=" + std::string{au::to_string(tr.kind)} +
                                    " duration_seconds=" + std::to_string(tr.duration_seconds) +
                                    " curve=Curves::ease_in_out(); TransitionKind all: " + kinds});
    }
    props.push_back(demo_prop_label("2 Options - Router named table vs RouteRegistry map"));
    {
        au::Router router;
        router.register_route("home", [c_home]() { return make_route("home", "home", c_home); });
        router.register_route("detail", [c_detail]() { return make_route("detail", "detail", c_detail); });
        const auto router2 =
            au::Router{}.with("settings", [c_settings]() { return make_route("settings", "settings", c_settings); });
        const bool has_home = router.has("home");
        const bool has_missing = router.has("missing");
        const auto built_opt = router.build("detail");
        const bool missing_null = !router.build("missing").has_value();
        const au::Node missing_root = router.build_root("missing");
        au::RouteRegistry reg;
        reg["home"] = [c_home](const std::string & /*name*/) {
            return make_route("home", "from RouteRegistry", c_home);
        };
        reg["user"] = [](const std::string &q) { return au::Route(au::Node{au::Text{"route " + q}}, q); };
        const bool reg_has_user = reg.contains("user");
        const auto reg_route = reg.at("home")("home");
        props.emplace_back(au::Text{
            "Router: register_route('home'), register_route('detail'), with('settings'): has(home)=" +
            std::string{has_home ? "true" : "false"} + " has(missing)=" + std::string{has_missing ? "true" : "false"} +
            " build(detail).has_value=" + (built_opt.has_value() ? "true" : "false") +
            " build(missing)->nullopt=" + (missing_null ? "true" : "false") +
            " build_root(missing) empty=" + (static_cast<bool>(missing_root) ? "false" : "true")});
        props.emplace_back(au::Text{
            "Router{} with settings: has(settings)=" + std::string{router2.has("settings") ? "true" : "false"} +
            "; RouteRegistry is std::map<string, function<Route(const string&)>>: contains(user)=" +
            (reg_has_user ? "true" : "false") + " home builder -> route.name='" + reg_route.name() + "'"});
    }
    props.emplace_back(
        au::Text{"open_uri splits '/' and skips empty segments; missing names are skipped by Navigator::open_uri(uri, "
                 "registry); restore() replaces the stack"});
    au::Node props_body = demo_group(std::move(props), 5.0F);

    // 3 Combinations
    std::vector<au::Node> comb;

    // 3.1 visual stack stage
    comb.push_back(demo_prop_label("3 Combinations 1 - visual page stack push / replace / pop + root pop boundary"));
    auto stage_host = std::make_shared<au::NavigatorHost>(anim_opt);
    auto stage_status = std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{});
    auto stage_refresh = [stage_status, stage_host]() -> void {
        stage_status->set(au::LocalizedString{"stage depth=" + std::to_string(stage_host->navigator().depth()) +
                                              " top='" + stage_host->navigator().current().name() +
                                              "' stack=" + path_text(stage_host->navigator()) +
                                              " can_pop=" + (stage_host->navigator().can_pop() ? "true" : "false")});
    };
    stage_host->set_on_route_changed(stage_refresh);
    auto param_id = std::make_shared<int>(0);
    stage_host->push(make_route("home", "root page: stack bottom", c_home));
    stage_refresh();
    auto push_param = mk_btn("push detail (param id=N)", [&]() {
        *param_id += 1;
        stage_host->push(make_route("detail", "received param id=" + std::to_string(*param_id), c_detail));
        stage_refresh();
    });
    auto replace_settings = mk_btn("replace top -> settings", [&]() {
        stage_host->push_replacement(make_route("settings", "replaced top of stack (depth unchanged)", c_settings));
        stage_refresh();
    });
    auto pop_stage = mk_btn("pop (root pop is refused safely)", [&]() {
        const bool ok = stage_host->pop();
        stage_refresh();
        if (!ok) {
            stage_status->set(au::LocalizedString{"pop returned false at root (stack bottom is safe); depth=" +
                                                  std::to_string(stage_host->navigator().depth())});
        }
    });
    comb.emplace_back(au::Row{push_param, replace_settings, pop_stage});
    comb.emplace_back(au::Text{au::TextProps().set_content(*stage_status)});
    comb.emplace_back(std::make_shared<FixedBox>(au::Node{stage_host}, 560.0F, 160.0F));

    // 3.2 transition stage
    comb.push_back(demo_prop_label("3 Combinations 2 - RouteTransition kind/duration/animated on home <-> detail"));
    auto tr_host = std::make_shared<au::NavigatorHost>(anim_opt);
    auto tr_status = std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{});
    auto cur_tr = std::make_shared<au::RouteTransition>();
    auto tr_refresh = [tr_status, tr_host, cur_tr]() -> void {
        tr_status->set(au::LocalizedString{"transition: animated=" + std::string{cur_tr->animated ? "true" : "false"} +
                                           " kind=" + std::string{au::to_string(cur_tr->kind)} + " duration=" +
                                           std::to_string(static_cast<int>(cur_tr->duration_seconds * 1000.0)) +
                                           "ms | depth=" + std::to_string(tr_host->navigator().depth()) + " top='" +
                                           tr_host->navigator().current().name() + "'"});
    };
    tr_host->set_on_route_changed(tr_refresh);
    tr_host->push(make_route("home", "transition start page", c_home, *cur_tr));
    tr_refresh();
    auto toggle_animated = mk_btn("toggle animated", [&]() {
        cur_tr->animated = !cur_tr->animated;
        tr_refresh();
    });
    auto cycle_kind = mk_btn("cycle TransitionKind", [&]() {
        const au::TransitionKind seq[] = {au::TransitionKind::Fade, au::TransitionKind::Slide,
                                          au::TransitionKind::Cupertino, au::TransitionKind::Zoom,
                                          au::TransitionKind::ContainersTransform};
        for (std::size_t i = 0; i < 5; ++i) {
            if (seq[i] == cur_tr->kind) {
                cur_tr->kind = seq[(i + 1) % 5];
                break;
            }
        }
        tr_refresh();
    });
    auto toggle_duration = mk_btn("toggle duration 150ms / 400ms", [&]() {
        cur_tr->duration_seconds = (cur_tr->duration_seconds > 0.25) ? 0.15 : 0.4;
        tr_refresh();
    });
    auto tr_go = mk_btn("push detail / pop back (uses current transition)", [&]() {
        if (tr_host->navigator().current().name() == "home") {
            tr_host->push(make_route("detail", "pushed with current RouteTransition", c_detail, *cur_tr));
        } else {
            (void)tr_host->pop();
        }
        tr_refresh();
    });
    comb.emplace_back(au::Row{toggle_animated, cycle_kind, toggle_duration});
    comb.emplace_back(au::Row{tr_go});
    comb.emplace_back(au::Text{au::TextProps().set_content(*tr_status)});
    comb.emplace_back(std::make_shared<FixedBox>(au::Node{tr_host}, 560.0F, 150.0F));

    // 3.3 missing route and manual params
    comb.push_back(demo_prop_label(
        "3 Combinations 3 - unregistered route miss and user/:id parameter handling (no built-in pattern matcher)"));
    auto miss_router = std::make_shared<au::Router>();
    miss_router->register_route("home", [c_home]() { return make_route("home", "home", c_home); });
    miss_router->register_route("detail", [c_detail]() { return make_route("detail", "detail", c_detail); });
    auto miss_status =
        std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"miss/param log: run a probe"});
    comb.push_back(mk_btn("navigate('missing_route') -> show miss result", [miss_router, miss_status]() {
        const auto r = miss_router->build("missing_route");
        if (r.has_value()) {
            miss_status->set(au::LocalizedString{"unexpected: missing route built"});
        } else {
            miss_status->set(
                au::LocalizedString{"Router::build('missing_route') -> nullopt; has('missing_route')=false; build_root "
                                    "returns empty Node (caller decides fallback/404 page)"});
        }
    }));
    comb.push_back(mk_btn("parse deep link 'user/42' manually -> param=42", [&, miss_status]() {
        // Route names carry no path templates; parse manually and build a concrete page.
        const std::string link = "user/42";
        const std::size_t slash = link.find('/');
        if (slash == std::string::npos) {
            miss_status->set(au::LocalizedString{"manual parse failed: no '/' segment"});
            return;
        }
        const std::string route_name = link.substr(0, slash);
        const std::string id_text = link.substr(slash + 1);
        if (route_name != "user" || id_text.empty()) {
            miss_status->set(au::LocalizedString{"manual parse: unmatched path -> fallback"});
            return;
        }
        miss_status->set(au::LocalizedString{"manual parse: route='" + route_name + "' param id='" + id_text +
                                             "' -> push Route named detail with received param display "
                                             "(Router/RouteRegistry are name-only; no :id template engine exists)"});
    }));
    comb.emplace_back(au::Text{au::TextProps().set_content(*miss_status)});
    comb.push_back(make_ticker(anim_opt));

    return run_sections_demo(std::move(default_body), std::move(props_body), demo_group(std::move(comb), 6.0F),
                             "Router stage · Aurora Demo", 980.0F, 1120.0F, "router_stage");
}
