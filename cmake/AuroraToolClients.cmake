# ============================================================
# AuroraToolClients.cmake — MCP / CLI / LSP / E2E 客户端工具（由 AuroraTools.cmake 在原有位置 include）
# ------------------------------------------------------------
# include() 不创建新作用域：父模块的变量、函数与目标在此直接可见；
# 本文件的内容按原顺序整段拆出，include 顺序即原定义顺序。
# ============================================================

# MCP Server：stdio JSON-RPC 2.0，供 AI Agent 直接调用。
aurora_add_tool(aurora_mcp tools/servers/aurora_mcp.cpp)

# wasm fetch 引擎真跑探针（§16 第 37 项的验收腿）：node ≥ 18 下真跑，相一以真实 fetch
# 打编排脚本起的本地 http 服务端（只绑 127.0.0.1、零出站），相二以脚本化替身覆盖受限形态。
# 落点说明：源文件住 tools/verify/（真机验收语义同族），但**不经 AuroraVerify.cmake 注册**——
# 那一族默认 OFF + EXCLUDE_FROM_ALL（真实桌面会话、非确定），本探针只绑回环、可在 CI 与默认
# wasm 构建里确定地跑，属 wasm 平台的验收腿本体，故随默认构建交付。node 编排脚本
# （wasm_fetch_node_drive.mjs）由 POST_BUILD 复制到产物旁。
if (EMSCRIPTEN AND AURORA_BACKEND_WASM)
    aurora_add_tool(aurora_verify_wasm_fetch tools/verify/wasm_fetch_live_probe.cpp)
    set_target_properties(aurora_verify_wasm_fetch PROPERTIES SUFFIX ".mjs")
    # MODULARIZE：编排脚本显式实例化并先起服务端（端口要经导出入口喂给探针）；INVOKE_RUN=0：
    # main 不自启（探针等编排脚本唤起）。
    target_link_options(aurora_verify_wasm_fetch PRIVATE
            -sMODULARIZE=1 -sEXPORT_NAME=auroraFetchProbe -sINVOKE_RUN=0 -sEXIT_RUNTIME=0)
    add_custom_command(TARGET aurora_verify_wasm_fetch POST_BUILD
            COMMAND "${CMAKE_COMMAND}" -E copy
                    "${AURORA_SOURCE_DIR}/tools/verify/wasm_fetch_node_drive.mjs"
                    "$<TARGET_FILE_DIR:aurora_verify_wasm_fetch>/wasm_fetch_node_drive.mjs"
            COMMENT "Copying wasm fetch probe node driver next to the module")
endif ()

# live_* 工具族的 loopback HTTP 传输经 aurora::net：socket 库需求由核心库
# `aurora` 的 PUBLIC ws2_32 传导（见顶层 CMakeLists），此处不再散挂；也刻意**不**依赖
# AURORA_BUILD_INSPECTOR_SERVER（应用侧是否起 InspectorServer 由应用自己 opt-in）。

# CLI 工具：组件发现 / 校验 / 离屏渲染 / 代码生成。
aurora_add_tool(aurora_cli tools/servers/aurora_cli.cpp)

# LSP 语言服务：stdio JSON-RPC 2.0，提供 completion/hover/diagnostics/codeAction。
aurora_add_tool(aurora_lsp tools/servers/aurora_lsp.cpp)

# 进程外 E2E 客户端 CLI：经本机 InspectorServer REST 驱动运行中的应用
# （查树 / 按 key-type-text 定位 / 注入输入含拖拽 / 抓帧 PNG）。
# 能力层 tools/include/e2e/inspector_driver.h 为 header-only——与 aurora_mcp 的 live_* 工具族
# 同款：只依赖裸 HTTP 客户端头（tools/servers/inspector_client.h），不依赖服务端实现
# （应用侧是否起 InspectorServer 由应用自己 opt-in）。
# EXCLUDE_FROM_ALL：按需构建（cmake --build build --target aurora_e2e_client），不进默认构建；
# Emscripten 下无 BSD socket 语义（与 utest_inspector_client 同口径），不定义。
if (NOT EMSCRIPTEN)
    aurora_add_tool(aurora_e2e_client tools/e2e/e2e_client.cpp)
    # 能力层 include "inspector_client.h"（tools/servers/，aurora_add_tool 未注入该路径）。
    target_include_directories(aurora_e2e_client PRIVATE "${AURORA_SOURCE_DIR}/tools/servers")
    # 传输层经 aurora::net，ws2_32 由核心库 PUBLIC 传导，不再散挂。
    set_target_properties(aurora_e2e_client PROPERTIES EXCLUDE_FROM_ALL ON)
endif ()

# 注：原 tools/ai_compat_test（AI 兼容性批量验证可执行）已移除 —— 其 fixture 管线
# （from_json → validate_ui → to_code）由 tests/integration/itest_ai_compat.cpp（75 起的多个 AURORA_TEST_CASE）完整覆盖，且后者
# 改为目录遍历后是前者的超集（另含纯内存用例）。保留两份属重复实现。
