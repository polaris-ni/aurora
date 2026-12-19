# ============================================================
# AuroraVerifyWin32.cmake — Win32 家族真机验收探针（由 AuroraVerify.cmake 在原有位置 include）
# ------------------------------------------------------------
# include() 不创建新作用域：父模块的变量、函数与目标在此直接可见；
# 本文件的内容按原顺序整段拆出，include 顺序即原定义顺序。
# ============================================================

    # ---- Win32 家族光标（GDI 上屏 / D3D11 GPU 上屏共用 Win32Host 宿主）：GetCursorInfo 读回 ----
    if (WIN32 AND (AURORA_BACKEND_WIN32 OR AURORA_BACKEND_D3D11))
        aurora_add_verify_probe(aurora_verify_win32_cursor "${_aurora_verify_dir}/win32_cursor_live_probe.cpp")
        list(APPEND _aurora_verify_targets aurora_verify_win32_cursor)
    endif ()

    # ---- Win32 UIA 无障碍桥（WM_GETOBJECT / provider 树 / pattern 暴露）----
    if (WIN32 AND (AURORA_BACKEND_WIN32 OR AURORA_BACKEND_D3D11))
        aurora_add_verify_probe(aurora_verify_win32_ua "${_aurora_verify_dir}/win32_ua_live_probe.cpp")
        # ObjectFromLresult（取回 provider）与 IID_* 符号来自 oleacc / uuid。
        target_link_libraries(aurora_verify_win32_ua PRIVATE oleacc)
        list(APPEND _aurora_verify_targets aurora_verify_win32_ua)
    endif ()

    # ---- Win32 IMM32 输入法桥（WM_IME_* → 组合事件 / 候选窗定位 / 双通道吞字纪律）----
    # 自动段覆盖「消息泵 + 派发 + 吞字纪律」；组合串注入（ImmSetCompositionStringW）在 TSF 型
    # 输入法（如微软拼音）下被拒，故 preedit/上屏为 best-effort SKIP，其验收交由 --interactive 人工段。
    # imm32 已随 aurora PUBLIC 链接，探针无需额外链接。
    if (WIN32 AND (AURORA_BACKEND_WIN32 OR AURORA_BACKEND_D3D11))
        aurora_add_verify_probe(aurora_verify_win32_ime "${_aurora_verify_dir}/win32_ime_live_probe.cpp")
        list(APPEND _aurora_verify_targets aurora_verify_win32_ime)
    endif ()

    # ---- Win32 OLE 拖入桥（RegisterDragDrop + IDropTarget 四态 / accept 回写 / 拖入入口）----
    # 自动段验收「宿主确实注册了 OLE 拖入目标」（重复注册返回 DRAGDROP_E_ALREADYREGISTERED）、
    # 能力位已翻、以及合成事件经真派发器得到 allowed 求交；跨进程会话本身（从资源管理器拖文件）
    # 只能由 --interactive 人工段核对，无头与无人工操作均无法产生 OS 会话。ole32 已随 aurora
    # PUBLIC 链接，探针无需额外链接。
    if (WIN32 AND (AURORA_BACKEND_WIN32 OR AURORA_BACKEND_D3D11))
        aurora_add_verify_probe(aurora_verify_win32_drag "${_aurora_verify_dir}/win32_drag_live_probe.cpp")
        list(APPEND _aurora_verify_targets aurora_verify_win32_drag)
    endif ()

    # ---- Win32 OS 级最近文档投影（`SHAddToRecentDocs` + Recent 目录撤销）----
    # 自动段以**独立取证**（探针自带 Recent 目录枚举 + `IShellLinkW` 目标解析）证明「投影后 OS 里
    # 真的出现条目、撤销后消失、重复投影不多投」，并核对桥的进程级投影记账与 store 不受投影影响；
    # 探针不建窗口，顺带覆盖无宿主进程的通路自举。用户关掉「最近使用的项目」（`Start_TrackDocs=0`）
    # 时 API 静默无操作，自动段如实以退出码 2 报环境不可用，不改判 PASS。
    # 记账观测口 `win32_recent_documents_projected_count()` 是库内部契约（src/aurora/window/detail/），
    # 故需 src 包含目录（口径同 csd/WASAPI 探针）；shell32 / ole32 已随 aurora PUBLIC 链接。
    if (WIN32 AND (AURORA_BACKEND_WIN32 OR AURORA_BACKEND_D3D11))
        aurora_add_verify_probe(aurora_verify_win32_recent_documents
                "${_aurora_verify_dir}/win32_recent_documents_live_probe.cpp")
        target_include_directories(aurora_verify_win32_recent_documents PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
        list(APPEND _aurora_verify_targets aurora_verify_win32_recent_documents)
    endif ()

    # ---- Win32 原生菜单栏（真实隐藏窗口 + CreateMenu/SetMenu 建树 + WM_COMMAND 回投）----
    # 自动段以**独立取证**（探针直接读 GetMenu/GetMenuItemCount/GetSubMenu 核对原生菜单层级，不读桥私有
    # 记账）证明「install 真在窗口上建出 HMENU、层级条数对齐」；逐终端项调桥的 on_command（消息泵正是
    # 转发到这里）验证「稳定 id 正确回到路由回调、空 id 不回投」；并覆盖重复 install 替换旧树、uninstall
    # 摘下菜单。无头 CI 走 utest_menu_bar_translate.cpp 的假后端，本探针补真实 Win32 那条接缝。
    if (WIN32 AND (AURORA_BACKEND_WIN32 OR AURORA_BACKEND_D3D11))
        aurora_add_verify_probe(aurora_verify_win32_menu_bar
                "${_aurora_verify_dir}/win32_menu_bar_live_probe.cpp")
        target_include_directories(aurora_verify_win32_menu_bar PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
        list(APPEND _aurora_verify_targets aurora_verify_win32_menu_bar)
    endif ()

    # ---- Win32 剪贴板富格式与惰性提供（CF_HDROP / CF_HTML / 自定义 MIME / WM_RENDERFORMAT）----
    # 自动段以**独立取证**（原生 OpenClipboard / GetClipboardData / DragQueryFileW /
    # EnumClipboardFormats）证明「库写的块系统真收得下」，并覆盖三件以 owner 窗口为投递目标的
    # 能力：惰性提供（注册后 provide 零次、原生请求触发一次）、变更监听（泵不到记 SKIP 而非 FAIL）、
    # 程序化清空。探针**自建窗口**——无 owner 窗口时这三件在平台层就不成立，建窗失败即环境不可用。
    # shell32（DragQueryFileW）已随 aurora PUBLIC 链接。
    if (WIN32 AND (AURORA_BACKEND_WIN32 OR AURORA_BACKEND_D3D11))
        aurora_add_verify_probe(aurora_verify_win32_clipboard "${_aurora_verify_dir}/win32_clipboard_live_probe.cpp")
        list(APPEND _aurora_verify_targets aurora_verify_win32_clipboard)
    endif ()

    # ---- Win32 文件对话框投递（真实 COM 对话框对象上的 `SetFileName` / `SetDefaultExtension` /
    # `SetFolder`）：自动段以**独立取证**（探针直接读 OS 自己的 `GetFileName` / 日志与 `GetFolder`
    # 回读值，不读库内折算结果自证）证明「`Options` 的建议名、缺省扩展名与初始目录确实被 shell
    # 记下」——含正斜杠归一（解析名 API 不接受 `C:/...`）、前导点削除（OS 侧无扩展名 getter，故该格
    # 由确认后的 `GetResult` 路径末段机判，否则落成 `name..txt` 就是没削点）、非 ASCII 名逐字节往返、
    # 不可解析目录走降级并留一条可归因 WARN。自动段不调 `Show()`（不弹框、不等用户），故不进 CTest；
    # `屏幕上看得见预填的那一行` 交 --interactive 人工段。
    # 投递函数是库内部接缝（src/aurora/app/detail/，口径同 csd/WASAPI/最近文档探针），故需 src 包含目录；
    # shell32 / ole32 已随 aurora PUBLIC 链接。
    if (WIN32 AND (AURORA_BACKEND_WIN32 OR AURORA_BACKEND_D3D11))
        aurora_add_verify_probe(aurora_verify_win32_file_dialog
                "${_aurora_verify_dir}/win32_file_dialog_live_probe.cpp")
        target_include_directories(aurora_verify_win32_file_dialog PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
        list(APPEND _aurora_verify_targets aurora_verify_win32_file_dialog)
    endif ()

    # ---- Win32 OS 级全局热键（真实窗口 + 隐藏消息窗口接 WM_HOTKEY；「应用无焦点也触发」+ 排空语义）----
    # 自动段验收注册表 API 面（enabled / add / 判重 / 无效主键 / remove / clear / drain / 注入降级）；
    # 「OS 真把按键投到本进程」靠 --interactive 人工段（把焦点切到别的进程再按）。
    if (WIN32 AND (AURORA_BACKEND_WIN32 OR AURORA_BACKEND_D3D11))
        aurora_add_verify_probe(aurora_verify_win32_os_hotkey "${_aurora_verify_dir}/win32_os_hotkey_live_probe.cpp")
        list(APPEND _aurora_verify_targets aurora_verify_win32_os_hotkey)
    endif ()

    # ---- Win32 WM_SYSKEY* 派发链（Alt 组合与常规键同路，消费即止 / 未消费回落 DefWindowProc）----
    # 自动段向真实宿主窗口同步注入 WM_SYSKEYDOWN/UP，核对 (i) Alt 组合进派发链且修饰位带 Alt、
    # (ii) Alt 自身与 F10 只推进态不派发、(iii) 消费与非消费两种返回值分岔；Alt+F4 的
    # 「消费则不关窗」是否定性断言，只能目视，故留 --interactive 人工段。
    if (WIN32 AND (AURORA_BACKEND_WIN32 OR AURORA_BACKEND_D3D11))
        aurora_add_verify_probe(aurora_verify_win32_syskey "${_aurora_verify_dir}/win32_syskey_live_probe.cpp")
        list(APPEND _aurora_verify_targets aurora_verify_win32_syskey)
    endif ()

    # ---- Win32 DPI 缩放单点真值源（scale 成员 + to_physical / to_logical 唯二换算点）----
    # 自动段覆盖 set_size 往返、WM_SIZE 后帧/逻辑/scale 三方同源、鼠标 dp 映射、
    # WM_GETMINMAXINFO 与 set_size 同换算。本机 100% DPI 时五条判据恒真，如实以退出码 3 记 SKIP。
    if (WIN32 AND (AURORA_BACKEND_WIN32 OR AURORA_BACKEND_D3D11))
        aurora_add_verify_probe(aurora_verify_win32_dpi "${_aurora_verify_dir}/win32_dpi_live_probe.cpp")
        list(APPEND _aurora_verify_targets aurora_verify_win32_dpi)
    endif ()

    # ---- 主键盘 Insert 键码（`KeyCode::Insert`）----
    # 自动段只做通道覆盖（注入的 VK_INSERT 是否译成 KeyCode::Insert），真验收在人工段：
    # 真前台按一次物理 Insert，断言 Down/Up 成对且总数为二。锁屏 / 未按键记 PENDING MANUAL（退出码 3），
    # 不记 PASS —— 用注入冒充真按键会让本条判据恒真。
    if (WIN32 AND (AURORA_BACKEND_WIN32 OR AURORA_BACKEND_D3D11))
        aurora_add_verify_probe(aurora_verify_win32_insert_key "${_aurora_verify_dir}/win32_insert_key_live_probe.cpp")
        list(APPEND _aurora_verify_targets aurora_verify_win32_insert_key)
    endif ()

    # ---- Win32 程序化窗控四槽（GDI / D3D11 共用 Win32Host 宿主）：minimize / toggle_maximize /
    # set_window_mode / set_fullscreen 公共入口真接线 ----
    # 自动段以 OS 实值独立取证（IsIconic / IsZoomed / GetWindowRect，不读库内状态自证）：
    # 四请求真的落到窗口、应用级快照与 set_on_window_mode 回调同链上报、目标态连调不翻转、
    # 全屏档为「可查询的不支持」（矩形不动 + 恰一条 WARN + 能力位 false）。三档装饰
    # （Default / Borderless / Frameless）逐条重跑，覆盖应用自绘标题栏的缺口暴露档。
    # 无头 CI 建不了真窗口，故不进 CTest；任务栏动画与 Borderless 观感交 --interactive 人工段。
    if (WIN32 AND (AURORA_BACKEND_WIN32 OR AURORA_BACKEND_D3D11))
        aurora_add_verify_probe(aurora_verify_win32_window_mode
                "${_aurora_verify_dir}/win32_window_mode_live_probe.cpp")
        list(APPEND _aurora_verify_targets aurora_verify_win32_window_mode)
    endif ()

