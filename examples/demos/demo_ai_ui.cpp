// AI UI generation & validation demo (non-control, three sections):
//   1 Default      - generate_ui(description) -> Result<Json> local rule-based keyword matcher;
//   validate_generate_ui(desc). 2 Options      - UiPromptOptions/build_ui_prompt projection (no network),
//   ui_prompt_for, ui_is_registered/ui_resolve_type,
//                    validate_ui_tree / validate_ui_tree_json (ValidationError{path,message,suggestion}),
//                    validate(Node), repair_ui_tree.
//   3 Combinations - 1) generate from mixed keywords -> validate -> dump tree; 2) malformed tree validation errors ->
//   repair_ui_tree;
//                    3) runtime validate(Node) on built widgets and ui_resolve_type alias resolution.
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "aurora/app/generate_ui.h"
#include "aurora/app/ui_prompt.h"
#include "aurora/app/validate.h"
#include "aurora/app/validate_ui.h"
#include "aurora/core/json.h"
#include "demo_common.h"

namespace {

auto mk_btn(const std::string &label, std::function<void()> fn) -> au::Node {
    auto b = std::make_shared<au::Button>(au::ButtonProps().set_label(label));
    b->on_click = std::move(fn);
    return au::Node{b};
}

auto jdump(const au::Json &j) -> std::string { return au::json::dump(j).value_or(""); }

}  // namespace

// NOLINTNEXTLINE(bugprone-exception-escape)
auto main() -> int {
    // 1 Default
    auto def_out = std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"ai_ui: press generate"});
    au::Node default_body = au::Column{
        GradientTitle{"AI UI"},
        au::Text{"1 Default - generate_ui(desc) is a local deterministic keyword->Widget-JSON mapper (no network/model "
                 "call); returns Result<Json> widget tree"},
        au::Row{
            mk_btn("generate_ui('button and text input')",
                   [def_out]() {
                       const auto r = au::generate_ui("button and text input");
                       def_out->set(au::LocalizedString{r.ok() ? "Ok: " + jdump(r.value()).substr(0, 700)
                                                               : "Err: " + std::string{r.error().code()}});
                   }),
            mk_btn("generate_ui('') empty -> error",
                   [def_out]() {
                       const auto r = au::generate_ui("");
                       def_out->set(au::LocalizedString{r.ok() ? "unexpected Ok"
                                                               : "Err code=" + std::string{r.error().code()} +
                                                                     " message=" + r.error().message});
                   }),
        },
        au::Text{au::TextProps().set_content(*def_out)},
        au::Text{"Output shape: top-level 'node' wrapping a Stack; children are matched registered widget types; "
                 "unmatched text falls back to a Text with leading '?' fragment."},
    };

    // 2 Options
    std::vector<au::Node> props;
    props.push_back(
        demo_prop_label("2 Options - app/generate_ui.h / app/ui_prompt.h / app/validate_ui.h / app/validate.h"));
    props.emplace_back(
        au::Text{"generate_ui(description)->Result<Json>; validate_generate_ui(desc)->bool quick check (non-empty, "
                 "tokenizes, let's test live)"});
    props.emplace_back(
        au::Text{"UiPromptOptions: include_children_policy=true, include_defaults=true, include_examples=false, "
                 "max_types=0(all); build_ui_prompt(types, opt)->markdown compact schema projection; library makes NO "
                 "network requests"});
    props.emplace_back(
        au::Text{"ui_prompt_for(description)->std::string convenience prompt for an external LLM; "
                 "GenerateUiFn=std::function<Json(const std::string& prompt, const vector<ValidationError>& errors)> "
                 "adapts caller-owned model"});
    props.emplace_back(
        au::Text{"ui_registered_types()->vector<string> / ui_is_registered(type)->bool / ui_resolve_type(name)->string "
                 "lowercase/alias resolution (label->Text, btn->Button, pic->ImageView, dropdown->Dropdown)"});
    props.emplace_back(
        au::Text{"validate_ui_tree(Json)->vector<ValidationError>{path,message,suggestion}; "
                 "validate_ui_tree_json(Json)->Json report; ValidationError::to_json omits empty suggestion"});
    props.emplace_back(
        au::Text{"validate(const Node&, max_depth=64)->Result<bool> runtime validation of instantiated widget tree "
                 "(child count / depth / misc)"});
    props.emplace_back(
        au::Text{"repair_ui_tree(Json)->Json deterministic machine repair; generate_ui_repair(desc, GenerateUiFn llm, "
                 "...)->UiRepairResult{ok,tree,history:UiRepairStep{attempt,generated,errors,machine_fixed},attempts_"
                 "used}; steps expose to_json()"});
    {
        au::UiPromptOptions o{};
        const std::string prompt = au::build_ui_prompt({"Button", "Text"}, o);
        const bool dup = au::validate_generate_ui("button and text input");
        const bool empty = au::validate_generate_ui("");
        const std::string resolved = au::detail::ui_resolve_type("btn");
        props.emplace_back(au::Text{
            "live: build_ui_prompt({Button,Text}) bytes=" + std::to_string(prompt.size()) +
            " registered_types=" + std::to_string(au::detail::ui_registered_types().size()) +
            " validate_generate_ui(nonempty)=" + std::string{dup ? "true" : "false"} +
            " validate_generate_ui(empty)=" + std::string{empty ? "true" : "false"} + " resolve_type('btn')='" +
            resolved + "' registered(btn)=" + std::string{au::detail::ui_is_registered("Button") ? "true" : "false"}});
        props.emplace_back(au::Text{"build_ui_prompt preview: " + prompt.substr(0, 420) + "..."});
    }
    auto props_body = demo_group(std::move(props), 4.0F);

    // 3 Combinations
    std::vector<au::Node> comb;
    auto comb_out = std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"ai_ui combinations: press"});
    comb.push_back(demo_prop_label("3 Combinations 1 - generate -> validate tree"));
    comb.emplace_back(au::Row{
        mk_btn("generate 'label with checkbox and slider and btn' + validate",
               [comb_out]() {
                   const auto r = au::generate_ui("label with checkbox and slider and btn");
                   if (!r.ok()) {
                       comb_out->set(au::LocalizedString{std::string{"Err "} + std::string{r.error().code()}});
                       return;
                   }
                   const auto errs = au::validate_ui_tree(r.value());
                   comb_out->set(au::LocalizedString{"validated errors=" + std::to_string(errs.size()) +
                                                     " tree=" + jdump(r.value()).substr(0, 560)});
               }),
        mk_btn("ui_prompt_for('login form') preview",
               [comb_out]() {
                   const std::string p = au::ui_prompt_for("login form");
                   comb_out->set(au::LocalizedString{"ui_prompt_for bytes=" + std::to_string(p.size()) +
                                                     " head=" + p.substr(0, 360)});
               }),
    });

    comb.push_back(demo_prop_label("3 Combinations 2 - malformed tree errors + deterministic repair_ui_tree"));
    comb.emplace_back(au::Row{
        mk_btn("validate invalid Json tree",
               [comb_out]() {
                   au::Json bad = au::Json::object();
                   bad.set("node", au::Json::object());
                   const auto errs = au::validate_ui_tree(bad);
                   std::string text = "errors=" + std::to_string(errs.size()) + ": ";
                   for (const auto &e : errs) {
                       text += e.path + " -> " + e.message + " (" + e.suggestion + "); ";
                   }
                   comb_out->set(au::LocalizedString{text.substr(0, 700)});
               }),
        mk_btn("repair_ui_tree(invalid)",
               [comb_out]() {
                   au::Json bad = au::Json::object();
                   bad.set("node", au::Json::object());
                   const au::Json fixed = au::repair_ui_tree(bad);
                   const auto errs = au::validate_ui_tree(fixed);
                   comb_out->set(au::LocalizedString{"after repair_ui_tree: errors=" + std::to_string(errs.size()) +
                                                     " tree=" + jdump(fixed).substr(0, 520)});
               }),
    });

    comb.push_back(demo_prop_label("3 Combinations 3 - runtime validate(Node) + alias resolution"));
    comb.emplace_back(au::Row{
        mk_btn("validate live Node tree",
               [comb_out]() {
                   auto root = std::make_shared<au::Column>(
                       au::Column{au::Text{"runtime tree"}, au::Button{au::ButtonProps().set_label("ok")}});
                   const auto r = au::validate(au::Node{root});
                   comb_out->set(au::LocalizedString{
                       "validate(Node) -> " + std::string{r.ok() ? "Ok" : "Err"} + " value=" +
                       (r.ok() ? std::string{r.value() ? "true" : "false"} : std::string{r.error().code()})});
               }),
        mk_btn("alias probe label/btn/pic/dropdown",
               [comb_out]() {
                   au::UiPromptOptions o{};
                   o.include_examples = false;
                   o.include_defaults = false;
                   o.include_children_policy = false;
                   o.max_types = 2;
                   const std::string p = au::build_ui_prompt({"Button", "TextInput"}, o);
                   comb_out->set(au::LocalizedString{"alias resolves: label->" + au::detail::ui_resolve_type("label") +
                                                     " btn->" + au::detail::ui_resolve_type("btn") + " pic->" +
                                                     au::detail::ui_resolve_type("pic") + " dropdown->" +
                                                     au::detail::ui_resolve_type("dropdown") +
                                                     "; compact prompt bytes=" + std::to_string(p.size())});
               }),
    });
    comb.emplace_back(au::Text{au::TextProps().set_content(*comb_out)});

    return run_sections_demo(std::move(default_body), std::move(props_body), demo_group(std::move(comb), 5.0F),
                             "AI UI · Aurora Demo", 1040.0F, 1120.0F, "ai_ui");
}
