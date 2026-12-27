// ============================================================================
// api_json_merge.h — aurora_api.json "section merge" primitive (merge-only)
// ----------------------------------------------------------------------------
// Depends only on the standard library and aurora core/json, zero Aurora widget dependencies.
// Used by the unbuilt reference generators (gen_debug_api / gen_error_codes); the active CMake
// scripts (cmake/aurora_gen_api_json_merge.cmake) mirror the same behavior:
// "read existing file → abort if corrupt (never truncate other sections) → write the target
// section → write the whole file back".
//
// Behavior contract (verbatim as before extraction):
//   - file missing → treat as first generation, start from an empty object (no other sections to protect);
//   - file parse failure (suspected corruption / truncation) → report an error and return false,
//     never write an empty object over other sections;
//   - parse result is not an object → report an error and return false;
//   - otherwise set doc[section] = value and write the whole document back with dump(indent=2).
//
// report is the caller's diagnostic funnel (e.g. each generator's err()); the error message prefix
// is decided by the caller.
// ============================================================================
#pragma once

#include <aurora/widget/props_io.h>

#include <fstream>
#include <sstream>
#include <string>

namespace aurora::tools {

inline auto merge_api_json_section(const std::string &path, const std::string &section, const Json &value,
                                   void (*report)(const std::string &)) -> bool {
    Json doc;
    {
        std::ifstream in(path);
        if (in) {
            std::ostringstream ss;
            ss << in.rdbuf();
            const auto parsed = json::parse(ss.str());
            if (!parsed) {
                report("failed to parse " + path + " (suspected corrupt); aborting to avoid truncating other sections");
                return false;
            }
            doc = parsed.value();
        } else {
            // file missing: first generation, start from an empty object (no other sections to protect).
            doc = Json::object();
        }
    }
    if (!doc.is_object()) {
        report(path + " is not an object; aborting to avoid truncation");
        return false;
    }
    doc.set(section, value);
    {
        const auto dumped = json::dump(doc, {.indent = 2});
        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        if (!out) {
            report("cannot write " + path);
            return false;
        }
        out << (dumped.ok() ? dumped.value() : std::string{}) << "\n";
        // ofstream 在析构/close 时才把缓冲刷盘；flush 失败（典型：磁盘满，gcov 构建产物
        // 极重）只能从 close 后的流状态看出——不查就会留下静默截断的半截文件，下游解析
        // 才炸出「unterminated string」，与真实根因隔着好几步。必须显式 close 并核对。
        out.close();
        if (out.fail()) {
            report("write failed for " + path + " (stream bad after close; disk full?)");
            return false;
        }
    }
    return true;
}

}  // namespace aurora::tools
