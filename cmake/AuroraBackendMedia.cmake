# ============================================================
# AuroraBackendMedia.cmake — 音频 / WebView / SQLite 后端装配（由 AuroraBackends.cmake 在原有位置 include）
# ------------------------------------------------------------
# include() 不创建新作用域：父模块的变量、函数与目标在此直接可见；
# 本文件的内容按原顺序整段拆出，include 顺序即原定义顺序。
# ============================================================

# ---- 音频（图模型 API 恒编译；内置设备后端默认开） ----
# media/audio.h 的 AudioContext 图 API 始终编译（对齐 RHI 先例：契约恒在，能力运行期查询）；
# AURORA_ENABLE_AUDIO 决定是否编入内置音频设备后端。未启用或设备初始化失败 →
# AudioContext 静默模式（图照常运转、样本消费后丢弃），对齐 GPU 通道回退语义。
# 四个平台设备后端由 AURORA_ENABLE_AUDIO ^ 平台推导注入，不提供独立 CMake 旋钮：
# 每台构建机至多一枚可为 ON，四枚 option 的自由度只剩「关掉本平台后端」这一档，
# 而该档无独立产品语义（AudioContext 静默降级已是运行期缺失）。
# 归「特性类」默认开：零构建依赖（Windows 链 ole32 / Linux 走 dlopen / macOS 链系统框架 /
# wasm 零导出），不需要构建机装任何开发包。
aurora_option(AURORA_ENABLE_AUDIO
        "Build built-in audio device backends (graph API always compiled; OFF = silent mode)"
        ON REASON "feature: zero build dependency, silent-mode fallback when no device")
if (AURORA_ENABLE_AUDIO)
    aurora_define_feature(AURORA_ENABLE_AUDIO EXPORT)
    if (WIN32)
        aurora_define_feature(AURORA_ENABLE_AUDIO_WASAPI EXPORT)
        # ole32：COM 初始化（CoInitialize/CoCreateInstance，MMDevice + IAudioClient）。
        target_link_libraries(aurora PUBLIC ole32)
    endif ()
    # Linux 对位后端：ALSA（音频子系统对称设计——Windows WASAPI / Linux ALSA）。
    # 运行时绑定 dlopen("libasound.so.2")：无 <alsa> 头、无 dev 包、不链 libasound，
    # 构建机有无需 ALSA 开发环境即可编译（缺失仅运行期降级 start false → 静默模式）。
    # ${CMAKE_DL_LIBS}：glibc < 2.34 需显式 -ldl（2.34+ 并入 libc 后为空）。
    if (LINUX)
        aurora_define_feature(AURORA_ENABLE_AUDIO_ALSA EXPORT)
        target_link_libraries(aurora PUBLIC ${CMAKE_DL_LIBS})
    endif ()
    # Apple 对位后端：CoreAudio / AudioQueue（第四足——Windows WASAPI / Linux ALSA /
    # macOS CoreAudio / 浏览器 Web Audio）。渲染端恒 48000/2 float32 交错客户端格式，
    # 设备侧差异由队列内建格式转换吸收；采集端直取默认输入设备原生率/声道。与 ALSA 的
    # dlopen 逃逸不同因：ALSA 是为让无 dev 包的 Linux 构建机编译，AudioToolbox /
    # CoreAudio 属系统 SDK，恒在且无版本漂移问题，故直接 -framework 链接。
    if (APPLE)
        aurora_define_feature(AURORA_ENABLE_AUDIO_COREAUDIO EXPORT)
        # AudioToolbox：AudioQueue 渲染/采集腿；CoreAudio：默认设备选择项与属性监听
        # （重路由通知源）。两枚均属系统框架，无第三方分发。
        target_link_libraries(aurora PUBLIC "-framework AudioToolbox" "-framework CoreAudio")
    endif ()
    # 浏览器对位后端：Web Audio（与上三足同构——Windows WASAPI / Linux ALSA /
    # macOS CoreAudio / 浏览器 Web Audio）。
    # 零链接标志、零导出符号：C++ 主线程定间隔把图渲染成帧推入线性内存环，JS 经
    # HEAPF32/HEAP32 视图按地址消费（详见 src/aurora/media/audio_webaudio.h）。
    # 无 -pthread 时 AudioContext 不存在（裸 Node），故 wasm 侧测试仍走静默降级。
    if (EMSCRIPTEN)
        aurora_define_feature(AURORA_ENABLE_AUDIO_WEBAUDIO EXPORT)
    endif ()
    # 平台后端名取首个命中项，日志不列已被删掉的 option。
    if (WIN32)
        aurora_log("Audio backends: WASAPI")
    elseif (LINUX)
        aurora_log("Audio backends: ALSA")
    elseif (APPLE)
        aurora_log("Audio backends: CoreAudio")
    elseif (EMSCRIPTEN)
        aurora_log("Audio backends: Web Audio")
    endif ()
endif ()

# ---- WebView 能力（原生 Web 视图插件式嵌入，交互 / 快照双模）----
# webview/ 公共模块**常驻编译**（对齐 audio 的「图 API 恒在、能力运行期查询」先例）：
# 开关只决定平台原生实现是否编入。未开启 / 运行期探测不到引擎运行时 → WebView 控件
# 降级为占位矩形，不构建失败、不运行崩溃。
# 作用域取 PRIVATE 且不 EXPORT：公共头零宏引用（能力一律经 WebViewCapabilities 的运行时
# 值或 debug::feature_flags() 查询），故消费端无需看见这几枚平台引擎宏。
# 归「特性类」默认开：三枚平台引擎都是**运行期绑定**（WebView2 动态加载 / WebKitGTK dlopen /
# WKWebView 直链系统框架），构建机不需要装任何开发包；探测不到引擎运行时即占位降级。
aurora_option(AURORA_ENABLE_WEBVIEW
        "Build the WebView control (native web embedding; OFF = placeholder degradation)"
        ON REASON "feature: engines are runtime-bound, placeholder degradation when absent")
if (AURORA_ENABLE_WEBVIEW)
    aurora_define_feature(AURORA_ENABLE_WEBVIEW SCOPE PRIVATE)
    # Windows 对位后端：WebView2（系统运行时，运行期动态加载，不静态链 WebView2Loader）。
    # 由 AURORA_ENABLE_WEBVIEW ^ WIN32 推导注入，无独立 CMake 旋钮。
    if (WIN32)
        aurora_define_feature(AURORA_ENABLE_WEBVIEW_WEBVIEW2 SCOPE PRIVATE)
        aurora_log("WebView2 backend enabled (runtime-bound, zero link dependency)")
    endif ()
    # Linux 对位后端：WebKitGTK（运行期 dlopen，构建机无需 dev 包）。
    if (LINUX)
        set(_aurora_webkitgtk_default ON)
        set(_aurora_webkitgtk_reason "platform: LINUX")
    else ()
        set(_aurora_webkitgtk_default OFF)
        set(_aurora_webkitgtk_reason "platform: not LINUX")
    endif ()
    aurora_option(AURORA_ENABLE_WEBVIEW_WEBKITGTK "Build WebKitGTK backend (Linux, runtime-bound)"
            ${_aurora_webkitgtk_default} REASON "${_aurora_webkitgtk_reason}")
    unset(_aurora_webkitgtk_default)
    unset(_aurora_webkitgtk_reason)
    if (AURORA_ENABLE_WEBVIEW_WEBKITGTK)
        if (NOT LINUX)
            aurora_error("AURORA_ENABLE_WEBVIEW_WEBKITGTK is only supported on Linux;"
                    " disable it or turn off AURORA_ENABLE_WEBVIEW on other platforms.")
        endif ()
        aurora_define_feature(AURORA_ENABLE_WEBVIEW_WEBKITGTK SCOPE PRIVATE)
        aurora_log("WebKitGTK backend enabled (runtime-bound, zero build dependency)")
    endif ()
    # macOS 对位后端：WKWebView（系统 WebKit 框架，直链——Apple 无「构建机缺 dev 包」问题，
    # 取 CoreAudio 直链先例；运行期仍判类一次，缺类报 MissingRuntime 降级）。
    # 由 AURORA_ENABLE_WEBVIEW ^ APPLE 推导注入，无独立 CMake 旋钮（与 WebView2 腿同形）。
    # OBJCXX 语言已在顶层 CMakeLists 启用（Apple 上 AURORA_BACKEND_MACOS 恒 ON，关闭即 FATAL，
    # 见上方平台守卫），此处仅标记本 TU 的语言。
    if (APPLE)
        aurora_define_feature(AURORA_ENABLE_WEBVIEW_WKWEBVIEW SCOPE PRIVATE)
        target_link_libraries(aurora PUBLIC "-framework WebKit")
        set_source_files_properties("${CMAKE_CURRENT_SOURCE_DIR}/src/aurora/webview/engine_wkwebview.cpp"
                PROPERTIES LANGUAGE OBJCXX)
        aurora_log("WKWebView backend enabled (system WebKit framework)")
    endif ()
endif ()

# ---- 存储 SQLite 后端（记录仓储第三后端，源码入库，默认按依赖探测开） ----
# 存储层 Memory/Filesystem 两后端恒编译；SqliteBackend（真事务 BEGIN/COMMIT/ROLLBACK +
# 二进制载荷 BLOB 内联存储）由 AURORA_ENABLE_STORAGE_SQLITE 决定是否编入。sqlite3 以
# amalgamation 源码入库（third_party/sqlite/，public domain），独立静态目标编译，
# 不 FetchContent 联网拉取。未启用时公共头不声明该类，消费者构建口径由 EXPORT 宏对齐。
# 默认值 = 内置源码在库；缺源码即默认关（显式 -D 打开仍按下方既有逻辑硬失败）。
set(_aurora_sqlite_default OFF)
set(_aurora_sqlite_reason "third_party/sqlite/sqlite3.c missing")
if (EXISTS "${AURORA_SOURCE_DIR}/third_party/sqlite/sqlite3.c")
    set(_aurora_sqlite_default ON)
    set(_aurora_sqlite_reason "third_party/sqlite amalgamation present")
endif ()
aurora_option(AURORA_ENABLE_STORAGE_SQLITE
        "Build SqliteBackend storage backend (SQLite amalgamation under third_party/sqlite)"
        ${_aurora_sqlite_default} REASON "${_aurora_sqlite_reason}")
unset(_aurora_sqlite_default)
unset(_aurora_sqlite_reason)
if (AURORA_ENABLE_STORAGE_SQLITE)
    add_library(aurora_sqlite3 STATIC ${CMAKE_CURRENT_SOURCE_DIR}/third_party/sqlite/sqlite3.c)
    target_include_directories(aurora_sqlite3 PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/third_party/sqlite)
    # SQLITE_THREADSAFE=1：serialized 模式——Storage 异步 API 会从 worker 线程触库
    # （C++ 侧另有互斥守卫事务边界，双保险）。SQLITE_OMIT_LOAD_EXTENSION：封死
    # load_extension 任意代码加载面。
    target_compile_definitions(aurora_sqlite3 PUBLIC SQLITE_THREADSAFE=1 SQLITE_OMIT_LOAD_EXTENSION)
    # 三方 amalgamation 源码静音：不受本项目告警配置影响（同 freetype/harfbuzz 纪律）。
    # 编译器旗标归拢到 cmake/AuroraCompiler.cmake 的 aurora_compiler_suppress_third_party_warnings。
    aurora_compiler_suppress_third_party_warnings(aurora_sqlite3)
    if (NOT WIN32)
        target_link_libraries(aurora_sqlite3 PUBLIC ${CMAKE_DL_LIBS} pthread)
    endif ()
    # 头不带 sqlite3 类型（pimpl），PRIVATE 足够且不外泄三方 include。
    target_link_libraries(aurora PRIVATE aurora_sqlite3)
    aurora_define_feature(AURORA_ENABLE_STORAGE_SQLITE EXPORT)
    aurora_log("SQLite storage backend enabled (third_party/sqlite amalgamation source build)")
endif ()
