// Serialization demo (expanded):
//   1 Default      - original diff trees (world -> aurora) and two required readouts preserved verbatim on top.
//   2 Options      - tree serialize -> JSON text + from_json rebuild preview; diff patch ops listing & apply_patch;
//                    WidgetRegistry read-only query + describe_component metadata; per-node
//                    serialize_props/deserialize_props.
//   3 Combinations - interactive round-trip preview and patch transform applied to a live JSON copy.
#include <memory>
#include <string>
#include <vector>

#include "demo_common.h"

namespace {

auto mk_btn(const std::string &label, std::function<void()> fn) -> au::Node {
    auto b = std::make_shared<au::Button>(au::ButtonProps().set_label(label));
    b->on_click = std::move(fn);
    return au::Node{b};
}

}  // namespace

// 入口函数允许库异常逃逸到 main（terminate 即失败路径），示例/CLI 不做
// try/catch 包装
// NOLINTNEXTLINE(bugprone-exception-escape)
auto main() -> int {
    au::serialization::register_core_widgets();

    au::Node a = au::Column{au::Text{au::LocalizedString{"hello"}}, au::Text{au::LocalizedString{"world"}}};
    au::Node b = au::Column{au::Text{au::LocalizedString{"hello"}}, au::Text{au::LocalizedString{"aurora"}}};

    au::Json ja = au::serialization::to_json(a.widget());
    const au::Json jb = au::serialization::to_json(b.widget());
    const auto d = au::serialization::diff(ja, jb);
    au::serialization::apply_patch(ja, d);

    au::Node default_body = au::Column{
        GradientTitle{"Serialization"},
        gap(12),
        au::Text{au::LocalizedString{"to_json → diff → apply_patch"}},
        au::Text{au::LocalizedString{"patch ops = " + std::to_string(d.size())}},
        au::Text{
            au::LocalizedString{"WidgetRegistry type count = " +
                                std::to_string(au::serialization::WidgetRegistry::instance().list_types().size())}},
    };

    // 2 Options
    auto out =
        std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"serialization options: press a button"});
    std::vector<au::Node> props;
    props.push_back(demo_prop_label("2 Options - serialization public API (widget/serialization.h, props_io.h)"));
    props.emplace_back(
        au::Text{"register_core_widgets() registers Text/Button/Column/Row; to_json(const Widget&) -> Json {type, "
                 "props, children recursive}; from_json(const Json&) -> Result<shared_ptr<Widget>> reconstructs tree "
                 "(unknown type / bad structure / depth limit -> Err)."});
    props.emplace_back(au::Row{
        mk_btn("1) to_json tree -> JSON text",
               [a, out]() {
                   const au::Json j = au::serialization::to_json(a.widget());
                   const std::string s = au::json::dump(j).value_or("");
                   out->set(au::LocalizedString{"to_json dump: " + s});
               }),
        mk_btn("from_json rebuild preview",
               // NOLINTNEXTLINE(bugprone-exception-escape)
               [jb, out]() {
                   const auto r = au::serialization::from_json(jb);
                   if (!r) {
                       out->set(au::LocalizedString{"from_json failed: " + r.error().message});
                       return;
                   }
                   out->set(au::LocalizedString{std::string{"from_json Ok -> rebuilt widget type="} +
                                                r.value()->type_name() +
                                                " (static rebuilt preview is in Combinations section below)"});
               }),
    });
    props.emplace_back(
        au::Text{"JSON text from tree serialization can be obtained via json::dump(to_json(w)) and fed back to "
                 "from_json (see Combinations rebuilt preview)."});
    props.emplace_back(au::Row{
        mk_btn("2) list diff patch ops + apply_patch",
               [a, b, out]() {
                   au::Json base = au::serialization::to_json(a.widget());
                   const au::Json target = au::serialization::to_json(b.widget());
                   const auto patch = au::serialization::diff(base, target);
                   std::string lines;
                   for (const auto &op : patch) {
                       if (!lines.empty()) {
                           lines += " | ";
                       }
                       lines += "op=" + op.op + " path=" + op.path;
                   }
                   au::serialization::apply_patch(base, patch);
                   const std::string base_after = au::json::dump(base).value_or("");
                   const std::string target_dump = au::json::dump(target).value_or("");
                   out->set(au::LocalizedString{"patch count=" + std::to_string(patch.size()) +
                                                " ops: " + (lines.empty() ? "(none)" : lines) +
                                                "; apply_patch result equals target=" +
                                                std::string{base_after == target_dump ? "true" : "false"}});
               }),
        mk_btn("3) WidgetRegistry read-only query + describe",
               [out]() {
                   const auto &reg = au::serialization::WidgetRegistry::instance();
                   const auto types = reg.list_types();
                   std::string names;
                   for (std::size_t i = 0; i < types.size() && i < 8; ++i) {
                       if (!names.empty()) {
                           names += ",";
                       }
                       names += types[i];
                   }
                   const au::Json schema = au::describe_component("Button");
                   const std::string schema_dump = au::json::dump(schema).value_or("");
                   const std::string preview =
                       schema_dump.substr(0, schema_dump.size() < 220 ? schema_dump.size() : 220);
                   out->set(au::LocalizedString{"WidgetRegistry list_types().size()=" + std::to_string(types.size()) +
                                                " first=[" + names +
                                                "]; describe_component('Button') preview=" + preview});
               }),
        mk_btn("4) serialize_props/deserialize_props single node",
               [out]() {
                   auto t = std::make_shared<au::Text>(au::LocalizedString{"props roundtrip"});
                   au::Json p = au::Json::object();
                   t->serialize_props(p);
                   auto t2 = std::make_shared<au::Text>();
                   t2->deserialize_props(p);
                   const std::string before = au::json::dump(au::serialization::to_json(*t)).value_or("");
                   const std::string after = au::json::dump(au::serialization::to_json(*t2)).value_or("");
                   out->set(au::LocalizedString{
                       "serialize_props keys dump=" + au::json::dump(p).value_or("") +
                       "; deserialize_props roundtrip equal=" + std::string{before == after ? "true" : "false"}});
               }),
    });
    props.emplace_back(au::Text{au::TextProps().set_content(*out)});
    props.emplace_back(
        au::Text{"to_yaml(const Widget&) also exists (output-only YAML text via yaml::to_yaml). JsonPatchOp subset: op "
                 "is replace/add/remove, path is JSON pointer."});

    // 3 Combinations
    std::vector<au::Node> comb;
    comb.push_back(demo_prop_label("3 Combinations - round-trip and patch workflow"));
    comb.emplace_back(au::Text{
        "Workflow: to_json -> JSON text -> from_json rebuild -> to_json again produces equivalent snapshot (compare "
        "dumps); diff->apply_patch transforms base into target; all operations are read-only on global registry."});
    comb.emplace_back(au::Row{
        mk_btn("round-trip Text/Column tree and compare dumps",
               [out]() {
                   au::Node original =
                       au::Column{au::Text{au::LocalizedString{"alpha"}}, au::Text{au::LocalizedString{"beta"}}};
                   const au::Json j1 = au::serialization::to_json(original.widget());
                   const auto r = au::serialization::from_json(j1);
                   if (!r) {
                       out->set(au::LocalizedString{"from_json failed: " + r.error().message});
                       return;
                   }
                   const au::Json j2 = au::serialization::to_json(*r.value());
                   const std::string s1 = au::json::dump(j1).value_or("");
                   const std::string s2 = au::json::dump(j2).value_or("");
                   out->set(au::LocalizedString{"round-trip equal=" + std::string{s1 == s2 ? "true" : "false"} +
                                                " json=" + s1});
               }),
        mk_btn("live preview of rebuilt tree (added below)",
               // NOLINTNEXTLINE(bugprone-exception-escape)
               [jb, out]() {
                   const auto r = au::serialization::from_json(jb);
                   out->set(au::LocalizedString{r ? "rebuilt snapshot type=" + std::string{r.value()->type_name()}
                                                  : "rebuilt failed: " + r.error().message});
               }),
    });
    {
        const auto r = au::serialization::from_json(jb);
        if (r) {
            comb.emplace_back(au::Text{"Static rebuilt preview from target JSON (world -> aurora):"});
            comb.emplace_back(r.value());
        }
    }

    return run_sections_demo(std::move(default_body), demo_group(std::move(props), 5.0F),
                             demo_group(std::move(comb), 6.0F), "Serialization · Aurora Demo", 520.0F, 420.0F,
                             "serialization");
}
