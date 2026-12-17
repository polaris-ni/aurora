# ============================================================
# AuroraVerifyMacos.cmake — macOS 家族真机验收探针（由 AuroraVerify.cmake 在原有位置 include）
# ------------------------------------------------------------
# include() 不创建新作用域：父模块的变量、函数与目标在此直接可见；
# 本文件的内容按原顺序整段拆出，include 顺序即原定义顺序。
# ============================================================

    # ---- macOS 光标（NSCursor 派发接线）：[NSCursor currentCursor] 单例同一性读回 ----
    # 需 ObjC++ 语言：条件启用，其它平台上完全不涉及（不改动默认构建的语言集合）。
    if (APPLE AND AURORA_BACKEND_MACOS)
        enable_language(OBJCXX)
        aurora_add_verify_probe(aurora_verify_macos_cursor "${_aurora_verify_dir}/macos_cursor_live_probe.mm"
                OBJCXX_STANDARD 20 OBJCXX_STANDARD_REQUIRED ON)
        # ARC 与手动编译命令同口径；探针内的 ObjC 指针转裸指针已按 ARC/非 ARC 双分支处理，
        # 故即便去掉本行亦可通过编译。
        target_compile_options(aurora_verify_macos_cursor PRIVATE -fobjc-arc)
        list(APPEND _aurora_verify_targets aurora_verify_macos_cursor)

        # ---- macOS 系统拖放（NSDraggingDestination / NSDraggingSource 双向接线）----
        # 自动段以「探针自带的 NSDraggingInfo」替身驱动桥（窗口服务器无法搬进进程，与 Wayland
        # 把合成器搬进进程同思路、不同落点）：真实 NSPasteboard 往返、库自带目标视图的五方法转发、
        # 折算层与真派发链全走 shipping 代码；AppKit 真实派发的会话与拖出终态留给人工段，
        # 无窗口服务器时记 PENDING（退出码 3），不冒充已验收。
        aurora_add_verify_probe(aurora_verify_macos_drag "${_aurora_verify_dir}/macos_drag_live_probe.mm"
                OBJCXX_STANDARD 20 OBJCXX_STANDARD_REQUIRED ON)
        # 探针直连库内部头（`window/detail/macos_drag.h` 的桥面与 `system_drag_translate.h`
        # 的折算层不在公共 API，验收的是内部接线本身；口径同 csd/WASAPI/ALSA/Wayland 拖放探针）。
        target_include_directories(aurora_verify_macos_drag PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
        target_compile_options(aurora_verify_macos_drag PRIVATE -fobjc-arc)
        list(APPEND _aurora_verify_targets aurora_verify_macos_drag)

        # ---- macOS Surface 窗口/上屏/几何/显示/明暗偏好（真实 AppKit 窗口）----
        # 自动段以公共 API 建真实窗口，逐项核对：帧缓冲尺寸 = 逻辑 x backingScaleFactor、
        # Painter 像素落点与清屏底色、frame_count、set_size / set_position 往返、display_id
        # 与 app::list_displays 的同一 id 空间、os_color_scheme 对 NSApp 外观切换的实时跟随、
        # close / cancel_close 语义。不依赖截图（背景图形会话下 screencapture 不可用）。
        aurora_add_verify_probe(aurora_verify_macos_surface "${_aurora_verify_dir}/macos_surface_live_probe.mm"
                OBJCXX_STANDARD 20 OBJCXX_STANDARD_REQUIRED ON)
        target_compile_options(aurora_verify_macos_surface PRIVATE -fobjc-arc)
        list(APPEND _aurora_verify_targets aurora_verify_macos_surface)

        # ---- macOS 无障碍协议面（语义树 → MacOSAxBridge → AppKit NSAccessibility）----
        # 建窗经 E2E 内核（与 etest 同一装配），判据取 AppKit 查询路径的投影本体：角色/名称
        # 逐类命中、屏幕矩形非空且命中测试回指同一元素、press 动作往返后值重投影、桥的惰性激活
        # 时机。已持有辅助功能授权时另跑 `e2e::ax_collect` 客户端加强腿，未授权如实记 SKIP——
        # 实测未授权的客户端属性是退化的（跨进程 -25211，同进程返回 success 但逐元素角色塌成
        # AXApplication），拿它判绿等于假绿。
        aurora_add_verify_probe(aurora_verify_macos_ax "${_aurora_verify_dir}/macos_ax_live_probe.mm"
                OBJCXX_STANDARD 20 OBJCXX_STANDARD_REQUIRED ON)
        target_compile_options(aurora_verify_macos_ax PRIVATE -fobjc-arc)
        list(APPEND _aurora_verify_targets aurora_verify_macos_ax)

        # ---- macOS OS 级输入注入（AppKit 事件队列 + CGEvent 加强腿的自我申报）----
        # 建窗经 E2E 内核（Normal 档：OS 输入不打到隐藏窗口），判据取同进程 `[NSApp postEvent:]`
        # 驱动的整段管线：队列 → `sendEvent:` → 内容视图 → Surface 翻译 → 派发/命中 → 控件状态
        # 翻转并落进新帧像素；指针往返两次、键盘经 `characters:` 上屏后由 `on_changed` 回读。
        # CGEvent 那一腿（真实 OS 输入流）须辅助功能授权：实测未授权时 `CGEventPost` 与
        # `CGEventPostToPid` 一个事件都不送达且不报错，故本探针把「通道自我申报不可用」与
        # 「静默无效」固定成判据，已授权环境改跑真注入。
        aurora_add_verify_probe(aurora_verify_macos_os_input "${_aurora_verify_dir}/macos_os_input_live_probe.mm"
                OBJCXX_STANDARD 20 OBJCXX_STANDARD_REQUIRED ON)
        target_compile_options(aurora_verify_macos_os_input PRIVATE -fobjc-arc)
        list(APPEND _aurora_verify_targets aurora_verify_macos_os_input)

        # ---- macOS 最近文档 OS 投影（NSDocumentController + 独立取证）----
        # 探针不建窗口（顺带覆盖无宿主进程的自举通路），用 `recentDocumentURLs` 独立核对
        # 投影条目出现 / 重复投影去重 / 撤销后清空，并核对能力位与应用内 store 不受投影影响。
        # 记账观测口 `macos_recent_documents_projected_count()` 是库内部契约（src/aurora/window/detail/），
        # 故需 src 包含目录（口径同 Win32 最近文档 / csd / WASAPI 探针）。
        aurora_add_verify_probe(aurora_verify_macos_recent_documents
                "${_aurora_verify_dir}/macos_recent_documents_live_probe.mm"
                OBJCXX_STANDARD 20 OBJCXX_STANDARD_REQUIRED ON)
        target_include_directories(aurora_verify_macos_recent_documents PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
        target_compile_options(aurora_verify_macos_recent_documents PRIVATE -fobjc-arc)
        list(APPEND _aurora_verify_targets aurora_verify_macos_recent_documents)
        # NSDocumentController 只对已签名的 .app 包记录最近文档（裸可执行文件调用成功但集合恒空，
        # 本机实测 macOS 26）。故构建后封装成 .app 并 ad-hoc 签名；探针须经包内可执行文件运行。
        find_program(AURORA_CODESIGN_EXECUTABLE codesign)
        if (AURORA_CODESIGN_EXECUTABLE)
            set(_aurora_recent_probe_app "${CMAKE_CURRENT_BINARY_DIR}/AuroraMacOSRecentProbe.app")
            add_custom_command(TARGET aurora_verify_macos_recent_documents POST_BUILD
                    COMMAND "${CMAKE_COMMAND}" -E make_directory "${_aurora_recent_probe_app}/Contents/MacOS"
                    COMMAND "${CMAKE_COMMAND}" -E copy
                            "$<TARGET_FILE:aurora_verify_macos_recent_documents>"
                            "${_aurora_recent_probe_app}/Contents/MacOS/aurora_verify_macos_recent_documents"
                    COMMAND "${CMAKE_COMMAND}" -E copy
                            "${_aurora_verify_dir}/macos_recent_documents_probe_info.plist"
                            "${_aurora_recent_probe_app}/Contents/Info.plist"
                    COMMAND "${AURORA_CODESIGN_EXECUTABLE}" --force --deep --sign - "${_aurora_recent_probe_app}"
                    VERBATIM)
            aurora_log("macOS recent-documents probe bundle: ${_aurora_recent_probe_app}")
        else ()
            aurora_log("codesign not found: macOS recent-documents probe will not run from a bundle")
        endif ()

        # ---- macOS 通知中心（NSUserNotificationCenter + 系统条目独立取证）----
        # 逐项核对投递条目、同 tag 原位替换、紧急度声音映射、空 tag 占位标识、delegate 激活接线
        # 与 pump 安全；真实鼠标点击留给人工段（打印 PENDING 提示，不冒充已验收）。
        # 通知中心同样只对 bundle 应用可得（裸二进制单例为 nil），故同样封装 + ad-hoc 签名；
        # 裸跑时探针会核对「结构化失败而非谎报成功」并以退出码 3 报 PENDING。
        aurora_add_verify_probe(aurora_verify_macos_notification
                "${_aurora_verify_dir}/macos_notification_live_probe.mm"
                OBJCXX_STANDARD 20 OBJCXX_STANDARD_REQUIRED ON)
        target_compile_options(aurora_verify_macos_notification PRIVATE -fobjc-arc)
        list(APPEND _aurora_verify_targets aurora_verify_macos_notification)
        if (AURORA_CODESIGN_EXECUTABLE)
            set(_aurora_notification_probe_app "${CMAKE_CURRENT_BINARY_DIR}/AuroraMacOSNotificationProbe.app")
            add_custom_command(TARGET aurora_verify_macos_notification POST_BUILD
                    COMMAND "${CMAKE_COMMAND}" -E make_directory "${_aurora_notification_probe_app}/Contents/MacOS"
                    COMMAND "${CMAKE_COMMAND}" -E copy
                            "$<TARGET_FILE:aurora_verify_macos_notification>"
                            "${_aurora_notification_probe_app}/Contents/MacOS/aurora_verify_macos_notification"
                    COMMAND "${CMAKE_COMMAND}" -E copy
                            "${_aurora_verify_dir}/macos_notification_probe_info.plist"
                            "${_aurora_notification_probe_app}/Contents/Info.plist"
                    COMMAND "${AURORA_CODESIGN_EXECUTABLE}" --force --deep --sign - "${_aurora_notification_probe_app}"
                    VERBATIM)
            aurora_log("macOS notification probe bundle: ${_aurora_notification_probe_app}")
        else ()
            aurora_log("codesign not found: macOS notification probe will not run from a bundle")
        endif ()

        # ---- macOS 全局热键（Carbon RegisterEventHotKey + 合成事件）----
        # 自动段真实注册 Ctrl+Alt+K 等组合，再向应用事件目标合成 kEventHotKeyPressed，
        # 逐项核对「系统注册 -> 处理器 -> 队列 -> drain 执行」接线；真实键盘按键留给人工段。
        # 探针直连库内部签名常量（src/aurora/app/detail/macos_hotkey.h），故需 src 包含目录。
        aurora_add_verify_probe(aurora_verify_macos_hotkey "${_aurora_verify_dir}/macos_hotkey_live_probe.mm"
                OBJCXX_STANDARD 20 OBJCXX_STANDARD_REQUIRED ON)
        target_include_directories(aurora_verify_macos_hotkey PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
        target_compile_options(aurora_verify_macos_hotkey PRIVATE -fobjc-arc)
        list(APPEND _aurora_verify_targets aurora_verify_macos_hotkey)

        # ---- macOS 原生菜单栏（NSMenu 建树 + target-action 回投）----
        # 自动段以公共门面安装真实 NSApp.mainMenu，逐项核对标题 / 分隔符 / 勾选 / 禁用 / 子菜单，
        # 并以 `performActionForItemAtIndex:` 驱动真实 target-action 链验证 id 路由；真实鼠标点击
        # 留给人工段。探针直连内部观测口 `macos_menu_bar_is_installed()`（src 包含目录）。
        aurora_add_verify_probe(aurora_verify_macos_menu_bar
                "${_aurora_verify_dir}/macos_menu_bar_live_probe.mm"
                OBJCXX_STANDARD 20 OBJCXX_STANDARD_REQUIRED ON)
        target_include_directories(aurora_verify_macos_menu_bar PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
        target_compile_options(aurora_verify_macos_menu_bar PRIVATE -fobjc-arc)
        list(APPEND _aurora_verify_targets aurora_verify_macos_menu_bar)

        # ---- macOS 剪贴板富格式（NSPasteboard + 惰性 data provider）----
        # 自动段走公共门面：原始载荷 / HTML / 文件清单往返、pbcopy 互操作、惰性提供触发与
        # 所有权丢失回调；跨应用读取留给人工段。探针直连内部观测口 `macos_clipboard_has_offer()`。
        aurora_add_verify_probe(aurora_verify_macos_clipboard
                "${_aurora_verify_dir}/macos_clipboard_live_probe.mm"
                OBJCXX_STANDARD 20 OBJCXX_STANDARD_REQUIRED ON)
        target_include_directories(aurora_verify_macos_clipboard PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
        target_compile_options(aurora_verify_macos_clipboard PRIVATE -fobjc-arc)
        list(APPEND _aurora_verify_targets aurora_verify_macos_clipboard)

        # ---- macOS 状态栏托盘（NSStatusItem + NSMenu 模型映射）----
        # 自动段核对状态项挂载 / 可见性 / tooltip / 图标 / 菜单映射与叶子项路由（合成
        # target-action）、移动构造与析构收尾；真实鼠标点击菜单栏留给人工段。
        # 观测面 `live_tray_bridges()` 与桥类在 src/aurora/app/detail/macos_tray.h，故需 src 包含目录。
        # 气泡走通知中心，同样只对 bundle 应用可得：封装 .app 并 ad-hoc 签名，裸跑报 PENDING（退出码 3）。
        aurora_add_verify_probe(aurora_verify_macos_tray "${_aurora_verify_dir}/macos_tray_live_probe.mm"
                OBJCXX_STANDARD 20 OBJCXX_STANDARD_REQUIRED ON)
        target_include_directories(aurora_verify_macos_tray PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
        target_compile_options(aurora_verify_macos_tray PRIVATE -fobjc-arc)
        list(APPEND _aurora_verify_targets aurora_verify_macos_tray)
        if (AURORA_CODESIGN_EXECUTABLE)
            set(_aurora_tray_probe_app "${CMAKE_CURRENT_BINARY_DIR}/AuroraMacOSTrayProbe.app")
            add_custom_command(TARGET aurora_verify_macos_tray POST_BUILD
                    COMMAND "${CMAKE_COMMAND}" -E make_directory "${_aurora_tray_probe_app}/Contents/MacOS"
                    COMMAND "${CMAKE_COMMAND}" -E copy
                            "$<TARGET_FILE:aurora_verify_macos_tray>"
                            "${_aurora_tray_probe_app}/Contents/MacOS/aurora_verify_macos_tray"
                    COMMAND "${CMAKE_COMMAND}" -E copy
                            "${_aurora_verify_dir}/macos_tray_probe_info.plist"
                            "${_aurora_tray_probe_app}/Contents/Info.plist"
                    COMMAND "${AURORA_CODESIGN_EXECUTABLE}" --force --deep --sign - "${_aurora_tray_probe_app}"
                    VERBATIM)
            aurora_log("macOS tray probe bundle: ${_aurora_tray_probe_app}")
        else ()
            aurora_log("codesign not found: macOS tray probe will not run from a bundle")
        endif ()

        # ---- macOS 系统双击速度（+[NSEvent doubleClickInterval] 的读取腿）----
        # 自动段独立再读一遍 AppKit 秒值、以探针自带算式折算毫秒后与 `os_double_click_ms()` 比对
        # （抓「分支改回恒回退库级常量」这类无头 CI 抓不到的回归），并核对两派发器的初值接线。
        # 本机出厂值与回退常量同为 500ms 时该等值判据不具区分力，探针如实记 WARN；「挪动系统双击
        # 速度滑杆后读数是否随之变化」只有人在 GUI 会话里判得，故 --interactive 段按秒轮询，
        # 未观察到变化报 PENDING（退出码 3）。
        aurora_add_verify_probe(aurora_verify_macos_double_click
                "${_aurora_verify_dir}/macos_double_click_live_probe.mm"
                OBJCXX_STANDARD 20 OBJCXX_STANDARD_REQUIRED ON)
        target_compile_options(aurora_verify_macos_double_click PRIVATE -fobjc-arc)
        list(APPEND _aurora_verify_targets aurora_verify_macos_double_click)

        # ---- macOS wgpu GPU 栅格（真实 AppKit 窗口 + Metal 离屏直驱）----
        # 与 Win32/X11/Wayland 三端 wgpu 探针同段结构，宿主动态类型为 WgpuMacOSSurface：
        # 离屏段经 read_pixels 核对流式纹理逐版本像素与层缓存持久性；窗口段核对多帧
        # present_root、resize 后继续上屏、gpu_active 保持与软件路径 0 帧（无白闪）。
        # macOS 无窗口抓屏读回（capture_window 取视图缓存看不到专用 Metal 子层），故 data()
        # 在 GPU 生效期恒为 nullptr、capture 只验调用可返回，物证由离屏读回 + 帧计数承担。
        if (AURORA_BACKEND_GPU_WGPU)
            aurora_add_verify_probe(aurora_verify_macos_wgpu "${_aurora_verify_dir}/macos_wgpu_live_probe.mm"
                    OBJCXX_STANDARD 20 OBJCXX_STANDARD_REQUIRED ON)
            target_compile_options(aurora_verify_macos_wgpu PRIVATE -fobjc-arc)
            list(APPEND _aurora_verify_targets aurora_verify_macos_wgpu)
        endif ()
    endif ()
