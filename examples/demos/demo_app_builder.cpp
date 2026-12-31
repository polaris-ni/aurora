// App fluent builder full public surface (non-control, three sections):
//   1 Default      - App public fluent API overview + live main stage built through the same run_sections_demo shell.
//   2 Options      - every App method: make(), title(), size(), view(), surface(), window(), on_frame(), overlay(),
//                    frames(), strict_mode(StrictMode::Off/On), plus run() backend priority and mutual exclusivity
//                    notes.
//   3 Combinations - 1) overlay() layer vs view-embedded badge simulation (clipped vs above all);
//                    2) subprocess self-run: App().title().size().view().overlay().on_frame().frames(10).run() reports
//                    real exit code and elapsed milliseconds;
//                    3) on_frame external state driving and strict_mode toggle explanation (child runs with
//                    StrictMode::On).
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "aurora/app/application.h"
#include "aurora/core/strict_mode.h"
#include "demo_common.h"

namespace {

auto mk_btn(const std::string &label, std::function<void()> fn) -> au::Node {
    auto b = std::make_shared<au::Button>(au::ButtonProps().set_label(label));
    b->on_click = std::move(fn);
    return au::Node{b};
}

// Simulates hierarchy: mode 0 = badge inside clipped view container; mode 1 = App::overlay above all content.
class OverlayStage : public au::Widget {
  public:
    explicit OverlayStage(std::shared_ptr<au::State<int>> mode) : mode_(std::move(mode)) { set_focusable(false); }
    [[nodiscard]] auto type_name() const -> const char * override { return "OverlayStage"; }
    auto collect_signals(au::StateSink &out) -> void override {
        if (mode_) {
            out.push(*mode_);
        }
    }

  protected:
    auto on_layout(const au::Constraints &c, const au::BuildContext & /*ctx*/) -> au::Size override {
        return c.constrain(au::Size{.width = 520.0F, .height = 160.0F});
    }
    auto on_paint(au::Painter &p, const au::Rect &b, const au::BuildContext & /*ctx*/) -> void override {
        p.fill_rect(b, au::Color{241, 245, 249});
        const au::Rect page{.origin = au::Point{.x = b.origin.x + 24.0F, .y = b.origin.y + 26.0F},
                            .size = au::Size{.width = 300.0F, .height = 104.0F}};
        p.fill_rounded_rect(page, 8.0F, pal::AURORA_SURFACE);
        p.draw_rounded_border(page, 8.0F, 2.0F, pal::AURORA_PRIMARY);
        p.draw_text(au::Rect{.origin = au::Point{.x = page.origin.x + 10.0F, .y = page.origin.y + 10.0F},
                             .size = au::Size{.width = page.size.width - 20.0F, .height = 20.0F}},
                    "view(root) content area (scroll/clip container)", au::Font{.size_pt = 11.0F}, pal::AURORA_MUTED);
        const int mode = mode_ ? mode_->get() : 1;
        const au::Rect badge{
            .origin = au::Point{.x = page.origin.x + page.size.width - 122.0F, .y = page.origin.y - 8.0F},
            .size = au::Size{.width = 136.0F, .height = 28.0F}};
        if (mode == 0) {
            // Overlay-like badge placed inside view: clipped at container top edge.
            const au::Rect clipped{
                .origin = au::Point{.x = badge.origin.x, .y = std::max(badge.origin.y, page.origin.y)},
                .size = au::Size{.width = badge.size.width, .height = badge.size.height - 8.0F}};
            p.fill_rounded_rect(clipped, 6.0F, pal::AURORA_DANGER);
            p.draw_text(au::Rect{.origin = au::Point{.x = clipped.origin.x + 6.0F, .y = clipped.origin.y + 6.0F},
                                 .size = au::Size{.width = 120.0F, .height = 16.0F}},
                        "CLIPPED badge", au::Font{.size_pt = 10.0F}, au::Color{255, 255, 255});
            p.draw_text(au::Rect{.origin = au::Point{.x = b.origin.x + 336.0F, .y = b.origin.y + 46.0F},
                                 .size = au::Size{.width = 170.0F, .height = 60.0F}},
                        "mode: ordinary child inside view\n-> clipped by parent bounds", au::Font{.size_pt = 10.0F},
                        pal::AURORA_DANGER);
        } else {
            p.fill_rounded_rect(badge, 6.0F, pal::AURORA_OK);
            p.draw_text(au::Rect{.origin = au::Point{.x = badge.origin.x + 6.0F, .y = badge.origin.y + 6.0F},
                                 .size = au::Size{.width = 124.0F, .height = 16.0F}},
                        "OVERLAY badge", au::Font{.size_pt = 10.0F}, au::Color{255, 255, 255});
            p.draw_text(au::Rect{.origin = au::Point{.x = b.origin.x + 336.0F, .y = b.origin.y + 46.0F},
                                 .size = au::Size{.width = 170.0F, .height = 60.0F}},
                        "mode: App::overlay(widget)\n-> above all pages, not clipped", au::Font{.size_pt = 10.0F},
                        pal::AURORA_OK);
        }
    }

  private:
    std::shared_ptr<au::State<int>> mode_;
};

auto self_exe(char *argv0) -> std::string {
    if (argv0 == nullptr) {
        return {};
    }
    std::error_code ec;
    const auto abs = std::filesystem::absolute(argv0, ec);
    if (!ec) {
        const auto p = std::filesystem::weakly_canonical(abs, ec);
        if (!ec && !p.empty()) {
            return p.string();
        }
    }
    return std::string{argv0};
}

struct ChildResult {
    int exit_code = -1;
    long long elapsed_ms = 0;
    std::string output;
};

auto run_self_frames(const std::string &exe, int frames) -> ChildResult {
    ChildResult res;
    if (exe.empty()) {
        return res;
    }
    const auto log_path =
        std::filesystem::temp_directory_path() /
        ("aurora_app_builder_child_" +
         std::to_string(static_cast<long long>(std::chrono::steady_clock::now().time_since_epoch().count())) + ".log");
    const std::string cmd =
        "\"" + exe + "\" --self-run-frames " + std::to_string(frames) + " > \"" + log_path.string() + "\" 2>&1";
    const auto t0 = std::chrono::steady_clock::now();
    // NOLINTNEXTLINE(cert-env33-c,concurrency-mt-unsafe,bugprone-command-processor)
    const int rc = std::system(cmd.c_str());
    res.elapsed_ms =
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
    res.exit_code = rc;
    std::ifstream in(log_path);
    std::string line;
    while (std::getline(in, line)) {
        if (!res.output.empty()) {
            res.output += "\n";
        }
        res.output += line;
    }
    in.close();
    std::error_code ec;
    std::filesystem::remove(log_path, ec);
    return res;
}

auto child_self_run(int frames) -> int {
    auto counter = std::make_shared<int>(0);
    auto view =
        std::make_shared<au::Text>(au::TextProps().set_content("App fluent subprocess view").set_font_size(16.0F));
    view->set_modifier(au::Modifier{}.padding(16.0F));
    auto overlay = std::make_shared<au::Text>(
        au::TextProps().set_content("OVERLAY frames runner").set_color(au::Color{255, 255, 255}).set_font_size(12.0F));
    overlay->set_modifier(au::Modifier{}.background(pal::AURORA_ACCENT).padding(6.0F));
    au::App::make()
        .title("Aurora App builder self-run")
        .size(360, 200)
        .view(au::Node{view})
        .overlay(overlay)
        .on_frame([counter]() -> void { *counter += 1; })
        .strict_mode(au::StrictMode::On)
        .frames(frames)
        .run();
    AURORA_LOG_RAW("app_builder", "self-run completed frames_requested=", frames, " on_frame_calls=", *counter,
                   " strict_mode=On\n");
    return 0;
}

}  // namespace

// NOLINTNEXTLINE(bugprone-exception-escape)
auto main(int argc, char **argv) -> int {
    std::span<char *> args(argv, argc > 0 ? static_cast<std::size_t>(argc) : 0U);
    if (args.size() >= 2 && std::strcmp(args[1], "--self-run-frames") == 0) {
        int frames = 10;
        if (args.size() >= 3) {
            const std::string raw{args[2]};
            char *end = nullptr;
            const long parsed = std::strtol(raw.c_str(), &end, 10);
            if (end != raw.c_str() && *end == '\0' && parsed >= 0 && parsed <= 1000000L) {
                frames = static_cast<int>(parsed);
            }
        }
        return child_self_run(frames);
    }
    const std::string exe = self_exe(args.empty() ? nullptr : args[0]);

    // 1 Default
    au::Node default_body = au::Column{
        GradientTitle{"App fluent builder"},
        au::Text{"1 Default - App follows the fluent builder pattern: make().title().size().view()... run(); this demo "
                 "shell itself is the default App usage reference."},
        au::Text{"Minimal recipe:  au::App().title(\"Hello\").size(420, 300).view(root).run();"},
        au::Text{"Preserved legacy demo_app covers the minimal recipe with its fixed output contract; this demo covers "
                 "the remaining public methods."},
    };

    // 2 Options
    std::vector<au::Node> props;
    props.push_back(demo_prop_label("2 Options - complete App public methods (verified in app/application.h)"));
    props.emplace_back(
        au::Text{"static App::make() -> App : factory returning default builder (title='Aurora', 800x600, frames=-1, "
                 "StrictMode::Off)"});
    props.emplace_back(
        au::Text{"App& title(std::string) : moves window title into App; App& size(int w, int h) : logical size dp; "
                 "App& view(Node) : moves root widget tree"});
    props.emplace_back(
        au::Text{"App& surface(std::unique_ptr<Surface>) : inject already constructed Surface (custom backend); "
                 "mutually exclusive with window(); in run() priority surface > window > auto_detect"});
    props.emplace_back(
        au::Text{"App& window(std::unique_ptr<Window>) : accept pre-assembled Window from create_window(XxxOptions); "
                 "takes ownership; useful for custom WindowOptions/backend selection"});
    props.emplace_back(
        au::Text{"App& on_frame(std::function<void()>) : callback invoked every frame before present_root; ideal for "
                 "driving external state/Animator without manual Application wiring"});
    props.emplace_back(au::Text{
        "App& overlay(std::shared_ptr<Widget>) : application-level overlay layer forwarded to Window::set_overlay; "
        "independent of view tree, above all pages, never clipped by page containers (e.g. ToastHost/perf HUD)"});
    props.emplace_back(
        au::Text{"App& frames(int n) : run at most n frames then exit automatically (n<=0 unlimited); "
                 "headless/automation friendly. App& strict_mode(StrictMode m) : Off/On applied to Application context "
                 "during run(); On turns degradation into fatal"});
    props.emplace_back(
        au::Text{"void run() : builds Scene from view(), creates Window per priority, installs overlay and on_frame, "
                 "then enters frame loop"});
    props.emplace_back(
        au::Text{"Note: App owns a single Application event loop; do not nest two App::run() calls in one process. "
                 "This demo spawns a child process for live App().run() self-exit."});
    props.push_back(
        demo_prop_label("StrictMode values: Off (default) | On (strict degradation fatal). Children can use "
                        "HeadlessOptions when no display is available; frames(n) keeps automation bounded."));
    au::Node props_body = demo_group(std::move(props), 5.0F);

    // 3 Combinations
    std::vector<au::Node> comb;
    auto overlay_mode = std::make_shared<au::State<int>>(1);
    comb.push_back(demo_prop_label("3 Combinations 1 - overlay(shared_ptr<Widget>) vs ordinary view child layering"));
    comb.emplace_back(
        au::Row{mk_btn("simulate: badge inside view (clipped)", [overlay_mode]() { overlay_mode->set(0); }),
                mk_btn("simulate: App::overlay (above all)", [overlay_mode]() { overlay_mode->set(1); })});
    comb.emplace_back(std::make_shared<OverlayStage>(overlay_mode));

    comb.push_back(demo_prop_label(
        "3 Combinations 2 - subprocess self-run: App().frames(10).run() exits cleanly with exit_code 0"));
    auto child_out =
        std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"subprocess not started yet: press run"});
    comb.emplace_back(au::Row{
        mk_btn("run child: App().title().size().view().overlay().on_frame().strict_mode(On).frames(10).run()",
               // NOLINTNEXTLINE(bugprone-exception-escape)
               [exe, child_out]() {
                   const ChildResult r = run_self_frames(exe, 10);
                   std::string msg = "child exit_code=" + std::to_string(r.exit_code) +
                                     " elapsed=" + std::to_string(r.elapsed_ms) + "ms";
                   if (!r.output.empty()) {
                       msg += " output: " + r.output;
                   }
                   child_out->set(au::LocalizedString{msg});
               }),
        mk_btn("run child: frames(3) quick bound",
               // NOLINTNEXTLINE(bugprone-exception-escape)
               [exe, child_out]() {
                   const ChildResult r = run_self_frames(exe, 3);
                   child_out->set(au::LocalizedString{"child(frames=3) exit_code=" + std::to_string(r.exit_code) +
                                                      " elapsed=" + std::to_string(r.elapsed_ms) +
                                                      "ms output=" + r.output});
               }),
    });
    comb.emplace_back(au::Text{au::TextProps().set_content(*child_out)});
    comb.emplace_back(
        au::Text{"Parent UI stays responsive; child writes its on_frame call count after frames(n) exhausts and "
                 "returns 0. No event loop hang."});

    comb.push_back(
        demo_prop_label("3 Combinations 3 - on_frame external state driving (simulated) + strict_mode toggle"));
    auto frame_count = std::make_shared<au::State<int>>(0);
    auto frame_x = std::make_shared<au::State<double>>(0.0);
    auto strict_on = std::make_shared<bool>(false);
    auto frame_label = std::make_shared<au::State<au::LocalizedString>>(
        au::LocalizedString{"on_frame simulation: frame=0 x=0 strict=Off"});
    auto frame_timer = std::make_shared<au::Timer>(
        std::chrono::milliseconds(16),
        [](const au::ReadOnlyState<int> &) -> au::Node { return au::Node{au::Text{""}}; },
        [frame_count, frame_x, frame_label, strict_on](int) -> void {
            const int n = frame_count->get() + 1;
            frame_count->set(n);
            // Every 30 frames advance target position, mirroring on_frame driving external state.
            if ((n % 30) == 0) {
                frame_x->set(frame_x->get() >= 240.0 ? 0.0 : frame_x->get() + 30.0);
            }
            frame_label->set(au::LocalizedString{"on_frame simulation: frame=" + std::to_string(n) +
                                                 " x=" + std::to_string(static_cast<int>(frame_x->get())) +
                                                 " (updates every 30 frames) strict=" + (*strict_on ? "On" : "Off")});
        });
    comb.emplace_back(au::Row{
        mk_btn("toggle strict_mode Off/On (demo state only; child truly runs StrictMode::On)",
               [strict_on, frame_label, frame_count, frame_x]() {
                   *strict_on = !*strict_on;
                   frame_label->set(au::LocalizedString{
                       "on_frame simulation: frame=" + std::to_string(frame_count->get()) +
                       " x=" + std::to_string(static_cast<int>(frame_x->get())) +
                       " strict=" + (*strict_on ? "On" : "Off") + " - strict mode makes degradation fatal in run()"});
               }),
    });
    comb.emplace_back(au::Text{au::TextProps().set_content(*frame_label)});
    comb.emplace_back(frame_timer);

    return run_sections_demo(std::move(default_body), std::move(props_body), demo_group(std::move(comb), 5.0F),
                             "App builder · Aurora Demo", 940.0F, 900.0F, "app_builder");
}
