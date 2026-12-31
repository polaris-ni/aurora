// File dialog demo (non-control, three sections):
//   1 Default      - default automation flow: temporary headless_* hooks preset each call, then reset; path list / save
//   path /
//                    folder path and captured Options shown with Result status.
//   2 Options      - Filter fields, Options five fields, open_file/save_file/open_folder signatures, Result
//   cancellation contract,
//                    public automation hooks (headless_open_result / headless_save_result / headless_folder_result /
//                    headless_last_options / interactive) and platform backend notes.
//   3 Combinations - 1) automation fixed-return drill for all three entries + Options echo (filters recorded for
//   open_folder
//                    though not consumed); 2) cancellation / non-interactive degradation: hooks cleared,
//                    interactive=false -> Ok(empty) not Err, clearly distinguished from Err failure; 3) real
//                    interactive panel: open/save/folder invoke real backend when interactive=true.
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "aurora/app/file_dialog.h"
#include "demo_common.h"

namespace {

auto mk_btn(const std::string &label, std::function<void()> fn) -> au::Node {
    auto b = std::make_shared<au::Button>(au::ButtonProps().set_label(label));
    b->on_click = std::move(fn);
    return au::Node{b};
}

auto opts_text(const au::file_dialog::Options &o) -> std::string {
    std::string s = "Options{title='" + o.title + "' initial_dir='" + o.initial_dir + "' suggested_name='" +
                    o.suggested_name + "' default_extension='" + o.default_extension + "' filters=[";
    for (std::size_t i = 0; i < o.filters.size(); ++i) {
        s += (i == 0 ? "" : ", ") + o.filters[i].name + ":";
        for (std::size_t j = 0; j < o.filters[i].extensions.size(); ++j) {
            s += (j == 0 ? "" : "|") + o.filters[i].extensions[j];
        }
    }
    return s + "]}";
}

auto demo_options() -> au::file_dialog::Options {
    au::file_dialog::Options o;
    o.title = "Aurora File Dialog Demo";
    o.initial_dir = ".";
    o.suggested_name = "report";
    o.default_extension = "txt";
    o.filters = {au::file_dialog::Filter{.name = "Text", .extensions = {"*.txt", "*.md"}},
                 au::file_dialog::Filter{.name = "Images", .extensions = {"*.png", "*.jpg"}}};
    return o;
}

auto call_open_list() -> std::string {
    const auto opts = demo_options();
    const std::string before =
        au::file_dialog::headless_open_result.empty() ? "<empty>" : au::file_dialog::headless_open_result[0];
    (void)before;
    au::file_dialog::headless_open_result = {"aurora-demo/docs/guide.md", "aurora-demo/notes.txt"};
    const auto r = au::file_dialog::open_file(opts);
    std::string out;
    if (r.ok()) {
        out = "open_file => Ok([";
        for (std::size_t i = 0; i < r.value().size(); ++i) {
            out += (i == 0 ? "" : ", ") + r.value()[i];
        }
        out += "])";
    } else {
        out = "open_file => Err(" + std::string{r.error().code()} + ": " + r.error().message + ")";
    }
    if (au::file_dialog::headless_last_options.has_value()) {
        out += " | last_options: " + opts_text(*au::file_dialog::headless_last_options);
    }
    au::file_dialog::headless_open_result.clear();
    au::file_dialog::headless_last_options.reset();
    return out;
}

auto call_save() -> std::string {
    const auto opts = demo_options();
    au::file_dialog::headless_save_result = "aurora-demo/out/report.txt";
    const auto r = au::file_dialog::save_file(opts);
    std::string out = r.ok() ? ("save_file => Ok('" + r.value() + "')")
                             : ("save_file => Err(" + std::string{r.error().code()} + ": " + r.error().message + ")");
    if (au::file_dialog::headless_last_options.has_value()) {
        out += " | last_options: " + opts_text(*au::file_dialog::headless_last_options);
    }
    au::file_dialog::headless_save_result.clear();
    au::file_dialog::headless_last_options.reset();
    return out;
}

auto call_folder() -> std::string {
    const auto opts = demo_options();
    au::file_dialog::headless_folder_result = "aurora-demo";
    const auto r = au::file_dialog::open_folder(opts);
    std::string out = r.ok() ? ("open_folder => Ok('" + r.value() + "')")
                             : ("open_folder => Err(" + std::string{r.error().code()} + ": " + r.error().message + ")");
    if (au::file_dialog::headless_last_options.has_value()) {
        out += " | last_options: " + opts_text(*au::file_dialog::headless_last_options) +
               " (filters recorded but open_folder does not consume them)";
    }
    au::file_dialog::headless_folder_result.clear();
    au::file_dialog::headless_last_options.reset();
    return out;
}

}  // namespace

// NOLINTNEXTLINE(bugprone-exception-escape)
auto main() -> int {
    // 1 Default
    auto def_out =
        std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"automation result: press a button"});
    auto def_body = au::Column{
        GradientTitle{"File dialog"},
        au::Text{"1 Default - headless hooks preset then immediately cleared: no modal dialog can hang the demo, "
                 "Result + paths shown."},
        au::Row{
            mk_btn("open_file (automation fixed return)",
                   [def_out]() { def_out->set(au::LocalizedString{call_open_list()}); }),
            mk_btn("save_file (automation fixed return)",
                   [def_out]() { def_out->set(au::LocalizedString{call_save()}); }),
            mk_btn("open_folder (automation fixed return)",
                   [def_out]() { def_out->set(au::LocalizedString{call_folder()}); }),
        },
        au::Text{au::TextProps().set_content(*def_out)},
    };

    // 2 Options
    std::vector<au::Node> props;
    props.push_back(demo_prop_label("2 Options - API surface (namespace aurora::file_dialog; app/file_dialog.h)"));
    props.emplace_back(
        au::Text{"struct Filter { std::string name; std::vector<std::string> extensions; } e.g. Filter{\"Text\", "
                 "{\"*.txt\",\"*.md\"}}"});
    props.emplace_back(
        au::Text{"struct Options { title; initial_dir; suggested_name; default_extension; std::vector<Filter> filters; "
                 "} -- all strings UTF-8 narrow; empty = no intent"});
    props.emplace_back(
        au::Text{"Result<std::vector<std::string>> open_file(const Options& = {}) : multi-select; cancel = Ok({}) not "
                 "Err; Err only for COM/dialog creation failure"});
    props.emplace_back(
        au::Text{"Result<std::string> save_file(const Options& = {}) : suggested_name + default_extension consumed; "
                 "cancel = Ok(\"\"); open_file/open_folder do not consume save-only fields"});
    props.emplace_back(
        au::Text{"Result<std::string> open_folder(const Options& = {}) : directory mode; "
                 "filters/suggested_name/default_extension ignored; cancel = Ok(\"\")"});
    props.push_back(demo_prop_label("Automation & platform hooks (inline globals in app/file_dialog.h):"));
    props.emplace_back(
        au::Text{"headless_open_result (vector<string>) | headless_save_result (string) | headless_folder_result "
                 "(string) preset return values; empty = enter real/cancel path"});
    props.emplace_back(
        au::Text{"headless_last_options (optional<Options>) records last passed Options in all entries BEFORE hook "
                 "checks; reset() distinguishes never-called vs called-empty"});
    props.emplace_back(
        au::Text{"interactive bool default true: false => hooks empty returns bare Ok empty without opening any dialog "
                 "(non-interactive / CI protection)"});
    props.emplace_back(
        au::Text{"Priority everywhere: headless hook non-empty -> return it; else interactive=false -> Ok empty; else "
                 "real system/self-drawn dialog."});
    props.emplace_back(
        au::Text{"Platform backends: Windows COM IFileDialog (SetTitle/SetFolder/SetFileName/SetDefaultExtension); "
                 "macOS AppKit NS panel; Linux or macOS non-AppKit self-drawn modal Dialog+ListView+TextInput via "
                 "Application::run_modal; other platforms inline fallback hooks only."});
    props.emplace_back(
        au::Text{"Threading: main-thread only; callbacks/options are consumed synchronously; restore hooks to empty "
                 "after tests."});
    au::Node props_body = demo_group(std::move(props), 4.0F);

    // 3 Combinations
    std::vector<au::Node> comb;
    auto combo_out =
        std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"3 Combinations log: run a step"});

    comb.push_back(demo_prop_label("3 Combinations 1 - automation fixed-return drill + Options five-field echo"));
    comb.emplace_back(au::Row{
        mk_btn("automation: open_file with options",
               [def_out = combo_out]() { def_out->set(au::LocalizedString{call_open_list()}); }),
        mk_btn("automation: save_file suggested_name+ext",
               [def_out = combo_out]() { def_out->set(au::LocalizedString{call_save()}); }),
        mk_btn("automation: open_folder filters recorded not consumed",
               [def_out = combo_out]() { def_out->set(au::LocalizedString{call_folder()}); }),
    });

    comb.push_back(demo_prop_label("3 Combinations 2 - cancel / non-interactive degradation: Ok empty is NOT Err"));
    comb.push_back(mk_btn("clear hooks + interactive=false -> call all three (Ok empty)", [combo_out]() {
        au::file_dialog::headless_open_result.clear();
        au::file_dialog::headless_save_result.clear();
        au::file_dialog::headless_folder_result.clear();
        au::file_dialog::headless_last_options.reset();
        const bool prev = au::file_dialog::interactive;
        au::file_dialog::interactive = false;
        const auto opts = demo_options();
        const auto ro = au::file_dialog::open_file(opts);
        const auto rs = au::file_dialog::save_file(opts);
        const auto rf = au::file_dialog::open_folder(opts);
        au::file_dialog::interactive = prev;
        std::string msg = "non-interactive results: ";
        msg += "open_file=" + (ro.ok() ? std::string{"Ok(size="} + std::to_string(ro.value().size()) + ")"
                                       : "Err(" + std::string{ro.error().code()} + ")");
        msg += " | save_file=" + (rs.ok() ? "Ok('" + rs.value() + "')" : "Err(" + std::string{rs.error().code()} + ")");
        msg +=
            " | open_folder=" + (rf.ok() ? "Ok('" + rf.value() + "')" : "Err(" + std::string{rf.error().code()} + ")");
        msg +=
            "  <- Ok empty means cancel/non-interactive; Err(code, message) is reserved for real failure (e.g. COM "
            "init failure)";
        combo_out->set(au::LocalizedString{msg});
    }));
    comb.push_back(mk_btn("show formatter for real Err vs Ok empty (conceptual contrast)", [combo_out]() {
        au::file_dialog::headless_save_result.clear();
        au::file_dialog::headless_folder_result.clear();
        au::file_dialog::headless_open_result.clear();
        au::file_dialog::headless_last_options.reset();
        const bool prev = au::file_dialog::interactive;
        au::file_dialog::interactive = false;
        const auto r = au::file_dialog::save_file(demo_options());
        au::file_dialog::interactive = prev;
        combo_out->set(au::LocalizedString{
            std::string{"actual non-interactive save_file: "} +
            (r.ok() ? "Ok('') -> treat as user cancelled (no error toast)"
                    : "Err(" + std::string{r.error().code()} + ")") +
            "   ||   hypothetical failure branch formats as: Err(code: message) -> show retry/error UI"});
    }));

    comb.push_back(demo_prop_label(
        "3 Combinations 3 - real interactive dialogs (only when you click; restores hooks + interactive=true)"));
    auto real_out =
        std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"real dialog result: none yet"});
    comb.emplace_back(au::Row{
        mk_btn("real open_file (multi-select + filters)",
               [real_out]() {
                   au::file_dialog::headless_open_result.clear();
                   au::file_dialog::headless_save_result.clear();
                   au::file_dialog::headless_folder_result.clear();
                   au::file_dialog::headless_last_options.reset();
                   au::file_dialog::interactive = true;
                   const auto r = au::file_dialog::open_file(demo_options());
                   if (r.ok()) {
                       std::string msg = "real open_file => Ok(" + std::to_string(r.value().size()) + " paths)";
                       for (const auto &p : r.value()) {
                           msg += "\n  " + p;
                       }
                       if (r.value().empty()) {
                           msg += " (empty = cancelled)";
                       }
                       real_out->set(au::LocalizedString{msg});
                   } else {
                       real_out->set(au::LocalizedString{"real open_file => Err(" + std::string{r.error().code()} +
                                                         ": " + r.error().message + ")"});
                   }
               }),
        mk_btn(
            "real save_file (suggested report + default ext txt)",
            [real_out]() {
                au::file_dialog::headless_open_result.clear();
                au::file_dialog::headless_save_result.clear();
                au::file_dialog::headless_folder_result.clear();
                au::file_dialog::headless_last_options.reset();
                au::file_dialog::interactive = true;
                const auto r = au::file_dialog::save_file(demo_options());
                real_out->set(au::LocalizedString{
                    r.ok()
                        ? ("real save_file => Ok('" + r.value() + "')" + (r.value().empty() ? " (cancelled)" : ""))
                        : ("real save_file => Err(" + std::string{r.error().code()} + ": " + r.error().message + ")")});
            }),
        mk_btn("real open_folder (directory mode, no filter dropdown)",
               [real_out]() {
                   au::file_dialog::headless_open_result.clear();
                   au::file_dialog::headless_save_result.clear();
                   au::file_dialog::headless_folder_result.clear();
                   au::file_dialog::headless_last_options.reset();
                   au::file_dialog::interactive = true;
                   const auto r = au::file_dialog::open_folder(demo_options());
                   real_out->set(au::LocalizedString{
                       r.ok()
                           ? ("real open_folder => Ok('" + r.value() + "')" + (r.value().empty() ? " (cancelled)" : ""))
                           : ("real open_folder => Err(" + std::string{r.error().code()} + ": " + r.error().message +
                              ")")});
               }),
    });
    comb.emplace_back(au::Text{au::TextProps().set_content(*real_out)});
    comb.emplace_back(au::Text{au::TextProps().set_content(*combo_out)});
    comb.emplace_back(
        au::Text{"Platform note: Windows uses COM IFileDialog; Linux uses self-drawn modal via Application::run_modal; "
                 "save_file inspects default_extension auto-completion when filename has no dot; open_folder never "
                 "shows a filter dropdown."});

    return run_sections_demo(std::move(def_body), std::move(props_body), demo_group(std::move(comb), 5.0F),
                             "File dialog · Aurora Demo", 960.0F, 1020.0F, "file_dialog");
}
