# ============================================================
# AuroraBackendPlatforms.cmake — X11 / Wayland / macOS / WASM 后端装配（由 AuroraBackends.cmake 在原有位置 include）
# ------------------------------------------------------------
# include() 不创建新作用域：父模块的变量、函数与目标在此直接可见；
# 本文件的内容按原顺序整段拆出，include 顺序即原定义顺序。
# ============================================================

# ---- X11 / Wayland / macOS / WASM ----
# X11/Wayland 用于 Linux 桌面、macOS 用于 Apple、WASM 用于 Emscripten 工具链。
# macOS 例外按「自己平台的原生后端默认开」取（与上方 AURORA_BACKEND_WIN32 同构、与四枚
# AURORA_ENABLE_AUDIO_* 同族）：Apple 上关掉它会落进一台构建不过的机器，理由与拒绝口径见
# 下方 macOS 块前的注释。其开关默认值不在这里声明——见下方 `AURORA_BACKEND_WASM` 上方的说明。
#
# X11 / Wayland 的默认值由**依赖探测**给出：本平台是非 Apple 的 Unix，且构建所需的开发包
# 齐备（X11 侧要 libX11 + XFIXES；Wayland 侧要 wayland-client / wayland-cursor / xkbcommon
# + wayland-scanner + xdg-shell XML）。探测一律 QUIET 且用独立前缀，不污染开关打开后那次
# REQUIRED 装配；显式 -D 仍优先，且开关打开而依赖缺失照样 configure 期硬失败。
set(_aurora_x11_default OFF)
set(_aurora_x11_reason "platform: not a non-Apple Unix host")
if (EMSCRIPTEN)
    # Emscripten 目标下桌面窗口后端不适用：X11 探测（libX11 / XFIXES）在本机装了开发包时
    # 会产生假阳性，默认值直接判 OFF（显式 ON 仍按既有口径 configure 期硬失败）。
    set(_aurora_x11_reason "platform: EMSCRIPTEN (X11 not applicable)")
elseif (UNIX AND NOT APPLE)
    set(_aurora_x11_reason "libX11 or XFIXES not found (find_package(X11))")
    find_package(X11 QUIET)
    if (X11_FOUND AND X11_Xfixes_FOUND)
        set(_aurora_x11_default ON)
        set(_aurora_x11_reason "libX11 + XFIXES found")
    endif ()
endif ()
aurora_option(AURORA_BACKEND_X11 "Enable X11 (Xlib) backend for Linux desktop (requires libX11)"
        ${_aurora_x11_default} REASON "${_aurora_x11_reason}")
unset(_aurora_x11_default)
unset(_aurora_x11_reason)

set(_aurora_wayland_default OFF)
set(_aurora_wayland_reason "platform: not a non-Apple Unix host")
if (EMSCRIPTEN)
    # Emscripten 目标下桌面窗口后端不适用：wayland 探测（pkg-config 三件套 + scanner）在
    # 宿主装了 Wayland 开发包时会产生假阳性，默认值直接判 OFF。
    set(_aurora_wayland_reason "platform: EMSCRIPTEN (Wayland not applicable)")
elseif (UNIX AND NOT APPLE)
    set(_aurora_wayland_reason "pkg-config not found")
    find_package(PkgConfig QUIET)
    if (PKG_CONFIG_FOUND)
        set(_aurora_wayland_reason "wayland-client / wayland-cursor / xkbcommon not all found")
        pkg_check_modules(_AURORA_PROBE_WL_CLIENT QUIET wayland-client)
        pkg_check_modules(_AURORA_PROBE_WL_CURSOR QUIET wayland-cursor)
        pkg_check_modules(_AURORA_PROBE_WL_XKB QUIET xkbcommon)
        if (_AURORA_PROBE_WL_CLIENT_FOUND AND _AURORA_PROBE_WL_CURSOR_FOUND AND _AURORA_PROBE_WL_XKB_FOUND)
            set(_aurora_wayland_reason "wayland libs found but wayland-scanner or xdg-shell.xml missing")
            pkg_get_variable(_aurora_probe_wl_proto_dir wayland-protocols pkgdatadir)
            aurora_probe_program(_aurora_probe_wl_scanner wayland-scanner)
            if (_aurora_probe_wl_scanner AND _aurora_probe_wl_proto_dir
                    AND EXISTS "${_aurora_probe_wl_proto_dir}/stable/xdg-shell/xdg-shell.xml")
                set(_aurora_wayland_default ON)
                set(_aurora_wayland_reason "wayland-client + wayland-cursor + xkbcommon + wayland-scanner + xdg-shell XML found")
            endif ()
            unset(_aurora_probe_wl_proto_dir)
            unset(_aurora_probe_wl_scanner)
        endif ()
    endif ()
endif ()
aurora_option(AURORA_BACKEND_WAYLAND
        "Enable native Wayland backend for Linux desktop (requires wayland-client + wayland-cursor + xkbcommon)"
        ${_aurora_wayland_default} REASON "${_aurora_wayland_reason}")
unset(_aurora_wayland_default)
unset(_aurora_wayland_reason)

# `AURORA_BACKEND_MACOS` 的开关声明与 `enable_language(OBJCXX)` 的判定同处、且早于本模块
# （见顶层 CMakeLists.txt）：本模块在 `add_library(aurora)` 之后才被 include，在这里才给
# 默认值会让不带 `-D` 的裸 configure 取不到 OBJCXX 语言规则，generate 阶段报
# 「The language OBJCXX was requested for compilation but was not enabled」（本机实测）。
if (EMSCRIPTEN)
    set(_aurora_wasm_default ON)
    set(_aurora_wasm_reason "platform: EMSCRIPTEN")
else ()
    set(_aurora_wasm_default OFF)
    set(_aurora_wasm_reason "platform: not EMSCRIPTEN")
endif ()
aurora_option(AURORA_BACKEND_WASM "Enable WebAssembly (Emscripten) backend (Emscripten toolchain only)"
        ${_aurora_wasm_default} REASON "${_aurora_wasm_reason}")
unset(_aurora_wasm_default)
unset(_aurora_wasm_reason)

if (AURORA_BACKEND_X11)
    if (NOT (UNIX AND NOT APPLE))
        aurora_error("AURORA_BACKEND_X11 is only supported on Linux/Unix (non-Apple) platforms;"
                " cannot enable on the current platform. Disable with -DAURORA_BACKEND_X11=OFF.")
    endif ()
    find_package(X11 REQUIRED)
    # 剪贴板桥（`detail/x11_clipboard.cpp`）用 XFIXES 监听选择区归属变更；`X11_LIBRARIES`
    # 不含它，须单独链接。头文件是无条件包含的，故这里同步要求找到——装 X11 后端的镜像
    # 须带 libXfixes 开发包（§3.2 依赖表）。
    if (NOT X11_Xfixes_FOUND)
        aurora_error("AURORA_BACKEND_X11 requires XFIXES (libXfixes-dev / libXfixes-devel);"
                " FindX11 could not locate it.")
    endif ()
    aurora_define_feature(AURORA_BACKEND_X11 EXPORT)
    target_include_directories(aurora PUBLIC ${X11_INCLUDE_DIR})
    target_link_libraries(aurora PUBLIC ${X11_LIBRARIES} ${X11_Xfixes_LIB})
    aurora_log("X11 backend enabled: X11_LIBRARIES=${X11_LIBRARIES} X11_Xfixes_LIB=${X11_Xfixes_LIB}")
endif ()

if (AURORA_BACKEND_WAYLAND)
    if (NOT (UNIX AND NOT APPLE))
        aurora_error("AURORA_BACKEND_WAYLAND is only supported on Linux/Unix (non-Apple) platforms;"
                " cannot enable on the current platform. Disable with -DAURORA_BACKEND_WAYLAND=OFF.")
    endif ()
    # 依赖：wayland-client（线协议）+ wayland-cursor（客户端主题光标：加载 XCursor 位图）
    # + xkbcommon（键盘 keymap）+ wayland-protocols（xdg-shell XML）
    # + wayland-scanner（协议 XML → C 胶水；生成物落在 build 目录，不入仓）。
    # Wayland 客户端不能像 X11 那样让服务端换光标：形状必须由本进程自绘成 ARGB 位图，
    # 经独立 cursor `wl_surface` 提交后用 `wl_pointer_set_cursor` 交回合成器，故 libwayland-cursor
    # 是**必需**依赖而非可选增强（缺它则 set_cursor 只能停在契约级落盘）。
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(WAYLAND_CLIENT REQUIRED wayland-client)
    pkg_check_modules(WAYLAND_CURSOR REQUIRED wayland-cursor)
    pkg_check_modules(XKBCOMMON REQUIRED xkbcommon)
    pkg_get_variable(AURORA_WL_PROTO_DIR wayland-protocols pkgdatadir)
    pkg_get_variable(AURORA_WL_SCANNER wayland-scanner wayland_scanner)
    if (NOT AURORA_WL_SCANNER)
        find_program(AURORA_WL_SCANNER wayland-scanner REQUIRED)
    endif ()
    set(AURORA_WL_GEN_DIR "${CMAKE_CURRENT_BINARY_DIR}/wayland-gen")
    file(MAKE_DIRECTORY "${AURORA_WL_GEN_DIR}")
    # xdg-shell（窗口/toplevel，stable）与 xdg-decoration（服务端装饰，unstable v1；KDE 有/GNOME 无）。
    set(AURORA_WL_PROTOS
            "${AURORA_WL_PROTO_DIR}/stable/xdg-shell/xdg-shell.xml|xdg-shell"
            "${AURORA_WL_PROTO_DIR}/unstable/xdg-decoration/xdg-decoration-unstable-v1.xml|xdg-decoration-unstable-v1")
    # text-input-unstable-v3（客户端输入法：preedit/commit/候选窗定位）来自 wayland-protocols，
    # 但该 XML 是较晚（≥1.24）才进入协议集，且并非所有发行版都打包它。缺失时不硬失败（否则
    # 老协议集的整体 Wayland 构建会红）：跳过生成并置 AURORA_HAVE_WL_TEXT_INPUT=0，
    # 宿主侧 text-input 桥整段降级为 no-op（preedit 仍可由合成器/输入法自带窗体外绘）。
    set(AURORA_WL_TEXT_INPUT_XML "${AURORA_WL_PROTO_DIR}/unstable/text-input/text-input-unstable-v3.xml")
    if (EXISTS "${AURORA_WL_TEXT_INPUT_XML}")
        list(APPEND AURORA_WL_PROTOS "${AURORA_WL_TEXT_INPUT_XML}|text-input-unstable-v3")
        target_compile_definitions(aurora PUBLIC AURORA_HAVE_WL_TEXT_INPUT=1)
        aurora_log("Wayland text-input-unstable-v3: protocol XML present, client IME bridge enabled")
    else ()
        target_compile_definitions(aurora PUBLIC AURORA_HAVE_WL_TEXT_INPUT=0)
        aurora_log("Wayland text-input-unstable-v3: protocol XML missing (wayland-protocols too old?), IME bridge degrades to no-op")
    endif ()
    set(AURORA_WL_GEN_SRCS "")
    set(AURORA_WL_GEN_HDRS "")
    foreach (_entry IN LISTS AURORA_WL_PROTOS)
        string(REPLACE "|" ";" _pair "${_entry}")
        list(GET _pair 0 _xml)
        list(GET _pair 1 _name)
        set(_hdr "${AURORA_WL_GEN_DIR}/${_name}-client-protocol.h")
        set(_src "${AURORA_WL_GEN_DIR}/${_name}-protocol.c")
        add_custom_command(OUTPUT "${_hdr}" "${_src}"
                COMMAND "${AURORA_WL_SCANNER}" client-header "${_xml}" "${_hdr}"
                COMMAND "${AURORA_WL_SCANNER}" private-code "${_xml}" "${_src}"
                DEPENDS "${_xml}" VERBATIM
                COMMENT "wayland-scanner: ${_name}")
        list(APPEND AURORA_WL_GEN_SRCS "${_src}")
        list(APPEND AURORA_WL_GEN_HDRS "${_hdr}")
    endforeach ()
    # 聚合目标：把生成的协议头/源拉成一个可单独构建的 target。lint 作业只 configure 不构建
    # （clang-tidy 只吃 compile_commands.json），但被分析的 TU 会 include 这些生成头——缺头即
    # `broken_tus`，门禁把「缺文件」如实判红。故 lint 前先让生成头就位——本目标被收进
    # `lint-prereq` 聚合目标（cmake/AuroraLint.cmake），本机 `--target lint` 自动带上，CI 的 lint 腿
    # 显式 `cmake --build <build> --target lint-prereq` 一次（秒级）。
    # 整套构建（`--target aurora`）本就会经 custom
    # command 连带生成，这里的聚合只多给一个显式入口，不改变既有依赖关系。
    add_custom_target(wayland-gen DEPENDS ${AURORA_WL_GEN_HDRS} ${AURORA_WL_GEN_SRCS})
    # 生成的 C 胶水非本项目代码：屏蔽 -Wall/-Wpedantic 告警（不改动其内容）。
    set_source_files_properties(${AURORA_WL_GEN_SRCS} PROPERTIES COMPILE_OPTIONS "-w")
    target_sources(aurora PRIVATE ${AURORA_WL_GEN_SRCS})
    target_include_directories(aurora PRIVATE "${AURORA_WL_GEN_DIR}" ${WAYLAND_CLIENT_INCLUDE_DIRS}
            ${WAYLAND_CURSOR_INCLUDE_DIRS} ${XKBCOMMON_INCLUDE_DIRS})
    aurora_define_feature(AURORA_BACKEND_WAYLAND EXPORT)
    target_link_libraries(aurora PUBLIC ${WAYLAND_CLIENT_LIBRARIES} ${WAYLAND_CURSOR_LIBRARIES}
            ${XKBCOMMON_LIBRARIES})
    aurora_log("Wayland backend enabled: protocols=${AURORA_WL_PROTO_DIR} scanner=${AURORA_WL_SCANNER}")
endif ()

# Apple 上「关掉 macOS 后端」不是一台可构建的机器，且缺的不是一处守卫而是一整批剪裁：
# ① `src/aurora/app/detail/macos_notification.cpp` 与 `macos_tray.cpp` 的门控只读**平台宏**
# `AURORA_PLATFORM_MACOS`（由 include/aurora/core/platform.h 按 `__APPLE__` 定义，与本开关无关），
# 开关关闭时它们照样进编译，而 ObjC++ 语言标记只随本开关下发，于是按 C++ 模式解析
# `#import <Foundation/Foundation.h>` 直接炸在一串 `unknown type name 'NSString'`（AppleClang
# 本机实测）；② 把语言拆到 APPLE 作用域后，下一处红灯变成 `src/aurora/app/recent_documents.cpp`
# 引用只在「平台 && 后端」双门控下声明的桥符号；③ 再下一处是 AppKit / Carbon 符号无框架可链
# （Cocoa / AppKit / Carbon 只随本开关链接）。与其留一条「configure 得过、编译不过、错误信息
# 在编译器里」的假开关，不如在此把话说清：**要在 Apple 上换图形通路请改开 GLFW / X11 /
# Headless**（三者在 Apple 均可用），而不是关掉本后端。把「AppKit 平台腿与 Surface 后端解耦」
# 做成真正可剔除属后端矩阵的语义决定，须另立批次统一九枚 TU 的门控口径 + 三腿缺位时的显式降级。
if (APPLE AND NOT AURORA_BACKEND_MACOS)
    aurora_error("AURORA_BACKEND_MACOS=OFF on Apple is not a buildable configuration yet"
            " (the AppKit platform legs in src/aurora/app/detail/macos_*.cpp are still gated on"
            " the platform macro, so they get compiled as plain C++ without the frameworks they"
            " need); keep it ON, or pick another surface backend on this machine"
            " (AURORA_BACKEND_GLFW / AURORA_BACKEND_X11 / headless).")
endif ()

if (AURORA_BACKEND_MACOS)
    if (NOT APPLE)
        aurora_error("AURORA_BACKEND_MACOS is only supported on Apple platforms;"
                " cannot enable on the current platform. Disable with -DAURORA_BACKEND_MACOS=OFF.")
    endif ()
    # OBJCXX 语言已在顶层 CMakeLists（add_library(aurora) 之前）统一启用：语言规则须在
    # 目标定义前就绪，否则 Ninja generate 阶段取不到 CMAKE_OBJCXX_* 规则。此处仅平台守卫。
    aurora_define_feature(AURORA_BACKEND_MACOS EXPORT)
    # UniformTypeIdentifiers：文件对话框的筛选器折算（`UTType`）只在原生腿使用。
    # CoreServices：Launch Services（URL 方案 / 文件关联的登记与查询）；ServiceManagement：
    # SMAppService 登录项（macOS 13+）。两者只被 app/detail/macos_shell_integration.cpp 使用。
    target_link_libraries(aurora PUBLIC "-framework Cocoa" "-framework AppKit" "-framework Carbon"
            "-framework UniformTypeIdentifiers" "-framework CoreServices" "-framework ServiceManagement")
    # macOS 后端的 ObjC++ TU 须显式指定语言；文件存在才设置，避免 glob 缺失告警。
    # macos_surface.cpp 在 window/（表层），macos_drag.cpp 在 window/detail/（拖放桥，
    # AppKit 会话状态机，契约见同名头文件）；macos_ax_bridge.cpp 是 NSAccessibility
    # 元素树桥（语义树快照 ↔ NSAccessibilityElement + 通知广播）；macos_platform.cpp 是 os_color_scheme 的
    # NSAppearance 读取腿，display_macos.cpp 是 NSScreen 显示器枚举腿；
    # macos_recent_documents.cpp 是 NSDocumentController 最近文档投影腿，
    # macos_menu_bar.cpp 是 NSApp.mainMenu 原生菜单栏腿，
    # app/file_dialog_macos.cpp 是 NSOpenPanel / NSSavePanel 原生选择器腿（UTType 筛选），
    # app/detail/macos_notification.cpp 是 NSUserNotificationCenter 通知腿，
    # app/detail/macos_tray.cpp 是 NSStatusItem 状态栏托盘腿，
    # app/detail/macos_clipboard.cpp 是 NSPasteboard 富格式/惰性提供腿（ObjC++，语言按本表标记）。
    # app/detail/macos_shell_integration.cpp 是桌面外壳集成桥（Launch Services / SMAppService /
    # NSPrintOperation / kAEGetURL，ObjC++）。
    # event/detail/macos_click_config.cpp 是 `os_double_click_ms()` 的 macOS 读取腿（+[NSEvent
    # doubleClickInterval]，秒 → 毫秒的折算留在同目录的纯函数头里，非 Apple runner 可单测）。
    # 全部文件的门控都在自身 `#if` 内，非 Apple 平台编译为空 TU——与 x11_drag.cpp /
    # wayland_drag.cpp 在别的平台上的处置同构。
    foreach(_macos_objc_src "${CMAKE_CURRENT_SOURCE_DIR}/src/aurora/window/macos_surface.cpp"
            "${CMAKE_CURRENT_SOURCE_DIR}/src/aurora/window/wgpu_macos_surface.cpp"
            "${CMAKE_CURRENT_SOURCE_DIR}/src/aurora/window/detail/macos_ax_bridge.cpp"
            "${CMAKE_CURRENT_SOURCE_DIR}/src/aurora/window/detail/macos_drag.cpp"
            "${CMAKE_CURRENT_SOURCE_DIR}/src/aurora/window/macos_platform.cpp"
            "${CMAKE_CURRENT_SOURCE_DIR}/src/aurora/event/detail/macos_click_config.cpp"
            "${CMAKE_CURRENT_SOURCE_DIR}/src/aurora/window/detail/macos_recent_documents.cpp"
            "${CMAKE_CURRENT_SOURCE_DIR}/src/aurora/window/detail/macos_menu_bar.cpp"
            "${CMAKE_CURRENT_SOURCE_DIR}/src/aurora/app/display_macos.cpp"
            "${CMAKE_CURRENT_SOURCE_DIR}/src/aurora/app/file_dialog_macos.cpp"
            "${CMAKE_CURRENT_SOURCE_DIR}/src/aurora/app/detail/macos_notification.cpp"
            "${CMAKE_CURRENT_SOURCE_DIR}/src/aurora/app/detail/macos_tray.cpp"
            "${CMAKE_CURRENT_SOURCE_DIR}/src/aurora/app/detail/macos_clipboard.cpp"
            "${CMAKE_CURRENT_SOURCE_DIR}/src/aurora/app/detail/macos_shell_integration.cpp")
        if (EXISTS "${_macos_objc_src}")
            set_source_files_properties("${_macos_objc_src}" PROPERTIES LANGUAGE OBJCXX)
        endif ()
    endforeach()
    aurora_log("macOS backend enabled (Cocoa/AppKit).")
endif ()

if (AURORA_BACKEND_WASM)
    if (NOT EMSCRIPTEN)
        aurora_error("AURORA_BACKEND_WASM is only supported with the Emscripten toolchain;"
                " configure with emcmake cmake, and disable with -DAURORA_BACKEND_WASM=OFF in non-Emscripten environments.")
    endif ()
    aurora_define_feature(AURORA_BACKEND_WASM EXPORT)
    aurora_log("WASM backend enabled (Emscripten).")
endif ()

# ---- TUI 终端后端（语义单元格渲染，默认 OFF）----
# 终端不能作为全局默认探测结果（从终端启动的桌面应用会被意外路由到 TUI），故 TuiSurface 仅经
# 显式注入路径使用；开关默认关，由使用方按需打开。开启后不引入任何三方依赖。
set(_aurora_tui_reason "opt-in: the terminal surface is injected explicitly and never auto-detected")
if (EMSCRIPTEN)
    set(_aurora_tui_reason "platform: EMSCRIPTEN (terminal backend not applicable)")
endif ()
aurora_option(AURORA_BACKEND_TUI "Enable the terminal (TUI) semantic cell-grid backend"
        OFF REASON "${_aurora_tui_reason}")
unset(_aurora_tui_reason)
if (AURORA_BACKEND_TUI)
    if (EMSCRIPTEN)
        aurora_error("AURORA_BACKEND_TUI is not available on the Emscripten toolchain."
                " Disable it with -DAURORA_BACKEND_TUI=OFF.")
    endif ()
    aurora_define_feature(AURORA_BACKEND_TUI EXPORT)
    aurora_log("TUI backend enabled (terminal cell grid via ANSI diff refresh).")
endif ()
# 注：浏览器真并行开关 `AURORA_ENABLE_WASM_PTHREADS` **不在本文件**——它要在全局
# `CMAKE_CXX_FLAGS` 上追加 `-pthread`，而 `add_subdirectory(third_party/*)` 在建立子目录时
# 对变量取快照，晚于本文件（`:313` vs `:150`）注入将漏掉 freetype/harfbuzz 的 `.o`，
# 链接期实测报 `wasm-ld: --shared-memory is disallowed by harfbuzz.cc.o`。
# 故本体与 `-fexceptions` 同处 `cmake/AuroraEmscripten.cmake`（先于三方目标）。
