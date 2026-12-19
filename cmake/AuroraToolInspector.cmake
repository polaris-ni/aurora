# ============================================================
# AuroraToolInspector.cmake — Inspector HTTP 服务端静态库（由 AuroraTools.cmake 在原有位置 include）
# ------------------------------------------------------------
# include() 不创建新作用域：父模块的变量、函数与目标在此直接可见；
# 本文件的内容按原顺序整段拆出，include 顺序即原定义顺序。
# ============================================================

# Inspector 远程 HTTP 接口（可选，跨平台）：localhost-only HTTP 服务器，
# 暴露 REST 端点供外部 Inspector 工具访问 widget 树。
# inspector_server.cpp 编入独立静态库 aurora_inspector_server（不编入核心 aurora 库）——
# 隔离理由是「服务端实现不进核心」；socket 传输本身已由核心自带 aurora::net 提供（
# Windows 的 ws2_32 经 aurora PUBLIC 传导），POSIX 腿仍需 Threads::Threads 供 worker 线程。
aurora_option(AURORA_BUILD_INSPECTOR_SERVER "Build Inspector remote HTTP server"
        OFF REASON "build product: remote debug surface, enable explicitly")
if (AURORA_BUILD_INSPECTOR_SERVER)
    add_library(aurora_inspector_server STATIC
            src/aurora/inspector/inspector_server.cpp
    )
    if (WIN32)
        target_link_libraries(aurora_inspector_server PUBLIC aurora)
    else ()
        find_package(Threads REQUIRED)
        target_link_libraries(aurora_inspector_server PUBLIC aurora Threads::Threads)
    endif ()
    target_include_directories(aurora_inspector_server PUBLIC include)
    # feature 宏经单一入口注入：开关名 = 宏名（与 AURORA_BACKEND_* 同惯例），
    # 仅 inspector server 目标可见、随链接传播给 demo / 测试。
    aurora_define_feature(AURORA_BUILD_INSPECTOR_SERVER TARGET aurora_inspector_server)
    set_target_properties(aurora_inspector_server PROPERTIES CXX_STANDARD 20)
    # 项目统一告警（含 -Werror）：本目标此前无告警旗标（库目标过滤了该 TU），补接共享函数。
    aurora_compiler_library_warnings(aurora_inspector_server)
    aurora_log("Inspector HTTP server enabled (aurora_inspector_server static lib)")
endif ()
