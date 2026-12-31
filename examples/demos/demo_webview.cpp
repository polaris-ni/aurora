// WebView widget demo (three sections):
//   1 Default    - WebViewProps().set_url(...) in Interactive mode; degrades to placeholder when no engine.
//   2 Properties - url, html + base_uri, mode Interactive/Snapshot, zoom_factor, javascript_enabled,
//                  background, capabilities() readback.
//   3 Linkages   - load_url/load_html navigation callbacks, reload/stop/back/forward + evaluate_script/
//                  post_json/request_snapshot, mode/background/zoom comparison stages.
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "demo_common.h"

namespace {

using au::webview::WebView;
using au::webview::WebViewMode;
using au::webview::WebViewProps;

auto wv_stage(std::shared_ptr<WebView> view, float width = 420.0F, float height = 250.0F) -> au::Node {
    auto host = std::make_shared<au::Column>(std::vector<au::Node>{au::Node{std::move(view)}});
    host->set_modifier(au::Modifier{}
                           .width(width)
                           .height(height)
                           .background(au::Color{241, 245, 249})
                           .border(1.0F, au::Color{148, 163, 184}));
    return au::Node{host};
}

auto make_webview(WebViewProps props) -> std::shared_ptr<WebView> {
    return std::make_shared<WebView>(std::move(props));
}

auto caps_line(const WebView &view) -> std::string {
    const auto caps = view.capabilities();
    return std::string{"capabilities(): interactive="} + (caps.interactive ? "true" : "false") +
           ", snapshot=" + (caps.snapshot ? "true" : "false") +
           ", unavailable=" + (caps.unavailable() ? "true" : "false");
}

}  // namespace

// NOLINTNEXTLINE(bugprone-exception-escape)
auto main() -> int {
    using au::webview::WebViewMode;
    using au::webview::WebViewProps;
    // =================== 1 Default ===================
    auto default_view = make_webview(WebViewProps().set_url("https://example.com").set_mode(WebViewMode::Interactive));
    au::Node default_body = au::Column{
        GradientTitle{"WebView widget"},
        gap(12),
        wv_stage(default_view),
        demo_prop_label(
            "default Interactive mode + url; when no web engine is bound the view paints a placeholder card"),
    };

    // =================== 2 Properties ===================
    std::vector<au::Node> props;
    auto url_view = make_webview(WebViewProps().set_url("https://example.com/docs").set_mode(WebViewMode::Interactive));
    props.push_back(demo_prop_specimen(
        "url via set_url(url): initial navigation target (empty = no initial load); " + caps_line(*url_view),
        wv_stage(url_view)));

    auto html_view = make_webview(WebViewProps()
                                      .set_url("")
                                      .set_html("<h1>Inline HTML</h1><p>Loaded with base_uri.</p>")
                                      .set_base_uri("https://example.local/page.html")
                                      .set_mode(WebViewMode::Snapshot));
    props.push_back(demo_prop_specimen(
        "html + base_uri: inline document used when url is empty; relative resources resolve against base_uri",
        wv_stage(html_view)));

    auto interactive_view =
        make_webview(WebViewProps().set_url("https://example.com").set_mode(WebViewMode::Interactive));
    auto snapshot_view = make_webview(WebViewProps().set_url("https://example.com").set_mode(WebViewMode::Snapshot));
    props.push_back(demo_prop_pair(
        "mode: Interactive (native child view, not Painter-composited) / Snapshot (blit into Painter frame)",
        wv_stage(interactive_view, 300.0F, 220.0F), wv_stage(snapshot_view, 300.0F, 220.0F)));

    auto zoom_view =
        make_webview(WebViewProps().set_url("https://example.com").set_zoom_factor(1.5F).set_javascript_enabled(false));
    props.push_back(demo_prop_specimen(
        "zoom_factor=1.5 (bounds 0.25..5) + javascript_enabled=false: pushed to the native view at mount; reads " +
            std::to_string(zoom_view->zoom_factor()) + ", js=" + (zoom_view->javascript_enabled() ? "true" : "false"),
        wv_stage(zoom_view)));

    auto grey_view = make_webview(WebViewProps().set_url("https://example.com").set_mode(WebViewMode::Snapshot));
    auto blue_view = make_webview(WebViewProps()
                                      .set_url("https://example.com")
                                      .set_mode(WebViewMode::Snapshot)
                                      .set_background(au::Color{191, 219, 254}));
    props.push_back(
        demo_prop_pair("background: default light grey / explicit pale blue (placeholder and snapshot backdrop)",
                       wv_stage(grey_view, 300.0F, 220.0F), wv_stage(blue_view, 300.0F, 220.0F)));

    auto cap_view = make_webview(WebViewProps().set_url("https://example.com"));
    props.push_back(demo_prop_specimen(
        caps_line(*cap_view) + "; modes stay callable with no engine and return 0 / empty results",
        au::Column{
            au::Text{"url() = " + cap_view->url()},
            au::Text{"zoom_factor() = " + std::to_string(cap_view->zoom_factor())},
            au::Text{"javascript_enabled() = " + std::string{cap_view->javascript_enabled() ? "true" : "false"}},
            au::Text{"background() = " + std::to_string(cap_view->background().r) + ", " +
                     std::to_string(cap_view->background().g) + ", " + std::to_string(cap_view->background().b)}}));

    au::Node props_body = demo_group(std::move(props), 12.0F);

    // =================== 3 Linkages ===================
    std::vector<au::Node> linkages;

    // Linkage 1: load_url / load_html + navigation/title callbacks.
    auto nav_status = std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"navigation: idle"});
    auto nav_view = make_webview(WebViewProps().set_url("https://example.com/start"));
    nav_view->set_on_navigation(
        [nav_status](const std::string &uri, au::webview::WebViewNavigationState state) -> void {
            nav_status->set(
                au::LocalizedString{"on_navigation: " + uri + " | state=" + std::to_string(static_cast<int>(state))});
        });
    nav_view->set_on_title_changed([nav_status](const std::string &title) -> void {
        nav_status->set(au::LocalizedString{"on_title_changed: " + title});
    });
    auto load_a = std::make_shared<au::Button>(au::ButtonProps().set_label("load_url(fixtures/a.html)"));
    load_a->on_click = [nav_view]() -> void { nav_view->load_url("https://example.com/fixtures/a.html"); };
    auto load_b = std::make_shared<au::Button>(au::ButtonProps().set_label("load_url(fixtures/b.html)"));
    load_b->on_click = [nav_view]() -> void { nav_view->load_url("https://example.com/fixtures/b.html"); };
    auto load_html = std::make_shared<au::Button>(au::ButtonProps().set_label("load_html + base_uri"));
    load_html->on_click = [nav_view]() -> void { nav_view->load_html("<h1>Inline</h1>", "https://example.local/"); };
    linkages.push_back(
        demo_group({demo_prop_label("load_url/load_html drive callbacks on_navigation and on_title_changed"),
                    au::Row{au::Node{load_a}, au::Node{load_b}, au::Node{load_html}},
                    au::Text{au::TextProps().set_content(*nav_status)}, wv_stage(nav_view)},
                   8.0F));

    // Linkage 2: reload/stop/back/forward + evaluate_script/post_json/request_snapshot status.
    auto op_status = std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"operation: idle"});
    auto ops_view = make_webview(WebViewProps().set_url("https://example.com/app").set_javascript_enabled(true));
    ops_view->set_on_web_message([op_status](const std::string &json) -> void {
        op_status->set(au::LocalizedString{"on_web_message: " + json});
    });
    ops_view->set_on_process_failed([op_status](const std::string &detail) -> void {
        op_status->set(au::LocalizedString{"on_process_failed: " + detail});
    });
    const auto op_button = [op_status](const char *label, std::function<void()> fn) -> std::shared_ptr<au::Button> {
        auto btn = std::make_shared<au::Button>(au::ButtonProps().set_label(label));
        btn->on_click = [op_status, label, fn = std::move(fn)]() -> void {
            fn();
            op_status->set(au::LocalizedString{std::string{label} + " called (no engine returns empty/0 gracefully)"});
        };
        return btn;
    };
    auto reload_btn = op_button("reload", [ops_view]() -> void { ops_view->reload(); });
    auto stop_btn = op_button("stop", [ops_view]() -> void { ops_view->stop(); });
    auto back_btn = op_button("go_back", [ops_view]() -> void { ops_view->go_back(); });
    auto fwd_btn = op_button("go_forward", [ops_view]() -> void { ops_view->go_forward(); });
    auto eval_btn = op_button("evaluate_script", [ops_view]() -> void {
        ops_view->evaluate_script("document.title", [](const std::string &result) -> void { (void)result; });
    });
    auto post_btn = op_button("post_json", [ops_view]() -> void { ops_view->post_json(R"({"type":"ping"})"); });
    auto snap_btn = op_button("request_snapshot", [ops_view]() -> void {
        ops_view->request_snapshot([](const au::Image &image) -> void { (void)image; });
    });
    linkages.push_back(demo_group(
        {demo_prop_label("history/reload/stop + scripting & messaging APIs; all safely degrade without an engine"),
         au::Row{au::Node{reload_btn}, au::Node{stop_btn}, au::Node{back_btn}, au::Node{fwd_btn}},
         au::Row{au::Node{eval_btn}, au::Node{post_btn}, au::Node{snap_btn}},
         au::Text{au::TextProps().set_content(*op_status)},
         au::Text{ops_view->capabilities().unavailable() ? "engine unavailable: placeholder card drawn"
                                                         : "engine available: native/snapshot rendering active"},
         wv_stage(ops_view)},
        8.0F));

    // Linkage 3: mode + background + zoom variants side-by-side, readback props live.
    auto variant_i =
        make_webview(WebViewProps().set_url("https://example.com/interactive").set_mode(WebViewMode::Interactive));
    auto variant_s = make_webview(WebViewProps()
                                      .set_url("https://example.com/snapshot")
                                      .set_mode(WebViewMode::Snapshot)
                                      .set_zoom_factor(1.25F)
                                      .set_javascript_enabled(false)
                                      .set_background(au::Color{254, 243, 199}));
    const auto variant_line =
        std::string{"variant I: mode="} + (variant_i->mode() == WebViewMode::Interactive ? "Interactive" : "Snapshot") +
        ", bg=" + std::to_string(variant_i->background().r) + "," + std::to_string(variant_i->background().g) + "," +
        std::to_string(variant_i->background().b);
    const auto variant_line2 = std::string{"variant S: mode="} +
                               (variant_s->mode() == WebViewMode::Snapshot ? "Snapshot" : "Interactive") +
                               ", zoom=" + std::to_string(variant_s->zoom_factor()) +
                               ", js=" + (variant_s->javascript_enabled() ? "true" : "false");
    linkages.push_back(demo_group(
        {demo_prop_label("mode/zoom/javascript_enabled/background matrix: Interactive default vs Snapshot amber"),
         au::Text{variant_line}, au::Text{variant_line2},
         au::Row{wv_stage(variant_i, 280.0F, 200.0F), wv_stage(variant_s, 280.0F, 200.0F)}},
        8.0F));

    au::Node linkages_body = demo_group(std::move(linkages), 18.0F);

    default_view.reset();
    url_view.reset();
    html_view.reset();
    interactive_view.reset();
    snapshot_view.reset();
    zoom_view.reset();
    grey_view.reset();
    blue_view.reset();
    cap_view.reset();
    nav_status.reset();
    nav_view.reset();
    load_a.reset();
    load_b.reset();
    load_html.reset();
    op_status.reset();
    ops_view.reset();
    reload_btn.reset();
    stop_btn.reset();
    back_btn.reset();
    fwd_btn.reset();
    eval_btn.reset();
    post_btn.reset();
    snap_btn.reset();
    variant_i.reset();
    variant_s.reset();

    return run_sections_demo(std::move(default_body), std::move(props_body), std::move(linkages_body),
                             "WebView · Aurora Demo", 660.0F, 540.0F, "webview");
}
