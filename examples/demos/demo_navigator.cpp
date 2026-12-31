// 深层链接（URI 字符串解析）演示（扩充三段式）。
//
// 维护一个 RouteRegistry（名称 → 路由构造器），通过 au::NavigatorHost::open_uri("home/detail/...")
// 按 '/' 切分名称序列并直接重建整栈，展示「一处 URI 跳多级」的深层链接能力。
// 用 au::Application 驱动 au::Animator，使转场（如 open_uri 后的页面切换）正常演进。
// 首屏原页面/按钮/窗口尺寸/标题/零 stdout、stderr 输出保持不变；后两节在控制页下方追加。
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "aurora/animation/animator.h"
#include "aurora/app/application.h"
#include "aurora/navigation/navigator.h"
#include "aurora/navigation/navigator_host.h"
#include "aurora/navigation/route.h"
#include "demo_common.h"

namespace {

auto route_name_list(const au::Navigator &nav) -> std::string {
    std::string s;
    for (const auto &r : nav.stack()) {
        if (!s.empty()) {
            s += "/";
        }
        s += r.name();
    }
    return s;
}

auto parse_query(const std::string &raw) -> std::vector<std::pair<std::string, std::string>> {
    std::vector<std::pair<std::string, std::string>> out;
    const auto qpos = raw.find('?');
    if (qpos == std::string::npos) {
        return out;
    }
    std::string q = raw.substr(qpos + 1);
    std::size_t start = 0;
    while (start <= q.size()) {
        const std::size_t amp = q.find('&', start);
        const std::string part = q.substr(start, amp == std::string::npos ? std::string::npos : amp - start);
        if (!part.empty()) {
            const auto eq = part.find('=');
            if (eq == std::string::npos) {
                out.emplace_back(part, "");
            } else {
                out.emplace_back(part.substr(0, eq), part.substr(eq + 1));
            }
        }
        if (amp == std::string::npos) {
            break;
        }
        start = amp + 1;
    }
    return out;
}

}  // namespace

// 入口函数允许库异常逃逸到 main（terminate 即失败路径），示例/CLI 不做
// try/catch 包装
// NOLINTNEXTLINE(bugprone-exception-escape)
auto main() -> int {
    au::Animator anim;
    auto host = std::make_shared<au::NavigatorHost>(anim);

    au::RouteRegistry registry;
    registry["home"] = [](const std::string &) -> au::Route {
        au::Text t{"Home"};
        return au::Route{au::Column({std::move(t)}), "home"};
    };
    registry["detail"] = [](const std::string &) -> au::Route {
        au::Text t{"Detail"};
        return au::Route{au::Column({std::move(t)}), "detail"};
    };
    registry["settings"] = [](const std::string &) -> au::Route {
        au::Text t{"Settings"};
        return au::Route{au::Column({std::move(t)}), "settings"};
    };
    registry["notfound"] = [](const std::string &) -> au::Route {
        au::Text t{"Not Found (fallback)"};
        return au::Route{au::Column({std::move(t)}), "notfound"};
    };

    // 初始栈：home
    host->push(registry.at("home")("home"));

    // 控制页：按钮通过 open_uri 深层跳转（重建整栈）。
    auto make_controls = [host, registry]() -> au::Node {
        auto jump = au::Button{"Open home/detail/settings (deep link)"};
        // 误报：转入 std::function 的 lambda
        // 被本检查一律判为「不应抛出」（operator() 非 noexcept，static_assert 已证）
        // NOLINTNEXTLINE(bugprone-exception-escape)
        jump.set_on_click([host, registry]() -> void { host->open_uri("home/detail/settings", registry); });
        auto reset = au::Button{"Open home (deep link)"};
        // 误报：转入 std::function 的 lambda
        // 被本检查一律判为「不应抛出」（operator() 非 noexcept，static_assert 已证）
        // NOLINTNEXTLINE(bugprone-exception-escape)
        reset.set_on_click([host, registry]() -> void { host->open_uri("home", registry); });

        auto out =
            std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"deep-link probe: press inspect"});
        auto mk = [](const char *label, std::function<void()> fn) -> au::Node {
            au::Button b{au::ButtonProps().set_label(label)};
            b.on_click = std::move(fn);
            return au::Node{std::move(b)};
        };

        std::vector<au::Node> lower;
        lower.push_back(demo_prop_label("2 Options - RouteRegistry & open_uri"));
        lower.emplace_back(
            au::Text{"RouteRegistry = std::map<std::string, std::function<Route(const std::string&)>>. Table here: "
                     "home -> Home route, detail -> Detail route, settings -> Settings route, notfound -> fallback "
                     "route. Registry is plain map: insert/overwrite by name, lookup via find/at."});
        lower.emplace_back(au::Text{
            "open_uri overloads: open_uri(uri, build_callback Route(const std::string&)) and open_uri(uri, const "
            "RouteRegistry&); both split uri on '/', drop empty segments, replace entire stack synchronously without "
            "animation. Missing names with registry overload are skipped. No built-in query-parameter parser: split "
            "'?' + '&' + '=' in caller (helper demonstrated below) and pass only path part to open_uri."});
        lower.emplace_back(
            au::Text{"Unmatched URI fallback: no dedicated fallback setter on Navigator/NavigatorHost. Pattern: custom "
                     "build callback that looks up registry and returns a fallback Route (e.g. registry['notfound']) "
                     "when find==end, as demonstrated below with a standalone Navigator probe."});
        lower.emplace_back(au::Row{
            mk("probe open_uri('home/missing/detail')",
               // NOLINTNEXTLINE(bugprone-exception-escape)
               [registry, out]() {
                   au::Navigator probe;
                   probe.open_uri("home/missing/detail", registry);
                   out->set(au::LocalizedString{"registry overload with unknown segment -> stack: " +
                                                route_name_list(probe) + " (unknown skipped)"});
               }),
            mk("probe custom fallback builder",
               // NOLINTNEXTLINE(bugprone-exception-escape)
               [registry, out]() {
                   au::Navigator probe;
                   const auto builder = [&registry](const std::string &seg) -> au::Route {
                       const auto it = registry.find(seg);
                       if (it != registry.end()) {
                           return it->second(seg);
                       }
                       return registry.at("notfound")(seg);
                   };
                   probe.open_uri("home/unknown/settings", builder);
                   out->set(au::LocalizedString{"custom fallback builder -> stack: " + route_name_list(probe) +
                                                " (unknown replaced by notfound)"});
               }),
            mk("parse URI path + query",
               [out]() {
                   const std::string uri = "home/detail?tab=profile&mode=dark&flag";
                   const auto qpos = uri.find('?');
                   const std::string path = qpos == std::string::npos ? uri : uri.substr(0, qpos);
                   au::Navigator probe;
                   probe.open_uri(
                       path, au::RouteRegistry{
                                 {"home",
                                  [](const std::string &) { return au::Route{au::Column{au::Text{"Home"}}, "home"}; }},
                                 {"detail", [](const std::string &) {
                                      return au::Route{au::Column{au::Text{"Detail"}}, "detail"};
                                  }}});
                   std::string qtext;
                   for (const auto &kv : parse_query(uri)) {
                       if (!qtext.empty()) {
                           qtext += ", ";
                       }
                       qtext += kv.first + "=" + kv.second;
                   }
                   out->set(au::LocalizedString{"path='" + path + "' -> stack: " + route_name_list(probe) +
                                                "; parsed query: " + (qtext.empty() ? "(none)" : qtext)});
               }),
        });
        lower.emplace_back(au::Text{au::TextProps().set_content(*out)});
        lower.push_back(demo_prop_label("3 Combinations - deep link patterns"));
        lower.emplace_back(
            au::Text{"Combination: URI 'home/detail?tab=profile' is split into path 'home/detail' (fed to open_uri) "
                     "and query key/value pairs parsed by caller; custom builder gives fallback routing for unknown "
                     "names. Press the original deep-link buttons above to navigate host stack."});
        lower.emplace_back(
            au::Text{"Route stack after open_uri is rebuilt from the URI segment order; names in stack are route name "
                     "strings (Route::name), not parsed params. restore(vector<string>, build) is the escape hatch "
                     "when names come from non-URI sources."});

        auto lower_scroll = std::make_shared<au::Scroll>(au::Node{au::Column{std::move(lower)}});
        lower_scroll->set_modifier(au::Modifier{}.size(380.0F, 200.0F));

        return au::Column({std::move(jump), gap(12.0F), std::move(reset), gap(10.0F), au::Node{lower_scroll}});
    };
    host->push(au::Route{make_controls(), "controls"});

    au::Scene scene{au::Node{host}};
    au::WindowOptions opts;
    opts.size = au::Size{.width = 420.0F, .height = 320.0F};
    opts.title = "Navigator deep link";
    auto win_res = create_native_window(opts);
    au::Application app{std::move(scene), win_res ? std::move(win_res.value()) : nullptr, opts};
    app.set_on_frame([&anim]() -> void { anim.tick(1.0 / 60.0); });
    app.run();
    return 0;
}
