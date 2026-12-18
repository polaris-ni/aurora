# ============================================================
# Aurora — AI-first modern C++ GUI library
# ------------------------------------------------------------
# 本文件只做「工程声明 + 核心库目标 + 模块编排」；具体逻辑按职责拆分在 cmake/ 下：
#   cmake/AuroraThirdParty.cmake      — FreeType/HarfBuzz 源码构建
#   cmake/AuroraUtils.cmake           — 配置期日志（aurora_log/warn/error）+ 消费者目标统一配置
#   cmake/AuroraCompiler.cmake        — 编译器专用设置分发入口（跨家族 GCC 风格旗标 + 家族函数分发）
#   cmake/AuroraMSVC.cmake            — MSVC 专用前置设置（/utf-8 /bigobj、Debug 去 /RTC1）
#   cmake/AuroraMSVCTargets.cmake     — MSVC 专用目标设置（Debug /O2 + NDEBUG）
#   cmake/AuroraGNU.cmake             — GNU 家族（GCC / MinGW）前置设置
#   cmake/AuroraGNUTargets.cmake      — GNU 家族目标设置（MinGW mbig-obj / 静态 runtime）
#   cmake/AuroraLLVM.cmake            — LLVM/Clang 前置设置（ASan CRT + DLL 暂存、lld 链接器）
#   cmake/AuroraLLVMTargets.cmake     — LLVM/Clang 目标设置
#   cmake/AuroraEmscripten.cmake      — Emscripten 前置设置（-fexceptions、-pthread）
#   cmake/AuroraEmscriptenTargets.cmake — Emscripten 目标设置
#   cmake/AuroraPCH.cmake             — PCH 门控 + 库自身 PCH + 消费者复用入口（aurora_pch_reuse）
#   cmake/AuroraPCHTargets.cmake      — 消费者共享 PCH 锚点目标
#   cmake/AuroraBackends.cmake        — 后端剪裁开关（Headless/Win32/D3D11/GLFW/X11/Wayland/macOS/WASM）
#   cmake/AuroraUnity.cmake           — Unity（jumbo）构建开关（aurora_apply_unity；全量/冷构建加速，缺省 OFF）
#   cmake/AuroraTools.cmake           — 工具/基准可执行（gen_api_tools / gen_error_codes / gen_debug_api / gen_i18n / MCP / CLI / LSP / bench_* 等）
#   cmake/AuroraI18n.cmake            — i18n 词表生成下游助手（aurora_i18n_generate：JSON -> 生成头 + AUM1 bin）
#   cmake/AuroraVerify.cmake          — 真机验收探针（tools/verify/ 下，默认 OFF + EXCLUDE_FROM_ALL）
#   cmake/AuroraFuzz.cmake            — 覆盖引导模糊测试目标（tests/fuzz/ 下，默认 OFF + EXCLUDE_FROM_ALL，仅 Clang 独立构建）
#   cmake/AuroraTests.cmake           — CTest 注册式 runner（GLOB tests/*.cpp + tests/unit + tests/integration 链入单一 aurora_test_runner，AURORA_TEST() 自注册）
#   cmake/AuroraDemos.cmake           — 示例 demo 目标（examples/demos/ 下每组件一个可运行窗口；须在 AuroraTools 之后 include）
#   cmake/AuroraInstrumentation.cmake — 覆盖率/ASan 插桩（须在全部目标定义之后）
#   cmake/AuroraInstall.cmake         — 安装 + find_package(Aurora) 导出
#   cmake/AuroraLint.cmake            — clang-tidy 门禁（lint / lint-fix 聚合目标）
#   cmake/AuroraFormat.cmake          — clang-format 门禁（format / format-check 聚合目标）
# 其中 AuroraBackends / AuroraTools / AuroraTests / AuroraVerify 是编排入口：实现按职责
# 拆在同前缀子模块中，由编排模块按原顺序 include（子模块清单见各编排文件头注）。
# 全部 CMake 开关/宏/环境变量统一列于 codespec/BUILD_OPTIONS.md（唯一权威来源）。
# 注意：include() 不创建新作用域，各模块内 option/目标定义与写在本文件时完全等价。
# ============================================================
cmake_minimum_required(VERSION 3.20)

# CMP0219（CMake 4.4 起）：宏参数中的反斜杠保持不变。未设置时按旧行为把反斜杠当转义
# 序列，路径日志（如 clang ASan DLL 暂存打印的 clang_rt.asan_dynamic-*.dll 全路径）在
# aurora_log 宏内展开 `${ARGV<n>}` 时触发 "Invalid character escape '\D'" 硬错误。
# 策略按调用点生效，故须在全部 include 之前钉死；旧版本 CMake 无该策略时跳过。
if (POLICY CMP0219)
    cmake_policy(SET CMP0219 NEW)
endif ()

project(aurora
        VERSION 1.0.0
        DESCRIPTION "AI-first modern C++ cross-platform GUI library"
        LANGUAGES CXX C)

# 预发布后缀（semver pre-release）。project(VERSION) 仅接受纯数字，故 alpha 标识
# 单独存放：完整版本串 = ${PROJECT_VERSION}-${AURORA_VERSION_SUFFIX}（如 1.0.0-alpha.1），
# 由 include/aurora/core/version.h 经 AURORA_VERSION_STRING 暴露给程序。
# 带 FORCE：版本号以仓库声明为单一事实来源，既有 build 目录重新 configure 即同步升级；
# 如需临时覆盖可改仓库源（发布 stable 时置空串）。
set(AURORA_VERSION_SUFFIX "alpha.11" CACHE STRING
        "Pre-release suffix appended after PROJECT_VERSION (empty for stable releases)" FORCE)

# 本仓源码树根（子项目安全版 CMAKE_SOURCE_DIR）：下游经 add_subdirectory 消费本仓时，
# CMAKE_SOURCE_DIR 指向**下游**根，本仓若用它拼自身路径（codespec/errors.toml、
# include/aurora/core/error_codes.gen.h、tools/check 等）会全部指错，且生成的 custom command
# 落不到任何规则上（实测：Borealis 侧 ninja 报 error_codes.gen.h missing and no known rule）。
# 故本仓一切「指向自身源码树」的路径一律经 AURORA_SOURCE_DIR 表达。
# 用 CACHE INTERNAL：本仓定义的函数（如 aurora_run_*）在下游作用域被调用时仍可取到该值。
set(AURORA_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}" CACHE INTERNAL
        "Aurora source tree root; use instead of CMAKE_SOURCE_DIR so add_subdirectory consumers work")

# ---- 配置期日志与公共辅助（aurora_log/warn/error 定义于该模块，须先于其它模块 include）----
# 模块搜索路径随之前移：下方 ASan 分支即开始调用 aurora_log/warn。
list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")
include(AuroraUtils)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# ---- 编译器专用设置（前置）：家族模块 + 统一分发入口 ----
# 须在 add_library(aurora) 与三方 add_subdirectory 之前 include：全局标志 / 链接选项 /
# 目录属性必须在目标取 CMAKE_*_FLAGS 快照之前落定。目标创建后的设置见下方后置 include 组。
include(AuroraMSVC)
include(AuroraGNU)
include(AuroraLLVM)
include(AuroraEmscripten)
include(AuroraCompiler)

# 导出 compile_commands.json 供 clangd / IDE 索引（不影响构建结果）。
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# 依赖扫描：Makefiles 生成器下启用编译器级依赖分析，依赖变更判定更准、减少误重编。
if (CMAKE_GENERATOR MATCHES "Makefiles")
    set(CMAKE_DEPENDS_USE_COMPILER ON)
endif ()

if (NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release)
endif ()

# 生成器建议：Makefiles 默认非并行，推荐 Ninja 以最大化编译吞吐（见 CMakePresets.json）。
if (CMAKE_GENERATOR MATCHES "Makefiles")
    find_program(AURORA_NINJA_HINT NAMES ninja ninja-build)
    if (AURORA_NINJA_HINT)
        aurora_log("Tip: Ninja available — use `-G Ninja` or `cmake --preset ninja` for parallel builds")
    endif ()
endif ()

# macOS 后端开关：默认值须在此声明，不能等到 cmake/AuroraBackends.cmake——本文件在
# `add_library(aurora)` 之前 include 的模块只有这几个，后端模块在其后；开关的取值同时决定
# 下方 OBJCXX 语言是否要前置，故两者同处。口径与 AURORA_BACKEND_WIN32 及四枚
# AURORA_ENABLE_AUDIO_* 一致：自己平台的原生后端默认开，其余平台默认关。
if (APPLE)
    set(_aurora_macos_default ON)
    set(_aurora_macos_reason "platform: APPLE")
else ()
    set(_aurora_macos_default OFF)
    set(_aurora_macos_reason "platform: not APPLE")
endif ()
aurora_option(AURORA_BACKEND_MACOS "Enable macOS (Cocoa/AppKit) backend (Apple only)"
        ${_aurora_macos_default} REASON "${_aurora_macos_reason}")
unset(_aurora_macos_default)
unset(_aurora_macos_reason)

# macOS 后端语言前置：macos_surface.cpp 被标记为 OBJCXX（见 cmake/AuroraBackends.cmake），
# OBJCXX 语言规则必须在 aurora 目标定义（下方 add_library）之前启用；否则 Ninja 生成器
# 在 generate 阶段取不到 CMAKE_OBJCXX_COMPILE_OBJECT / ARCHIVE_* 规则（macOS CI 实测报错）。
# enable_language 只在此处单一调用；AuroraBackends 仅保留平台守卫。
if (APPLE AND AURORA_BACKEND_MACOS)
    enable_language(OBJCXX)
endif ()

# ---- ccache 编译缓存（加速重复编译）----
include(AuroraCcache)

# ---- Unity（jumbo）构建开关（定义 aurora_apply_unity；缺省 OFF）----
# 须在首个目标定义与 aurora_setup_consumer_target 调用之前：函数体在调用期
# 求值，但插桩 / clang-tidy 门控读 -D cache 项，早 include 早生效。
include(AuroraUnity)

# ---- 三方字体依赖（FreeType + HarfBuzz 源码构建）----
include(AuroraThirdParty)

# NOMINMAX：抑制 <windows.h> 的 min/max 宏，保证 std::min/std::max 在 Windows 上可用
# （preferences.cpp 等直接 include <windows.h> 并使用 std::max；第三方库同样需要，故保持全局定义）。
add_compile_definitions(NOMINMAX)

# ---- Library target (static) ----
file(GLOB_RECURSE AURORA_SOURCES CONFIGURE_DEPENDS
        "${CMAKE_CURRENT_SOURCE_DIR}/src/aurora/*.cpp")

# inspector_server.cpp 编入独立静态库 aurora_inspector_server（仅 AURORA_BUILD_INSPECTOR_SERVER=ON 时构建），
# 不编入核心 aurora 库——隔离的是 HTTP 服务端实现；socket 传输层 aurora::net 属核心公共能力。
list(FILTER AURORA_SOURCES EXCLUDE REGEX "inspector_server\.cpp$")

add_library(aurora STATIC ${AURORA_SOURCES})

# ---- 编译器专用设置（后置）：目标创建后 include，供上方分发函数在目标级注入旗标 ----
include(AuroraMSVCTargets)
include(AuroraGNUTargets)
include(AuroraLLVMTargets)
include(AuroraEmscriptenTargets)
# Unity 合并（AURORA_UNITY_BUILD=ON 时）：库 TU 数量仅次于测试 runner，
# 是冷构建 CPU 时间的第二大头；插桩 / lint 构建下自动退化为不合并。
aurora_apply_unity(aurora)
# ODR 冲突源排除（仅 unity 开启时生效）：net 模块多文件在匿名命名空间重名
# （protocol_error / trim_ows / decimal / to_lower_ascii / ascii_lower 等），
# 且 detail 命名空间按文件重组；perf/profiler.cpp 与 perf_session.cpp 重名
# same_zone_name。这些文件独立编译（与关闭 unity 时逐字节相同），其余库 TU
# 照常合并。判定方法：全库单 TU 探针编译（test_temp/unity_probe_lib*.cpp）。
if (AURORA_UNITY_BUILD)
    aurora_unity_exclude("${CMAKE_CURRENT_SOURCE_DIR}/src/aurora/net/*.cpp"
            "${CMAKE_CURRENT_SOURCE_DIR}/src/aurora/perf/profiler.cpp"
            # 监控门面的进程级状态落在匿名命名空间（State / state() / Scope 等），
            # 与同域其他 TU 合并时存在 ODR 重名风险，独立编译与关闭 unity 时逐字节相同。
            "${CMAKE_CURRENT_SOURCE_DIR}/src/aurora/perf/frame_monitor.cpp"
            # 存储后端：fs_backend.cpp 与 sqlite_backend.cpp 各自在匿名命名空间定义
            # mtime_to_ms() / ms_to_mtime()，合并进同一 unity TU 即 C2084「已有主体」
            # （MSVC 实测）。此前两文件落在不同批次纯属分组运气，按「不依赖 batch 边界」
            # 原则整对排除；独立编译与关闭 unity 时逐字节相同。
            "${CMAKE_CURRENT_SOURCE_DIR}/src/aurora/storage/fs_backend.cpp"
            "${CMAKE_CURRENT_SOURCE_DIR}/src/aurora/storage/sqlite_backend.cpp"
            # 成对实现文件在各自匿名命名空间定义同名符号，合并进同一 unity TU
            # 即 ODR 冲突（重名来源见下，独立编译与关闭 unity 时逐字节相同）：
            #  - app：os_hotkey.cpp / clipboard.cpp 的 test_backend() + TestBackend*
            #  - gpu RHI：gpu_gl_rhi.cpp / wgpu_rhi.cpp 的 Vertex / VSOut /
            #    sample_gradient_lut / hex_u32 / AURORA_MSAA_* 等（两个 RHI 各自实现）
            #  - d3d11：d3d11_surface.cpp 的 VSOut 与 wgpu_rhi.cpp 冲突
            #  - webview：engine_webkitgtk.cpp / engine_webview2.cpp 的 PendingEval /
            #    PendingCapture；engine_null.cpp 的 NullEngine 与 net/engine.cpp 冲突
            "${CMAKE_CURRENT_SOURCE_DIR}/src/aurora/app/os_hotkey.cpp"
            "${CMAKE_CURRENT_SOURCE_DIR}/src/aurora/app/clipboard.cpp"
            "${CMAKE_CURRENT_SOURCE_DIR}/src/aurora/render/gpu/gpu_gl_rhi.cpp"
            "${CMAKE_CURRENT_SOURCE_DIR}/src/aurora/render/gpu/wgpu_rhi.cpp"
            "${CMAKE_CURRENT_SOURCE_DIR}/src/aurora/window/d3d11_surface.cpp"
            "${CMAKE_CURRENT_SOURCE_DIR}/src/aurora/webview/engine_webkitgtk.cpp"
            "${CMAKE_CURRENT_SOURCE_DIR}/src/aurora/webview/engine_webview2.cpp"
            "${CMAKE_CURRENT_SOURCE_DIR}/src/aurora/webview/engine_null.cpp"
            # Windows 面特有的两类冲突（本机 unity 冷构建实测，见 BUILD_OPTIONS.md §4.8）：
            #  - window/detail/win32_recent_documents.cpp 的 detail::{anonymous}::BridgeState
            #    与同域 TU 重名（GCC redefinition of struct）；
            #  - media/audio_wasapi.cpp 在 unity 合并下触发 -Werror=subobject-linkage
            #    （外部链接类的成员指向匿名命名空间类型）。
            # 整文件独立编译，与关闭 unity 时逐字节相同。
            "${CMAKE_CURRENT_SOURCE_DIR}/src/aurora/window/detail/win32_recent_documents.cpp"
            "${CMAKE_CURRENT_SOURCE_DIR}/src/aurora/media/audio_wasapi.cpp"
            # macOS 平台文件整组排除（CI macos unified 的 unity_0_mm.mm 实测）：
            # app 侧 clipboard / notification / tray / shell_integration / file_dialog 在各自
            # 匿名命名空间定义同签名 helper（ns_string / to_utf8），合并进同一 ObjC++ 批次
            # 即 redefinition。按「不依赖 batch 边界运气」原则整组排除（含 window / event
            # 侧平台文件——helper 惯用名高度重复，与其逐对清点不如平台目录整组独立编译；
            # 该组占库 TU 比例极小，收益损失可忽略）。
            "${CMAKE_CURRENT_SOURCE_DIR}/src/aurora/app/detail/macos_*.cpp"
            "${CMAKE_CURRENT_SOURCE_DIR}/src/aurora/app/file_dialog_macos.cpp"
            "${CMAKE_CURRENT_SOURCE_DIR}/src/aurora/event/detail/macos_*.cpp"
            "${CMAKE_CURRENT_SOURCE_DIR}/src/aurora/window/detail/macos_*.cpp"
            "${CMAKE_CURRENT_SOURCE_DIR}/src/aurora/window/macos_*.cpp"
            # Windows SDK 版本旋钮文件（#ifndef _WIN32_IE / NTDDI_VERSION 守卫）：这些 TU
            # 必须在「windows.h 未被包含、SDK 宏未定型」的干净环境先行编译，声明可见性
            # （如 SHCreateItemFromParsingName 由 _WIN32_IE >= 0x0700 门控）依赖自身旋钮
            # 生效——unity 批次内前面的 TU 已包含 windows.h 时 #ifndef 失效、声明不可见
            # （CI linux-gcc-release 的 MinGW SDK 同样门控，批次重组后实测）。include guard
            # 已锁死声明，事后抬宏无效，整文件独立编译是唯一稳解（本机 unity 冷构建批次
            # 重组后暴露，见 BUILD_OPTIONS.md §4.8）。
            "${CMAKE_CURRENT_SOURCE_DIR}/src/aurora/app/detail/platform_shell_win32.cpp"
            "${CMAKE_CURRENT_SOURCE_DIR}/src/aurora/app/detail/win32_shell_integration.cpp"
            "${CMAKE_CURRENT_SOURCE_DIR}/src/aurora/app/file_dialog_win32.cpp"
            "${CMAKE_CURRENT_SOURCE_DIR}/src/aurora/app/notification.cpp"
            "${CMAKE_CURRENT_SOURCE_DIR}/src/aurora/app/system_tray.cpp"
            "${CMAKE_CURRENT_SOURCE_DIR}/src/aurora/net/tls_schannel.cpp")
endif ()
# 版本常量注入：project(VERSION) + AURORA_VERSION_SUFFIX → version.h 的
# AURORA_VERSION_* / AURORA_VERSION_STRING（PUBLIC：消费者与测试同源取值）。
set(AURORA_VERSION_HAS_SUFFIX 0)
if (NOT AURORA_VERSION_SUFFIX STREQUAL "")
    set(AURORA_VERSION_HAS_SUFFIX 1)
endif ()
target_compile_definitions(aurora PUBLIC
        AURORA_VERSION_MAJOR=${PROJECT_VERSION_MAJOR}
        AURORA_VERSION_MINOR=${PROJECT_VERSION_MINOR}
        AURORA_VERSION_PATCH=${PROJECT_VERSION_PATCH}
        "AURORA_VERSION_SUFFIX_STR=\"${AURORA_VERSION_SUFFIX}\""
        AURORA_HAS_VERSION_SUFFIX=${AURORA_VERSION_HAS_SUFFIX})
target_include_directories(aurora
        PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}/include"
        PRIVATE
        # vendored 三方仅库实现可见（stb_image.h 等散装单头），不暴露给消费者。
        "${CMAKE_CURRENT_SOURCE_DIR}/third_party"
        # 仅库实现可见的内部共享头（swizzle/keysym 等），不暴露给消费者。
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_compile_features(aurora PUBLIC cxx_std_20)
aurora_compiler_library_warnings(aurora)

# FreeType：PUBLIC 链接使任意消费者（demo/测试/工具）静态链入，无需自行配置。
target_link_libraries(aurora PUBLIC freetype harfbuzz)
# aurora::net：核心公共 socket 层的 Windows 传输库，PUBLIC 传导给全部消费者
# （demo/测试/工具/inspector_server），散挂点已在 cmake/AuroraTools.cmake / AuroraTests.cmake 收敛删除。
# advapi32：注册表读取（os_color_scheme 的 Win32 分支，见 window/platform.h 与
# src/aurora/window/win32_platform.cpp）——公共头内联函数在任何 Windows 构建里都可能
# 引用该符号，故挂在顶层而非后端块内（后端块只在 AURORA_BACKEND_WIN32=ON 时生效）。
# winhttp：系统代理采集腿（src/aurora/net/system_proxy.cpp 的 Win32 分支）读用户级 IE 代理设置。
# bcrypt：系统熵源（src/aurora/net/random.cpp 的 Windows 腿，`BCryptGenRandom`）。它与 TLS 无关，
# 故挂在顶层而非 cmake/AuroraNetTls.cmake 的 provider 块内——那一条只在 Schannel 开着时才链，
# 而随机面是 WebSocket 掩码、multipart 边界与链路标识的共同底座，不能跟着一条可选的 TLS 配置走。
# iphlpapi：链路态 Windows 采集腿（src/aurora/net/socket.cpp 的 `probe_default_route_win32` 查
# 路由表 / 接口表 `GetIpForwardTable2` / `GetIfTable2` / `FreeMibTable`），与后端无关、恒编译。
if (WIN32)
    target_link_libraries(aurora PUBLIC ws2_32 advapi32 bcrypt winhttp iphlpapi)
endif ()
# SystemConfiguration / CoreFoundation：同一采集腿的 macOS 分支读动态存储里的系统代理，
# 与后端无关（AURORA_BACKEND_MACOS 关闭时该腿照样编译），故挂在顶层。
# Security：存储静态加密的 Keychain 密钥库腿（src/aurora/storage/detail/crypto_platform.cpp）
# 与 TLS 系统栈都会引用，与后端无关，故同样挂在顶层（CommonCrypto 属 libSystem，无需额外链接）。
if (APPLE)
    target_link_libraries(aurora PUBLIC "-framework Security" "-framework SystemConfiguration"
            "-framework CoreFoundation")
endif ()

# ---- 图片编解码器外部库（libjpeg-turbo / libwebp / wuffs）----
# ⚠️ 必须在 add_library(aurora ...) 之后 include：本模块内部以 target_link_libraries(aurora ...)
# 把各 codec 的 OBJECT 库链入 aurora，若 aurora 目标尚未创建会报 "not built by this project"。
# feature 宏单一入口（aurora_define_feature）须先于首个调用点加载。
include(AuroraFeatures)
# 图片编解码开关先于压缩能力声明：wuffs OBJECT 库现由 AuroraCompression 恒创建，不再依赖
# PNG 开关的取值；保持此次序只为让开关表的输出顺序稳定（图片开关的默认值按依赖探测给出，
# 未指定时由本模块写入 cache）。AuroraImageCodecs 自身不引用 aurora_wuffs（PNG 块只注入能力宏）。
include(AuroraImageCodecs)
include(AuroraCompression)

# ---- PCH 门控决策 + 库自身 PCH（消费者锚点目标见 AuroraPCHTargets）----
include(AuroraPCH)

aurora_compiler_secure_crt_warnings(aurora)

aurora_compiler_debug_optimize()

# ---- 后端剪裁开关 + 优化宏（作用于上方 aurora 目标） ----
include(AuroraBackends)

# ---- TLS 后端装配（系统栈 / provider 探测）----
# 必须在 include(AuroraFeatures) 之后：本模块经 aurora_define_feature 注入后端宏，
# 且对 aurora 目标做 target_link_libraries。
include(AuroraNetTls)

# ---- 光栅内核 SIMD 双实现开关 ----
include(AuroraSimd)

# ---- 消费者共享 PCH 锚点目标（demo/测试/工具用；须早于消费者目标）----
include(AuroraPCHTargets)

# ---- 消费者目标统一配置辅助（aurora_setup_consumer_target）随 AuroraUtils 在文件前部 include ----

# ---- 工具/基准 + 测试 ----
include(AuroraTools)
# ---- 资产管理 CLI 与构建下游助手（AuroraAssets.cmake 定义 aurora_assets 目标）----
include(AuroraAssets)
include(AuroraTests)
# ---- i18n 词表生成下游助手（须在 AuroraTools 之后：AURORA_GEN_I18N_EXE 由该模块按工具链落定）----
include(AuroraI18n)

# ---- 真机验收探针（tools/verify/，默认 OFF + EXCLUDE_FROM_ALL；须在后端开关之后 include）----
include(AuroraVerify)

# ---- 模糊测试目标（tests/fuzz/，默认 OFF + EXCLUDE_FROM_ALL；须在插桩模块之前 include）----
include(AuroraFuzz)

# ---- 示例 demo（examples/demos/ 下每组件一个可运行窗口；独立模块，须在 AuroraTools 之后 include）----
include(AuroraDemos)

# ---- 插桩（覆盖率 / ASan；须在全部目标定义之后，对所有目标统一注入）----
include(AuroraInstrumentation)

# ---- 安装 + find_package(Aurora) 导出（须在后端开关之后，导出宏取最终取值）----
include(AuroraInstall)

# ---- Clang-Tidy 门禁（按需 lint / lint-fix 聚合目标；须在全部目标定义之后 include）----
include(AuroraLint)

# ---- clang-format 门禁（按需 format / format-check 聚合目标；与目标定义无关，放最后亦可）----
include(AuroraFormat)

# ---- 全量编译开关表（每枚开关的取值 / 来源 / 原因；开与关都打印）----
aurora_option_summary()
