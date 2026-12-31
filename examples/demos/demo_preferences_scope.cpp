// Preferences scope / watch / persistence demo (non-control, three sections):
//   1 Default      - bool + string keys read/written and shown in window; dirty memory write vs explicit flush.
//   2 Options      - grouped keys (group_a/group_b same 'theme' isolated), value types bool/int/string + fallback,
//                    remove key vs clear group, watch() ReadOnlyState handle push, flush/reload persistence timing,
//                    file-mode construction (temporary demo file, never touches user config).
//   3 Combinations - 1) two views sharing same Preferences subscribe watch<bool> dark mode and auto-sync;
//                    2) profile.default / profile.admin font_size isolation + remove fallback to default while admin
//                    stays 20; 3) reopen same file proves persistence; cleanup demo file resets to defaults.
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "aurora/preferences/preferences.h"
#include "demo_common.h"

namespace {

auto mk_btn(const std::string &label, std::function<void()> fn) -> au::Node {
    auto b = std::make_shared<au::Button>(au::ButtonProps().set_label(label));
    b->on_click = std::move(fn);
    return au::Node{b};
}

// A tiny view widget that subscribes to ReadOnlyState<bool> and paints on push.
class BoolView : public au::Widget {
  public:
    BoolView(std::string name, au::ReadOnlyState<bool> src) : name_(std::move(name)), src_(std::move(src)) {
        set_focusable(false);
    }
    [[nodiscard]] auto type_name() const -> const char * override { return "BoolView"; }
    auto collect_signals(au::StateSink &out) -> void override { out.push(src_); }

  protected:
    auto on_layout(const au::Constraints &c, const au::BuildContext & /*ctx*/) -> au::Size override {
        return c.constrain(au::Size{.width = 280.0F, .height = 54.0F});
    }
    auto on_paint(au::Painter &p, const au::Rect &b, const au::BuildContext & /*ctx*/) -> void override {
        const bool dark = src_.get();
        p.fill_rounded_rect(b, 8.0F, dark ? au::Color{30, 41, 59} : pal::AURORA_PRIMARY_SOFT);
        p.draw_rounded_border(b, 8.0F, 1.0F, dark ? au::Color{148, 163, 184} : pal::AURORA_PRIMARY);
        p.draw_text(au::Rect{.origin = au::Point{.x = b.origin.x + 10.0F, .y = b.origin.y + 8.0F},
                             .size = au::Size{.width = b.size.width - 20.0F, .height = 18.0F}},
                    name_, au::Font{.size_pt = 11.0F}, dark ? au::Color{241, 245, 249} : pal::AURORA_TEXT);
        p.draw_text(au::Rect{.origin = au::Point{.x = b.origin.x + 10.0F, .y = b.origin.y + 28.0F},
                             .size = au::Size{.width = b.size.width - 20.0F, .height = 18.0F}},
                    std::string{"dark = "} + (dark ? "true (auto-pushed by watch)" : "false (auto-pushed by watch)"),
                    au::Font{.size_pt = 11.0F}, dark ? au::Color{134, 239, 172} : pal::AURORA_MUTED);
    }

  private:
    std::string name_;
    au::ReadOnlyState<bool> src_;
};

auto demo_file_path() -> std::filesystem::path {
    return std::filesystem::temp_directory_path() / "aurora_demo_preferences_scope.json";
}

}  // namespace

// NOLINTNEXTLINE(bugprone-exception-escape)
auto main() -> int {
    // 1 Default
    auto prefs = std::make_shared<au::preferences::Preferences>();
    auto value_out =
        std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"current: dark=false language=en"});
    auto refresh = [prefs, value_out]() -> void {
        value_out->set(
            au::LocalizedString{"current: dark=" + std::string{prefs->get<bool>("dark", false) ? "true" : "false"} +
                                " language=" + prefs->get<std::string>("language", "en")});
    };
    refresh();
    au::Node default_body = au::Column{
        GradientTitle{"Preferences"},
        au::Text{"1 Default - bool + string keys on an in-memory Preferences instance; set updates memory + watch "
                 "State, flush persists"},
        au::Row{
            mk_btn("set dark = !dark (bool)",
                   [prefs, refresh]() {
                       prefs->set("dark", !prefs->get<bool>("dark", false));
                       refresh();
                   }),
            mk_btn("set language = zh / en",
                   [prefs, refresh]() {
                       prefs->set("language", prefs->get<std::string>("language", "en") == "en" ? "zh" : "en");
                       refresh();
                   }),
        },
        au::Text{au::TextProps().set_content(*value_out)},
        au::Text{"Memory-mode Preferences::flush() returns error (no file bound); file mode demonstrated in "
                 "Combinations below."},
    };

    // 2 Options
    std::vector<au::Node> props;
    props.push_back(
        demo_prop_label("2 Options - Preferences API (preferences/preferences.h; class Preferences + nested Group)"));
    props.emplace_back(
        au::Text{"Constructors: Preferences() memory-only | Preferences(path) file mode loads on construct | "
                 "Preferences::at(path) | with_location(name, dir) auto .json"});
    props.emplace_back(
        au::Text{"get<T>(key, fallback) / set<T>(key, value) : T = bool, integers, double, std::string, vectors, JSON "
                 "object; missing or type mismatch returns fallback"});
    props.emplace_back(
        au::Text{"group(name) returns Group view: group.get/set/watch/contains/keys/remove/clear + nested "
                 "group('editor'); prefix stored as nested object, independent of flat keys"});
    {
        au::preferences::Preferences p;
        p.group("group_a").set("theme", "light");
        p.group("group_b").set("theme", "dark");
        const auto a = p.group("group_a").get<std::string>("theme", "default");
        const auto b = p.group("group_b").get<std::string>("theme", "default");
        const int missing_int = p.get<int>("no_such_int", 42);
        const auto missing_str = p.get<std::string>("no_such_str", "fallback");
        const bool has_a = p.group("group_a").contains("theme");
        const auto keys = p.group("group_a").keys();
        p.group("group_a").remove("theme");
        const auto a_after = p.group("group_a").get<std::string>("theme", "default");
        const auto b_after = p.group("group_b").get<std::string>("theme", "dark");
        p.group("group_a").set("x", 1);
        p.group("group_a").set("y", 2);
        p.group("group_a").clear();
        props.emplace_back(au::Text{"group isolation: group_a.theme='" + a + "' group_b.theme='" + b +
                                    "' -> remove(group_a.theme) -> group_a='" + a_after + "' group_b stays '" +
                                    b_after + "'"});
        props.emplace_back(au::Text{
            "fallback: get<int>(missing,42)=" + std::to_string(missing_int) +
            " get<string>(missing,'fallback')=" + missing_str +
            "; group_a contains(theme)=" + (has_a ? "true" : "false") + " keys.size=" + std::to_string(keys.size()) +
            " after clear group_a keys.size=" + std::to_string(p.group("group_a").keys().size())});
    }
    props.push_back(demo_prop_label("watch / flush / reload / file mode"));
    props.emplace_back(
        au::Text{"watch<T>(key, fallback) / group.watch<T> returns ReadOnlyState<T>; same key+type reuses same source "
                 "and gets pushed on set/reload/remove; UI subscribes via collect_signals"});
    props.emplace_back(
        au::Text{"set() only updates memory JSON + State (no disk IO); flush() writes through with process file lock; "
                 "reload() rereads file and pushes all watched States; memory mode returns error on flush/reload"});
    props.emplace_back(
        au::Text{"remove/clear use tombstone reliable deletion (persisted via flush, propagate across processes); "
                 "clear(group) only affects that subtree"});
    props.emplace_back(
        au::Text{"Instance registry: instance(name), instance(name, dir), instance_at(name, file) lazily create "
                 "singletons; default config dir prefers XDG_CONFIG_HOME / LOCALAPPDATA / HOME/.config"});
    props.emplace_back(au::Text{"Options{auto_create_dir=true} creates missing parent directories on flush/reload"});
    au::Node props_body = demo_group(std::move(props), 4.0F);

    // 3 Combinations
    std::vector<au::Node> comb;
    comb.push_back(demo_prop_label(
        "3 Combinations 1 - two views subscribe to same watch<bool> dark mode: one toggles, other auto-syncs"));
    auto shared_prefs = std::make_shared<au::preferences::Preferences>();
    auto view_a = std::make_shared<BoolView>("View A (writes dark)", shared_prefs->watch<bool>("dark", false));
    auto view_b =
        std::make_shared<BoolView>("View B (same storage, watch push)", shared_prefs->watch<bool>("dark", false));
    comb.emplace_back(
        au::Row{mk_btn("View A toggles dark",
                       [shared_prefs]() { shared_prefs->set("dark", !shared_prefs->get<bool>("dark", false)); }),
                mk_btn("force View B refresh by set(false)", [shared_prefs]() { shared_prefs->set("dark", false); })});
    comb.emplace_back(au::Row{au::Node{view_a}, au::Node{view_b}});

    // 3.2 scope isolation
    comb.push_back(demo_prop_label(
        "3 Combinations 2 - profile.default vs profile.admin font_size scope isolation + remove fallback"));
    auto prof = std::make_shared<au::preferences::Preferences>();
    auto prof_out =
        std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"profiles: default=14 admin=20"});
    auto prof_refresh = [prof, prof_out]() -> void {
        prof_out->set(au::LocalizedString{
            "profiles: default=" + std::to_string(prof->group("profile").group("default").get<int>("font_size", 12)) +
            " (fallback 12) | admin=" +
            std::to_string(prof->group("profile").group("admin").get<int>("font_size", 12))});
    };
    prof->group("profile").group("default").set("font_size", 14);
    prof->group("profile").group("admin").set("font_size", 20);
    prof_refresh();
    comb.emplace_back(
        au::Row{mk_btn("write both 14 / 20",
                       [prof, prof_refresh]() {
                           prof->group("profile").group("default").set("font_size", 14);
                           prof->group("profile").group("admin").set("font_size", 20);
                           prof_refresh();
                       }),
                mk_btn("remove profile.default.font_size -> fallback 12, admin stays 20", [prof, prof_refresh]() {
                    prof->group("profile").group("default").remove("font_size");
                    prof_refresh();
                })});
    comb.emplace_back(au::Text{au::TextProps().set_content(*prof_out)});

    // 3.3 reopen + cleanup
    comb.push_back(
        demo_prop_label("3 Combinations 3 - close & reopen same temp file (true persistence) and cleanup demo file"));
    auto file_out =
        std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"persistence: press write+flush"});
    comb.emplace_back(au::Row{
        mk_btn("write dark=true, language=zh and flush()",
               [file_out]() {
                   au::preferences::Preferences disk(demo_file_path());
                   disk.set("dark", true);
                   disk.set("language", std::string{"zh"});
                   const auto r = disk.flush();
                   file_out->set(au::LocalizedString{
                       std::string{"file mode flush: "} +
                       (r.ok() ? "Ok -> " + demo_file_path().string() : "Err(" + std::string{r.error().code()} + ")")});
               }),
        mk_btn("reopen new Preferences(same file) and read",
               [file_out]() {
                   au::preferences::Preferences reopened(demo_file_path());
                   file_out->set(au::LocalizedString{
                       "reopened file: dark=" + std::string{reopened.get<bool>("dark", false) ? "true" : "false"} +
                       " language=" + reopened.get<std::string>("language", "en") +
                       " (loaded from disk, not in-memory copy)"});
               }),
        mk_btn("cleanup demo file + reopen -> defaults",
               [file_out]() {
                   std::error_code ec;
                   std::filesystem::remove(demo_file_path(), ec);
                   au::preferences::Preferences reopened(demo_file_path());
                   file_out->set(au::LocalizedString{
                       "after cleanup: exists=" +
                       std::string{std::filesystem::exists(demo_file_path()) ? "true" : "false"} +
                       " dark=" + (reopened.get<bool>("dark", false) ? "true" : "false") + " language=" +
                       reopened.get<std::string>("language", "en") + " (removed=" + (ec ? "io-error" : "ok") + ")"});
               }),
    });
    comb.emplace_back(au::Text{au::TextProps().set_content(*file_out)});
    comb.emplace_back(
        au::Text{"Isolation guarantee: this demo only touches the dedicated temp file "
                 "aurora_demo_preferences_scope.json, never user application config or demo_preferences.json."});

    return run_sections_demo(std::move(default_body), std::move(props_body), demo_group(std::move(comb), 5.0F),
                             "Preferences · Aurora Demo", 980.0F, 960.0F, "preferences_scope");
}
