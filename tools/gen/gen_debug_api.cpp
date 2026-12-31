// ============================================================================
// gen_debug_api — Aurora debug-capability API generator (reference implementation)
// ----------------------------------------------------------------------------
// Not built by CMake: the active generator is the configure-phase pure-CMake
// script cmake/aurora_gen_debug_api.cmake. This file is retained as the reference
// for the JSON section format and merge-only behavior (and for historical
// document cross-references). Do not edit generated aurora_api.json by hand.
// Reads codespec/debug_api.toml (single declaration source) and produces the
// "debug" section of aurora_api.json.
//
// Behavior: merge-only — reads all other sections of the existing aurora_api.json
//       (widgets / enums / error_codes / layout_rules / state_patterns / ...),
//       writes/overwrites only the "debug" section, then writes the file back.
//       This way, no matter what order this tool, gen_api_tools and the configure-phase
//       cmake/aurora_gen_error_codes.cmake script run in, they never wipe each other's sections.
//
// Truncation protection (mirroring the historical pitfall of the error-code generator):
//   - failure to open the existing aurora_api.json (missing file) → treat as first
//     generation, start from an empty object;
//   - failure to parse the existing file (suspected corruption / truncation) →
//     report the error and exit, **never write an empty object**, so as not to
//     overwrite good sections (widgets/enums/error_codes would be lost forever).
//
// Note: this tool is a build-time generator; it does not link the Aurora widget/backend layers and does not
//       depend on Aurora UI headers — it only uses the standard library and the aurora core/json headers.
// ============================================================================
#include <aurora/widget/props_io.h>

#include <fstream>
#include <iostream>
#include <string>
#include <vector>

#include "api_json_merge.h"
#include "toml_lines.h"

// Single source of truth for the version (AURORA_VERSION_STRING). This generator does not link aurora;
// it only borrows this macro-only header (introducing no link symbols); when the version macros are not
// injected it falls back to the built-in default in version.h, consistent with the current library version.
#include "aurora/core/version.h"

namespace {

using aurora::Json;  // aurora 自研 JSON 值类型（props_io.h 别名），类型名保持 Json 不变

// This tool is a build-time generator and does not link Aurora, so aurora's Logger is unavailable.
// All diagnostic output is funneled through err() (single definition, uniform prefix).
auto err(const std::string &msg) -> void { std::cerr << "[gen_debug_api] " << msg << "\n"; }

struct DebugEntry {
    std::string name;
    std::string since;
    std::string gated;
    std::string signature;
    std::string summary;
    std::string header;
};

// trim / parse_kv / unquote are provided by toml_lines.h (mirrored in cmake/aurora_gen_error_codes.cmake).

auto parse_toml(const std::string &path, std::vector<DebugEntry> &out) -> bool {
    std::ifstream in(path);
    if (!in) {
        err("cannot open input file: " + path);
        return false;
    }
    std::string line;
    DebugEntry *cur = nullptr;
    while (std::getline(in, line)) {
        const std::string t = trim(line);
        if (t.empty() || t.at(0) == '#') {
            continue;
        }
        if (t == "[[function]]") {
            out.emplace_back();
            cur = &out.back();
            continue;
        }
        if (!t.empty() && t.at(0) == '[') {  // top-level table, ignored
            cur = nullptr;
            continue;
        }
        std::string k;
        std::string v;
        if ((cur != nullptr) && parse_kv(t, k, v)) {
            if (k == "name") {
                cur->name = unquote(v);
            } else if (k == "since") {
                cur->since = unquote(v);
            } else if (k == "gated") {
                cur->gated = unquote(v);
            } else if (k == "signature") {
                cur->signature = unquote(v);
            } else if (k == "summary") {
                cur->summary = unquote(v);
            } else if (k == "header") {
                cur->header = unquote(v);
            }
        }
    }
    for (auto &e : out) {
        if (e.name.empty() || e.signature.empty()) {
            err("debug function entry missing name/signature");
            return false;
        }
        if (e.since.empty()) {
            e.since = AURORA_VERSION_STRING;
        }
        if (e.gated.empty()) {
            e.gated = "AURORA_ENABLE_DEBUG";
        }
    }
    return true;
}

auto gen_debug_json(const std::vector<DebugEntry> &entries) -> Json {
    Json arr = Json::array();
    for (const auto &x : entries) {
        Json o = Json::object();
        o.set("name", x.name);
        o.set("since", x.since);
        o.set("gated", x.gated);
        o.set("signature", x.signature);
        o.set("summary", x.summary);
        if (!x.header.empty()) {
            o.set("header", x.header);
        }
        arr.push_back(std::move(o));
    }
    return arr;
}

}  // namespace

// main 的错误经 err() 打印后以返回码体现，静态分析对上游 parse_toml / merge_api_json_section 偏保守；
// 入口函数允许库异常逃逸到 main（terminate 即失败路径），示例/CLI 不做 try/catch 包装
// NOLINTNEXTLINE(bugprone-exception-escape)
auto main(int argc, char **argv) -> int {
    // NOLINTBEGIN(*-pro-bounds-pointer-arithmetic)
    const std::string toml = (argc > 1) ? argv[1] : "codespec/debug_api.toml";
    const std::string api = (argc > 2) ? argv[2] : "aurora_api.json";
    // NOLINTEND(*-pro-bounds-pointer-arithmetic)

    std::vector<DebugEntry> entries;
    if (!parse_toml(toml, entries) || entries.empty()) {
        err("parse failed or empty");
        return 1;
    }

    // Read the existing file (merge-only); abort if corrupt to avoid truncating other sections.
    // Semantics are provided by api_json_merge.h.
    if (!aurora::tools::merge_api_json_section(api, "debug", gen_debug_json(entries), err)) {
        return 1;
    }

    err("generation complete: " + std::to_string(entries.size()) + " debug APIs (" + api + ")");
    return 0;
}