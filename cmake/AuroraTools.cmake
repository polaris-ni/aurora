# ============================================================
# AuroraTools.cmake — 工具与基准可执行目标（tools/ 下，均 PRIVATE 链接 aurora）
# ------------------------------------------------------------
# aurora_add_tool(<name> <source> [注释见各调用处]) 统一样板：
# add_executable + link aurora + C++20 + 暴露 tools/include 共享头。
#
# 目录约定（重构后 tools/ 按职责分子目录，详见 AGENTS.md §2）：
#   gen/      构建期生成器（gen_debug_api / gen_i18n 不链接 aurora；错误码见 cmake/aurora_gen_error_codes.cmake）
#   servers/  常驻与命令行服务端（MCP / LSP / CLI）
#   bench/    性能基准（共享头 bench_common.h 与本目录同级）
#   check/    静态校验与门禁脚本（.py / .ps1）
#   verify/   真机验收探针（需真实桌面会话，由 cmake/AuroraVerify.cmake 条件定义，非本模块）
#   coverage/ 覆盖率聚合脚本
#   include/  跨工具共享 C++ 头（由本函数统一注入搜索路径）
#
# 目标定义按职责拆在同前缀子模块，按下方顺序 include，定义顺序与拆分前逐字一致：
#   AuroraToolGenerators.cmake — 构建期生成器与原生工具子配置
#   AuroraToolClients.cmake    — MCP / CLI / LSP / E2E 客户端
#   AuroraToolBenches.cmake    — 性能基准与本机时间门槛
#   AuroraToolInspector.cmake  — Inspector HTTP 服务端
#   AuroraToolDocs.cmake       — Doxygen 文档站
# ============================================================

function(aurora_add_tool _name _src)
    add_executable(${_name} ${_src})
    # 统一配置：链接 aurora + C++20 + 复用消费者 PCH + 告警标志（见 AuroraUtils.cmake）。
    aurora_setup_consumer_target(${_name})
    # 共享头搜索路径：tools/include 下的 10 个跨工具复用头
    #（api_json_merge.h / api_schema.h / code_style.h / command_listing.h / json_file.h /
    #  known_enums.h / lsp_document.h / lsp_features.h / lsp_schema.h / toml_lines.h），
    # 统一注入避免逐个目标手写。
    target_include_directories(${_name} PRIVATE "${AURORA_SOURCE_DIR}/tools/include")
endfunction()

# 自研 JSON 容器实现 + 其 UTF-8 / Error 依赖的独立静态库：供「不链接 aurora」的宿主生成器
# （gen_debug_api / gen_i18n）复用。含 core 层零外部依赖 TU（json + utf8 + result）与
# log / string_util：Debug 构建下头文件内联的 AURORA_ASSERT（format_message / Result::error）
# 会展开到 Logger，需要一并提供符号；与 aurora 库不会被同一目标同时链接，无符号重叠。
add_library(aurora_json STATIC
        src/aurora/core/json/value.cpp
        src/aurora/core/json/sax.cpp
        src/aurora/core/json/parse.cpp
        src/aurora/core/json/dump.cpp
        src/aurora/core/json/pointer.cpp
        src/aurora/core/result.cpp
        src/aurora/core/utf8.cpp
        src/aurora/core/log.cpp
        src/aurora/core/string_util.cpp)
target_include_directories(aurora_json PUBLIC ${AURORA_SOURCE_DIR}/include)
set_target_properties(aurora_json PROPERTIES CXX_STANDARD 20)
# 项目统一告警（含 -Werror）：本目标此前无告警旗标，补接共享函数与库目标同口径
# （其 TU 与 aurora 库内 core/json TU 同源同质，存量已随库目标清零）。
aurora_compiler_library_warnings(aurora_json)
# Unity 合并（AURORA_UNITY_BUILD=ON 时生效；插桩 / lint 构建下自动退化）：
# 6 个 JSON TU 各含 core 层重头，合并后伞头解析只付一次。
aurora_apply_unity(aurora_json)

include(AuroraToolGenerators)
include(AuroraToolClients)
include(AuroraToolBenches)
include(AuroraToolInspector)
include(AuroraToolDocs)
