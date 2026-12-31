// Result / Error / Diagnostics / JSON demo (non-control, three sections):
//   1 Default    - buttons produce Result<int> success value and Error failure branch; branch labels show outcome.
//   2 Options    - Result ok/value/error propagation; Error public fields (slug, enum code, message,
//   severity/domain/kind,
//                  retryable, hint, where) listed; Error::to_json + Diagnostics explain/report; json::parse/dump valid
//                  vs invalid.
//   3 Combinations - RFC 8259 escaping presets (quotes/backslash/newline/tab/non-ASCII); find_error_by_slug known 5
//   slugs
//                  vs unknown; Diagnostics::report + explain_diagnostic integrated explanation display.
#include <memory>
#include <string>

#include "aurora/core/diagnostics.h"
#include "aurora/core/json.h"
#include "demo_common.h"

// NOLINTNEXTLINE(bugprone-exception-escape)
auto main() -> int {
    // 1 Default
    auto def_status = std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"branch: (none)"});
    auto b_ok = std::make_shared<au::Button>(au::ButtonProps().set_label("produce Result<int> success"));
    b_ok->on_click = [def_status]() -> void {
        au::Result<int> r{42};
        if (r.ok()) {
            def_status->set(au::LocalizedString{"success branch: value=" + std::to_string(r.value())});
        }
    };
    auto b_fail = std::make_shared<au::Button>(au::ButtonProps().set_label("produce Error failure"));
    b_fail->on_click = [def_status]() -> void {
        au::Result<int> r{au::make_error_raw(au::ErrorCode::RuntimeAsyncTimeout, "operation timed out",
                                             au::ErrorOverrides{.hint = "retry later"})};
        if (!r.ok()) {
            def_status->set(au::LocalizedString{"failure branch: message=" + r.error().message +
                                                " slug=" + std::string{r.error().code()}});
        }
    };
    au::Node default_body =
        demo_group({demo_prop_label("1 Default - Result<int> branches: success value vs Error message"),
                    au::Row{au::Node{b_ok}, au::Node{b_fail}}, au::Text{au::TextProps().set_content(*def_status)}},
                   8.0F);

    // 2 Options
    auto opt_fields = std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"press inspect Error"});
    auto b_fields = std::make_shared<au::Button>(au::ButtonProps().set_label("inspect Error fields + to_json"));
    b_fields->on_click = [opt_fields]() -> void {
        au::Error e =
            au::make_error_raw(au::ErrorCode::RuntimeAsyncTimeout, "operation timed out",
                               au::ErrorOverrides{.hint = "increase timeout or retry", .where = "demo_user.cpp:99"});
        std::string s = "Error fields: slug=" + std::string{e.code()} +
                        " code_enum=" + std::to_string(static_cast<int>(e.code_enum)) + " message='" + e.message +
                        "' severity=" + std::to_string(static_cast<int>(e.severity)) +
                        " domain=" + std::to_string(static_cast<int>(e.domain())) +
                        " kind=" + std::to_string(static_cast<int>(e.kind())) +
                        " retryable=" + (e.retryable() ? "true" : "false") + " hint='" + std::string{e.hint()} +
                        "' where='" + e.where() + "'\nError::to_json() = " + e.to_json();
        opt_fields->set(au::LocalizedString{s});
    };
    auto opt_json = std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"JSON: press valid/invalid"});
    auto b_json_valid = std::make_shared<au::Button>(au::ButtonProps().set_label("parse valid JSON + dump"));
    b_json_valid->on_click = [opt_json]() -> void {
        auto parsed = au::json::parse(R"({"name":"Aurora","count":3,"tags":["ui","cpp"]})");
        if (parsed) {
            auto dumped = au::json::dump(parsed.value(), au::json::DumpOptions{.indent = 2});
            opt_json->set(
                au::LocalizedString{"parse ok; dump:\n" + (dumped ? dumped.value() : std::string{"dump failed"})});
        }
    };
    auto b_json_invalid = std::make_shared<au::Button>(au::ButtonProps().set_label("parse invalid JSON"));
    b_json_invalid->on_click = [opt_json]() -> void {
        auto parsed = au::json::parse(R"({"name":"Aurora", broken})");
        opt_json->set(au::LocalizedString{parsed ? "unexpected parse success"
                                                 : "parse failure: slug=" + std::string{parsed.error().code()} +
                                                       " msg=" + parsed.error().message});
    };
    auto b_diag = std::make_shared<au::Button>(au::ButtonProps().set_label("Diagnostics::report + explain_diagnostic"));
    b_diag->on_click = [opt_fields]() -> void {
        au::Error e = au::make_error_raw(au::ErrorCode::RuntimeAsyncTimeout, "operation timed out demo",
                                         au::ErrorOverrides{.where = "demo_user.cpp:99"});
        au::Diagnostics::report(e);
        opt_fields->set(au::LocalizedString{
            "Diagnostics::count()=" + std::to_string(au::Diagnostics::count()) +
            " | explain_diagnostic('async-timeout')=" + au::Diagnostics::explain_diagnostic("async-timeout")});
    };
    au::Node props_body = demo_group(
        {demo_prop_label("2 Options - Result branches, Error public fields, Error::to_json, Diagnostics "
                         "report/explain, json::parse/dump"),
         au::Row{au::Node{b_fields}, au::Node{b_diag}}, au::Row{au::Node{b_json_valid}, au::Node{b_json_invalid}},
         au::Text{au::TextProps().set_content(*opt_fields)}, au::Text{au::TextProps().set_content(*opt_json)}},
        6.0F);

    // 3 Combinations
    auto esc_out = std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"escape test: choose preset"});
    auto make_escape_btn = [esc_out](const std::string &label,
                                     const std::shared_ptr<std::string> &payload) -> std::shared_ptr<au::Button> {
        auto b = std::make_shared<au::Button>(au::ButtonProps().set_label(label));
        b->on_click = [esc_out, payload]() -> void {
            au::Error e = au::make_error_raw(au::ErrorCode::GeneralInvalidArgument, *payload,
                                             au::ErrorOverrides{.where = "escape_demo.cpp:7"});
            std::string raw = "raw payload: [" + *payload + "]\n";
            esc_out->set(au::LocalizedString{raw + "to_json(): " + e.to_json()});
        };
        return b;
    };
    auto b_esc_plain = make_escape_btn("preset: plain ASCII", std::make_shared<std::string>("plain message"));
    auto b_esc_quotes =
        make_escape_btn("preset: quotes + backslash", std::make_shared<std::string>(R"(say "hello" and \\ backslash)"));
    auto b_esc_ctrl = make_escape_btn("preset: newline + tab", std::make_shared<std::string>("line1\nline2\tindented"));
    auto b_esc_unicode = make_escape_btn("preset: non-ASCII UTF-8",
                                         std::make_shared<std::string>("caf\xC3\xA9 \xE6\x95\xB0\xE6\x8D\xAE"));

    auto slug_out = std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"slug lookup: choose button"});
    auto make_slug_btn = [slug_out](const std::string &slug) -> std::shared_ptr<au::Button> {
        auto b = std::make_shared<au::Button>(au::ButtonProps().set_label("lookup " + slug));
        // NOLINTNEXTLINE(bugprone-exception-escape)
        b->on_click = [slug_out, slug]() -> void {
            const au::ErrorMeta *meta = au::find_error_by_slug(slug);
            if (meta == nullptr) {
                slug_out->set(
                    au::LocalizedString{"find_error_by_slug('" + slug + "') -> nullptr (unknown slug empty state)"});
            } else {
                slug_out->set(au::LocalizedString{
                    "find_error_by_slug('" + slug + "') -> ident=" + std::string{meta->ident} +
                    " domain=" + std::to_string(static_cast<int>(meta->domain)) +
                    " retryable=" + (meta->retryable ? "true" : "false") + " hint='" + std::string{meta->hint} + "'"});
            }
        };
        return b;
    };
    auto b_s1 = make_slug_btn("general-unknown");
    auto b_s2 = make_slug_btn("general-invalid-argument");
    auto b_s3 = make_slug_btn("layout-null-child");
    auto b_s4 = make_slug_btn("async-timeout");
    auto b_s5 = make_slug_btn("nav-depth-exceeded");
    auto b_s6 = make_slug_btn("no-such-slug-xyz");
    auto diag_out =
        std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"diagnostic explanation: press trigger"});
    auto b_diag2 = std::make_shared<au::Button>(au::ButtonProps().set_label("report context error + explain"));
    b_diag2->on_click = [diag_out]() -> void {
        au::Error e = au::make_error_raw(au::ErrorCode::GeneralInvalidArgument, "bad user argument",
                                         au::ErrorOverrides{.hint = "check field range", .where = "input_form.cpp:42"});
        au::Diagnostics::report(e);
        diag_out->set(au::LocalizedString{"reported error slug=" + std::string{e.code()} + "\n" +
                                          au::Diagnostics::explain_diagnostic(e.code())});
    };
    au::Node linkages_body = demo_group(
        {demo_prop_label("3 Combinations 1 - Error::to_json escaping: quotes/backslash/newlines/tabs are RFC 8259 "
                         "escaped so JSON structure stays valid"),
         au::Row{au::Node{b_esc_plain}, au::Node{b_esc_quotes}}, au::Row{au::Node{b_esc_ctrl}, au::Node{b_esc_unicode}},
         au::Text{au::TextProps().set_content(*esc_out)},
         demo_prop_label("3 Combinations 2 - find_error_by_slug binary search: 5 real slugs hit ErrorMeta; unknown "
                         "returns nullptr"),
         au::Row{au::Node{b_s1}, au::Node{b_s2}, au::Node{b_s3}},
         au::Row{au::Node{b_s4}, au::Node{b_s5}, au::Node{b_s6}}, au::Text{au::TextProps().set_content(*slug_out)},
         demo_prop_label("3 Combinations 3 - Diagnostics report + explain_diagnostic integrated formatted explanation"),
         au::Node{b_diag2}, au::Text{au::TextProps().set_content(*diag_out)}},
        6.0F);

    return run_sections_demo(std::move(default_body), std::move(props_body), std::move(linkages_body),
                             "Error / JSON · Aurora Demo", 760.0F, 760.0F, "error_json");
}
