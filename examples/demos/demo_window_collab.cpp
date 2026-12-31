// Multi-window collaboration data layer demo (non-control):
//   1 Default      - WindowEventBus typed routing: TextNote vs ProgressTick, post with sender ids,
//                    RAII Subscription lifetimes, subscriber_count.
//   2 Options      - filter_from source-window filtering, explicit off(token), clear(), WindowGeometry JSON
//                    round-trip and Preferences save/load with usability check.
//   3 Combinations - two simulated windows ("editor" 101 / "preview" 102) exchanging notes and progress,
//                    filtered listener, manual token unsubscribe, geometry persistence in a Preferences group.
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "aurora/app/display.h"
#include "aurora/app/window_bus.h"
#include "aurora/app/window_geometry.h"
#include "aurora/core/json.h"
#include "aurora/preferences/preferences.h"
#include "demo_common.h"

namespace {

using namespace aurora;

struct TextNote {
    std::string text;
};

struct ProgressTick {
    int value = 0;
};

auto mk_btn(const std::string &label, std::function<void()> fn) -> Node {
    auto b = std::make_shared<Button>(ButtonProps().set_label(label));
    b->on_click = std::move(fn);
    return Node{b};
}

auto display_list_demo() -> std::vector<Display> {
    return {
        Display{
            .id = 1,
            .name = "Demo-Left",
            .bounds = Rect{.origin = Point{.x = 0.0F, .y = 0.0F}, .size = Size{.width = 1920.0F, .height = 1080.0F}},
            .work_area = Rect{.origin = Point{.x = 0.0F, .y = 0.0F}, .size = Size{.width = 1920.0F, .height = 1040.0F}},
            .scale_factor = 1.0F,
            .is_primary = true},
        Display{
            .id = 2,
            .name = "Demo-Right",
            .bounds = Rect{.origin = Point{.x = 1920.0F, .y = 0.0F}, .size = Size{.width = 2560.0F, .height = 1440.0F}},
            .work_area =
                Rect{.origin = Point{.x = 1920.0F, .y = 0.0F}, .size = Size{.width = 2560.0F, .height = 1400.0F}},
            .scale_factor = 1.5F,
            .is_primary = false},
    };
}

auto geometry_to_text(const WindowGeometry &g) -> std::string {
    return "origin=(" + std::to_string(static_cast<int>(g.origin.x)) + "," +
           std::to_string(static_cast<int>(g.origin.y)) + ") size=" + std::to_string(static_cast<int>(g.size.width)) +
           "x" + std::to_string(static_cast<int>(g.size.height)) + " mode=" + std::string{to_string(g.mode)} +
           " display_id=" + std::to_string(g.display_id);
}

}  // namespace

// NOLINTNEXTLINE(bugprone-exception-escape)
auto main() -> int {
    auto bus = std::make_shared<WindowEventBus>();
    auto log = std::make_shared<State<LocalizedString>>(LocalizedString{"event log: (no posts yet)"});
    auto append = [log](const std::string &line) {
        const std::string prev = log->get().text;
        const std::string next = prev.starts_with("event log: ") ? prev + "\n" + line : line;
        log->set(LocalizedString{next});
    };

    auto sub_note = std::make_shared<Subscription>(bus->on<TextNote>([append](const TextNote &e, WindowId from) {
        append("TextNote from=" + std::to_string(static_cast<unsigned long long>(from)) + " text=\"" + e.text + "\"");
    }));
    auto sub_tick =
        std::make_shared<Subscription>(bus->on<ProgressTick>([append](const ProgressTick &e, WindowId from) {
            append("ProgressTick from=" + std::to_string(static_cast<unsigned long long>(from)) +
                   " value=" + std::to_string(e.value));
        }));

    // 1 Default
    au::Node default_body = au::Column{
        GradientTitle{"Window Event Bus & Geometry"},
        au::Text{"1 Default - WindowEventBus (app/window_bus.h): typed sync fan-out on main thread. Application::bus() "
                 "returns WindowEventBus& shared by all windows; a standalone bus is used here to stay deterministic."},
        au::Text{"Two subscribers registered: on<TextNote> and on<ProgressTick>. Posting one type never invokes the "
                 "other subscriber."},
        au::Row{
            mk_btn("post TextNote from window 101",
                   [bus, append]() {
                       bus->post(TextNote{.text = "hello from editor"}, WindowId{101});
                       append("-- subscribers=" + std::to_string(bus->subscriber_count()));
                   }),
            mk_btn("post ProgressTick from window 102",
                   [bus, append]() {
                       bus->post(ProgressTick{.value = 42}, WindowId{102});
                       append("-- subscribers=" + std::to_string(bus->subscriber_count()));
                   }),
            mk_btn("post ProgressTick with default WindowId",
                   [bus, append]() {
                       bus->post(ProgressTick{.value = 7});
                       append("-- default from=AURORA_INVALID_WINDOW_ID");
                   }),
        },
        au::Text{au::TextProps().set_content(*log)},
        au::Text{"WindowGeometry default round-trip:"},
        au::Text{[]() {
            const WindowGeometry g{.origin = Point{.x = 120.0F, .y = 80.0F},
                                   .size = Size{.width = 960.0F, .height = 640.0F},
                                   .mode = WindowMode::Normal,
                                   .display_id = 1};
            const auto j = window_geometry_to_json(g);
            const auto back = window_geometry_from_json(j);
            return geometry_to_text(g) + " -> JSON keys: origin_x/origin_y/width/height/mode/display_id -> parsed: " +
                   (back ? geometry_to_text(*back) : std::string{"nullopt"});
        }()},
    };

    // 2 Options
    auto options_out = std::make_shared<State<LocalizedString>>(LocalizedString{"options: press a button"});
    auto filtered_count = std::make_shared<State<LocalizedString>>(LocalizedString{"0"});
    std::vector<au::Node> props;
    props.push_back(demo_prop_label("2 Options - filter_from, off(token), geometry JSON & Preferences"));
    props.emplace_back(
        au::Text{"on<T>(std::function<void(const T&, WindowId)> cb, WindowId filter_from = AURORA_INVALID_WINDOW_ID) "
                 "-> Subscription. filter_from restricts delivery to posts whose `from` equals that window id; "
                 "INVALID_WINDOW_ID receives all. Callback receives payload + publisher id."});
    props.emplace_back(
        au::Text{"post<T>(const T& payload, WindowId from = AURORA_INVALID_WINDOW_ID): synchronous fan-out, copies "
                 "subscriber list first so callbacks may add/cancel subscriptions safely."});
    props.emplace_back(
        au::Text{"Subscription is RAII (reset()/destructor cancels). WindowEventBus::off(Token) cancels by numeric "
                 "token; Token is assigned per bus sequentially from 1 on each on<T>() registration. clear() cancels "
                 "all. subscriber_count() totals entries across all event types."});
    props.emplace_back(
        au::Text{"WindowGeometry fields: Point origin (screen physical px), Size size (outer frame physical px), "
                 "WindowMode mode (Normal/Maximized/Minimized/FullScreen), int display_id (-1 unknown). "
                 "window_geometry_to_json emits keys: origin_x, origin_y, width, height, mode, display_id. "
                 "window_geometry_from_json returns std::nullopt on missing key/type mismatch/mode out of [0,3]."});
    props.emplace_back(au::Text{
        "is_window_geometry_usable(g, displays): positive size and intersects any Display::work_area (partial "
        "offscreen allowed). is_window_geometry_usable(g): uses app::list_displays(). save_window_geometry(prefs, key, "
        "g) / load_window_geometry(prefs, key) and Group overloads (Preferences::group('windows')) store/read via "
        "Preferences; load returns nullopt when missing/malformed/unusable."});
    props.emplace_back(au::Row{
        mk_btn("add filter_from=101 Note subscriber",
               [bus, append, filtered_count]() {
                   static std::shared_ptr<Subscription> filtered;  // demo-only holder; kept alive for the section
                   filtered = std::make_shared<Subscription>(bus->on<TextNote>(
                       [append, filtered_count](const TextNote &e, WindowId) {
                           filtered_count->set(
                               LocalizedString{std::to_string(std::stoi(std::string{filtered_count->get().text}) + 1)});
                           append("filtered(101) TextNote: " + e.text);
                       },
                       WindowId{101}));
                   append("added filter_from=101, subscribers=" + std::to_string(bus->subscriber_count()));
               }),
        mk_btn("post TextNote from 101", [bus]() { bus->post(TextNote{.text = "from 101"}, WindowId{101}); }),
        mk_btn("post TextNote from 102", [bus]() { bus->post(TextNote{.text = "from 102"}, WindowId{102}); }),
        mk_btn("post TextNote with no sender", [bus]() { bus->post(TextNote{.text = "no sender"}); }),
    });
    props.emplace_back(au::Text{"filtered subscriber hit count:"});
    props.emplace_back(au::Text{au::TextProps().set_content(*filtered_count)});
    props.emplace_back(au::Row{
        mk_btn("demo off(token=1) on a fresh bus",
               [append]() {
                   WindowEventBus fresh;
                   auto s1 =
                       fresh.on<TextNote>([append](const TextNote &e, WindowId) { append("fresh s1 got " + e.text); });
                   auto s2 =
                       fresh.on<TextNote>([append](const TextNote &e, WindowId) { append("fresh s2 got " + e.text); });
                   append("fresh bus subscribers=" + std::to_string(fresh.subscriber_count()));
                   fresh.off(WindowEventBus::Token{1});
                   fresh.post(TextNote{.text = "after off(1)"});
                   append("after off(token=1) subscribers=" + std::to_string(fresh.subscriber_count()));
                   (void)s1;
                   (void)s2;
               }),
        mk_btn("clear() main bus subscriptions",
               [bus, sub_note, sub_tick, append]() {
                   bus->clear();
                   (*sub_note).reset();
                   (*sub_tick).reset();
                   append("bus.clear() done, subscribers=" + std::to_string(bus->subscriber_count()));
               }),
    });
    props.emplace_back(au::Text{au::TextProps().set_content(*options_out)});
    props.emplace_back(au::Row{
        mk_btn("geometry JSON + usability on 2 fake displays",
               [options_out]() {
                   const auto displays = display_list_demo();
                   const WindowGeometry onscreen{.origin = Point{.x = 200.0F, .y = 100.0F},
                                                 .size = Size{.width = 800.0F, .height = 600.0F},
                                                 .mode = WindowMode::Maximized,
                                                 .display_id = 1};
                   const WindowGeometry second{.origin = Point{.x = 2100.0F, .y = 100.0F},
                                               .size = Size{.width = 800.0F, .height = 600.0F},
                                               .mode = WindowMode::Normal,
                                               .display_id = 2};
                   const WindowGeometry offscreen{.origin = Point{.x = 9000.0F, .y = 9000.0F},
                                                  .size = Size{.width = 800.0F, .height = 600.0F},
                                                  .mode = WindowMode::Normal,
                                                  .display_id = 9};
                   const WindowGeometry zero{.origin = Point{.x = 0.0F, .y = 0.0F},
                                             .size = Size{.width = 0.0F, .height = 600.0F},
                                             .mode = WindowMode::Normal,
                                             .display_id = 1};
                   const auto j = window_geometry_to_json(onscreen);
                   const std::string js = json::dump(j).value_or("");
                   options_out->set(LocalizedString{
                       std::string{"JSON="} + js +
                       "\nonscreen usable=" + (is_window_geometry_usable(onscreen, displays) ? "true" : "false") +
                       " second usable=" + (is_window_geometry_usable(second, displays) ? "true" : "false") +
                       " offscreen usable=" + (is_window_geometry_usable(offscreen, displays) ? "true" : "false") +
                       " zero-size usable=" + (is_window_geometry_usable(zero, displays) ? "true" : "false")});
               }),
        mk_btn("Preferences group('windows') save/load",
               [options_out]() {
                   preferences::Preferences prefs;
                   auto wins = prefs.group("windows");
                   const WindowGeometry main_g{.origin = Point{.x = 300.0F, .y = 220.0F},
                                               .size = Size{.width = 1280.0F, .height = 800.0F},
                                               .mode = WindowMode::Normal,
                                               .display_id = 1};
                   const WindowGeometry aux_g{.origin = Point{.x = 1700.0F, .y = 240.0F},
                                              .size = Size{.width = 640.0F, .height = 420.0F},
                                              .mode = WindowMode::Normal,
                                              .display_id = 1};
                   save_window_geometry(wins, "main", main_g);
                   save_window_geometry(wins, "prefs", aux_g);
                   const auto main_loaded = load_window_geometry(wins, "main");
                   const auto missing = load_window_geometry(wins, "missing");
                   options_out->set(LocalizedString{std::string{"group windows: main="} +
                                                    (main_loaded ? geometry_to_text(*main_loaded) : "nullopt") +
                                                    " | missing=" + (missing ? "loaded" : "nullopt") +
                                                    " | group keys stored under windows.main / windows.prefs"});
               }),
    });

    // 3 Combinations
    auto comb_out = std::make_shared<State<LocalizedString>>(LocalizedString{"collab scenario: press a button"});
    auto progress_value = std::make_shared<State<int>>(0);
    std::vector<au::Node> comb;
    comb.push_back(
        demo_prop_label("3 Combinations - two simulated windows (editor=101, preview=102) over one shared bus"));
    comb.emplace_back(
        au::Text{"Scenario: editor posts TextNote; preview listens to all notes while an audit subscriber listens only "
                 "to source 101; preview publishes ProgressTick consumed by editor. Geometry persistence remembers "
                 "both windows in Preferences::group('windows')."});
    auto audit_hits = std::make_shared<State<LocalizedString>>(LocalizedString{"0"});
    comb.emplace_back(au::Row{
        mk_btn("wire collab subscribers",
               [bus, comb_out, audit_hits]() {
                   static std::vector<std::shared_ptr<Subscription>> subs;
                   subs.clear();
                   subs.push_back(
                       std::make_shared<Subscription>(bus->on<TextNote>([comb_out](const TextNote &e, WindowId from) {
                           comb_out->set(LocalizedString{"preview(102) received TextNote from " +
                                                         std::to_string(static_cast<unsigned long long>(from)) + ": " +
                                                         e.text});
                       })));
                   subs.push_back(std::make_shared<Subscription>(bus->on<TextNote>(
                       [audit_hits](const TextNote &, WindowId) {
                           audit_hits->set(
                               LocalizedString{std::to_string(std::stoi(std::string{audit_hits->get().text}) + 1)});
                       },
                       WindowId{101})));
                   subs.push_back(std::make_shared<Subscription>(
                       bus->on<ProgressTick>([comb_out](const ProgressTick &e, WindowId from) {
                           comb_out->set(LocalizedString{"editor(101) received ProgressTick from " +
                                                         std::to_string(static_cast<unsigned long long>(from)) + ": " +
                                                         std::to_string(e.value)});
                       })));
                   comb_out->set(LocalizedString{"wired 3 subscribers, subscriber_count=" +
                                                 std::to_string(bus->subscriber_count())});
               }),
        mk_btn("editor(101) posts TextNote", [bus]() { bus->post(TextNote{.text = "draft v2 saved"}, WindowId{101}); }),
        mk_btn("preview(102) posts TextNote",
               [bus]() { bus->post(TextNote{.text = "layout refreshed"}, WindowId{102}); }),
        mk_btn("preview(102) posts ProgressTick",
               [bus, progress_value]() {
                   progress_value->set(progress_value->get() + 25);
                   bus->post(ProgressTick{.value = progress_value->get()}, WindowId{102});
               }),
    });
    comb.emplace_back(au::Text{"audit(filter_from=101) hit count:"});
    comb.emplace_back(au::Text{au::TextProps().set_content(*audit_hits)});
    comb.emplace_back(au::Row{
        mk_btn("persist both windows geometry in Preferences group",
               [comb_out]() {
                   preferences::Preferences prefs;
                   auto wins = prefs.group("windows");
                   save_window_geometry(wins, "main",
                                        WindowGeometry{.origin = Point{.x = 0.0F, .y = 0.0F},
                                                       .size = Size{.width = 1440.0F, .height = 900.0F},
                                                       .mode = WindowMode::Normal,
                                                       .display_id = 1});
                   save_window_geometry(wins, "preview",
                                        WindowGeometry{.origin = Point{.x = 1000.0F, .y = 120.0F},
                                                       .size = Size{.width = 900.0F, .height = 700.0F},
                                                       .mode = WindowMode::Normal,
                                                       .display_id = 1});
                   const auto m = load_window_geometry(wins, "main");
                   const auto p = load_window_geometry(wins, "preview");
                   comb_out->set(LocalizedString{std::string{"persisted: main="} +
                                                 (m ? geometry_to_text(*m) : "nullopt") +
                                                 "; preview=" + (p ? geometry_to_text(*p) : "nullopt") +
                                                 " (load validates usability against current system displays)"});
               }),
        mk_btn("post malformed JSON geometry",
               [comb_out]() {
                   const auto bad = json::parse("{\"origin_x\":10}");
                   if (bad.ok()) {
                       const auto g = window_geometry_from_json(bad.value());
                       comb_out->set(
                           LocalizedString{std::string{"malformed JSON -> window_geometry_from_json="} +
                                           (g ? "parsed" : "nullopt (missing keys treated as format error)")});
                   } else {
                       comb_out->set(LocalizedString{"malformed JSON parse failed as expected"});
                   }
               }),
    });
    comb.emplace_back(au::Text{au::TextProps().set_content(*comb_out)});
    comb.emplace_back(
        au::Text{"Use Application::bus() inside a real multi-window Application for cross-window delivery; bus is "
                 "main-thread synchronous and WindowEventBus is non-copyable/non-movable."});

    return run_sections_demo(std::move(default_body), demo_group(std::move(props), 5.0F),
                             demo_group(std::move(comb), 5.0F), "Window Collab · Aurora Demo", 1060.0F, 1180.0F,
                             "window_collab");
}
