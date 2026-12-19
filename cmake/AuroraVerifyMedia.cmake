# ============================================================
# AuroraVerifyMedia.cmake — 无障碍 / WebView / 音频 / 双击速度 / TLS 真机验收探针（由 AuroraVerify.cmake 在原有位置 include）
# ------------------------------------------------------------
# include() 不创建新作用域：父模块的变量、函数与目标在此直接可见；
# 本文件的内容按原顺序整段拆出，include 顺序即原定义顺序。
# ============================================================

    # ---- AT-SPI2 无障碍桥（Linux 桌面）：真实 org.a11y.Bus 握手 / 桌面树可见性 /
    # Cache.GetItems 行格式 / 角色·状态·几何·文本·动作方法面 对上游 libatspi 客户端证明。
    # 客户端为 python3-gi Atspi 子进程（Accerciser 同栈），父进程帧循环泵桥应答；
    # DoAction 经桥路由回 Button::on_click 完成跨半程闭环。仅用公共 API，无需 src 私链。
    if (LINUX AND (AURORA_BACKEND_X11 OR AURORA_BACKEND_WAYLAND))
        aurora_add_verify_probe(aurora_verify_atspi "${_aurora_verify_dir}/atspi_live_probe.cpp")
        list(APPEND _aurora_verify_targets aurora_verify_atspi)
    endif ()

    # ---- WebKitGTK WebView（Linux/X11）：引擎 + 宿主接线的端到端真机验收 ——
    # 收养外部 X 窗口 / 页面加载与导航态 / 标题 / evaluate 往返 / 双向消息通道 /
    # X 子窗口几何与预期矩形闭环比对 / 改档后几何再下发 / 快照像素。强制 X11 路径
    # （Wayland 下收养机制不成立，引擎按设计报 UnsupportedPlatform）。仅用公共 API。
    # WebKitGTK 腿由 AURORA_ENABLE_WEBVIEW ^ LINUX 推导编入，无独立开关。
    if (LINUX AND AURORA_BACKEND_X11 AND AURORA_ENABLE_WEBVIEW)
        aurora_add_verify_probe(aurora_verify_webview_webkitgtk
                "${_aurora_verify_dir}/webkitgtk_webview_live_probe.cpp")
        list(APPEND _aurora_verify_targets aurora_verify_webview_webkitgtk)
    endif ()

    # ---- WebView2 WebView（Windows）：引擎 + 宿主接线的端到端真机验收 ——
    # 异步环境 / 控制器创建 / 页面加载与导航态 / 标题 / evaluate 往返 / 双向消息通道 /
    # Win32 子窗口几何与可见性闭环比对 / 改档后几何再下发 / 快照像素。仅用公共 API。
    # 运行期需 WebView2 Evergreen 运行时与可被 LoadLibrary 找到的 WebView2Loader.dll
    # （应用侧可再分发件，运行前放到 exe 同目录或加进 PATH），见探针头注。
    if (WIN32 AND (AURORA_BACKEND_WIN32 OR AURORA_BACKEND_D3D11) AND AURORA_ENABLE_WEBVIEW)
        aurora_add_verify_probe(aurora_verify_webview_webview2
                "${_aurora_verify_dir}/webview2_webview_live_probe.cpp")
        list(APPEND _aurora_verify_targets aurora_verify_webview_webview2)
    endif ()

    # ---- WKWebView WebView（macOS）：引擎 + 宿主接线的端到端真机验收 ——
    # 页面加载与导航态 / 标题 / evaluate 往返 / 双向消息通道 / NSView 子视图几何与显隐
    # 闭环比对（独立 AppKit 读回）/ 改档后几何再下发 / 快照像素。仅用公共 API；
    # WKWebView 腿由 AURORA_ENABLE_WEBVIEW ^ APPLE 推导编入，无独立开关。
    if (APPLE AND AURORA_BACKEND_MACOS AND AURORA_ENABLE_WEBVIEW)
        aurora_add_verify_probe(aurora_verify_webview_wkwebview
                "${_aurora_verify_dir}/macos_wkwebview_live_probe.mm"
                OBJCXX_STANDARD 20 OBJCXX_STANDARD_REQUIRED ON)
        target_compile_options(aurora_verify_webview_wkwebview PRIVATE -fobjc-arc)
        list(APPEND _aurora_verify_targets aurora_verify_webview_wkwebview)
    endif ()

    # ---- WASAPI 音频（Windows）：真实设备线程 / 格式协商 / 图时钟 / 出声路径真机核对 ----
    # 自动段核对激活/格式契约/时钟推进/缓冲源与推流通路/suspend-resume；--interactive 出声人工段
    # （扫频/双源混音/设备热切换）。需音频后端编译进库（AURORA_ENABLE_AUDIO=ON）。
    if (WIN32 AND AURORA_ENABLE_AUDIO)
        aurora_add_verify_probe(aurora_verify_wasapi_audio "${_aurora_verify_dir}/wasapi_audio_live_probe.cpp")
        # 守卫审计观察口直连：采集后端 `failed()` 是库内部契约（src/aurora/media/audio_wasapi.h），
        # 公共 API 不暴露，仅本探针直连验收其生命周期行为。
        target_include_directories(aurora_verify_wasapi_audio PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
        list(APPEND _aurora_verify_targets aurora_verify_wasapi_audio)
    endif ()

    # ---- ALSA 音频（Linux）：libasound 运行时绑定 / 真实设备线程 / 格式协商 / 图时钟 /
    # 出声路径真机核对。段结构与 WASAPI 探针对齐（激活/格式契约/时钟/缓冲源与推流/
    # suspend-resume/采集观察口 + --interactive 出声人工段）。无 libasound 或无输出设备
    # 的机器（如未装音频栈的 WSL）自动段以退出码 2 报 ENV-UNAVAILABLE，属合法降级。
    if (LINUX AND AURORA_ENABLE_AUDIO)
        aurora_add_verify_probe(aurora_verify_alsa_audio "${_aurora_verify_dir}/alsa_audio_live_probe.cpp")
        # 采集后端 `failed()` 是库内部契约（src/aurora/media/audio_alsa.h），
        # 公共 API 不暴露，仅本探针直连验收其生命周期行为（同 WASAPI 探针口径）。
        target_include_directories(aurora_verify_alsa_audio PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
        list(APPEND _aurora_verify_targets aurora_verify_alsa_audio)
    endif ()

    # ---- Linux 系统双击速度（事件模块，任意 Linux 构建可构建）：真实桌面下
    # `os_double_click_ms()` 是否真经 GLib GSettings 跟随系统（交叉见证抓「恒返回常量」回归），
    # 缺 GLib / 无会话时是否优雅回退库级兜底常量。纯函数探针，不建窗口、不依赖任何后端。
    # 文件内含 #error 守卫，仅在桌面 Linux 可编译。
    if (LINUX)
        aurora_add_verify_probe(aurora_verify_linux_double_click "${_aurora_verify_dir}/linux_double_click_live_probe.cpp")
        list(APPEND _aurora_verify_targets aurora_verify_linux_double_click)
    endif ()

    # ---- Windows 系统双击速度（事件模块，任意 Windows 构建可构建）：真实 Windows 下
    # `os_double_click_ms()` 是否真经 GetDoubleClickTime 跟随系统（交叉见证抓「恒返回常量」回归）。
    # 纯函数探针，不建窗口、不依赖任何后端。文件内含 #error 守卫，仅在 Windows 可编译。
    if (WIN32)
        aurora_add_verify_probe(aurora_verify_windows_double_click "${_aurora_verify_dir}/windows_double_click_live_probe.cpp")
        list(APPEND _aurora_verify_targets aurora_verify_windows_double_click)
    endif ()

    # ---- CoreAudio 音频（macOS）：AudioQueue 建队列 / 真实队列线程 / 格式契约 / 图时钟 /
    # 出声路径真机核对。段结构与 WASAPI / ALSA 探针对齐（激活/格式契约/时钟/缓冲源与推流/
    # suspend-resume/重路由收尾/采集观察口 + --interactive 出声与设备热切换人工段）。
    # 采集段落「无 bundle → 未声明 NSMicrophoneUsageDescription → 拒启」这一腿（裸可执行
    # 文件据此永不被 TCC 终止），真采集须在声明该键的 .app 壳内跑。无任何输出设备的机器
    # （如本仓开发用的 VMware Fusion 虚拟机，CoreAudio device_count==0）自动段以退出码 2
    # 报 ENV-UNAVAILABLE，属合法降级——与 ALSA 探针在无 ALSA 栈的 WSL 上同形态。
    if (APPLE AND AURORA_ENABLE_AUDIO)
        aurora_add_verify_probe(aurora_verify_coreaudio_audio "${_aurora_verify_dir}/coreaudio_audio_live_probe.cpp")
        # 采集后端 `failed()` 与设备后端的重路由收尾都是库内部契约
        # （src/aurora/media/audio_coreaudio.h），公共 API 不暴露，仅本探针直连验收。
        target_include_directories(aurora_verify_coreaudio_audio PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
        list(APPEND _aurora_verify_targets aurora_verify_coreaudio_audio)
    endif ()
    # ---- TLS 通道（任意有出站通路的路）：真实公网证书链 / SNI / ALPN 回选 / 记录级收发 / SPKI pin ----
    # 自动段核对能力位、缺省口径握手、证书摘要形态、ALPN 两态回报、GET 往返与 pin 反向判据；
    # 「这张证书确实是这个站点的那张」只有人能判，故该项在 --interactive 人工段。本探针是唯一出站
    # 的真机面：CI runner 禁网且全部用例按零出站纪律构造，因此它不进 CTest，只在人工验收时运行。
    # 本腿没有 TLS 后端（POSIX 未给 AURORA_NET_TLS_PROVIDERS）时自动段以退出码 2 报 ENV-UNAVAILABLE。
    if (NOT EMSCRIPTEN)
        aurora_add_verify_probe(aurora_verify_tls_live "${_aurora_verify_dir}/tls_live_probe.cpp")
        list(APPEND _aurora_verify_targets aurora_verify_tls_live)
    endif ()
