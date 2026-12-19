# ============================================================
# AuroraVerifyDesktop.cmake — 桌面外壳与 X11 真机验收探针（由 AuroraVerify.cmake 在原有位置 include）
# ------------------------------------------------------------
# include() 不创建新作用域：父模块的变量、函数与目标在此直接可见；
# 本文件的内容按原顺序整段拆出，include 顺序即原定义顺序。
# ============================================================

    # ---- 链路态（ConnectivityMonitor）：真实路由 / 接口表上的三档读数 ----
    # 与后端无关：Windows 走 `IpHelper`、Linux 走 `LinkFiles`、其余构建如实回 `None`（退出码 2）。
    # 三段式（拔线 / 恢复）由 `--expect auto|offline|online` 分段驱动，自动段不需要人工动作。
    aurora_add_verify_probe(aurora_verify_net_connectivity "${_aurora_verify_dir}/net_connectivity_live_probe.cpp")
    list(APPEND _aurora_verify_targets aurora_verify_net_connectivity)

    # ---- 桌面外壳集成四枚（Windows / Linux / macOS 的用户级数据库 + 打印会话）----
    # 只验公共 API；判据全部走**独立取证**（PDF 交叉引用与 zlib 流自行解析、注册表 / mimeapps.list /
    # autostart 目录直接读），不复用库内折算结果自证。能力位为 false 的构建按退出码 2 报环境不可用。
    # 写入一律落在用户级（HKCU / XDG 用户目录），结束前把基线逐字节还原；不触碰 HKLM、不抢默认处理程序。
    if (WIN32 OR LINUX OR APPLE)
        aurora_add_verify_probe(aurora_verify_document_output
                "${_aurora_verify_dir}/document_output_live_probe.cpp")
        list(APPEND _aurora_verify_targets aurora_verify_document_output)

        aurora_add_verify_probe(aurora_verify_url_scheme "${_aurora_verify_dir}/url_scheme_live_probe.cpp")
        list(APPEND _aurora_verify_targets aurora_verify_url_scheme)

        aurora_add_verify_probe(aurora_verify_file_association
                "${_aurora_verify_dir}/file_association_live_probe.cpp")
        list(APPEND _aurora_verify_targets aurora_verify_file_association)

        aurora_add_verify_probe(aurora_verify_run_at_login "${_aurora_verify_dir}/run_at_login_live_probe.cpp")
        list(APPEND _aurora_verify_targets aurora_verify_run_at_login)
    endif ()

    # ---- X11 光标（Linux/BSD 桌面）：XFIXES 读回屏幕上真实显示的光标 ----
    if (AURORA_BACKEND_X11)
        aurora_add_verify_probe(aurora_verify_x11_cursor "${_aurora_verify_dir}/x11_cursor_live_probe.cpp")
        list(APPEND _aurora_verify_targets aurora_verify_x11_cursor)
    endif ()

    # ---- X11 缩放上报 + 窗口几何（真实 X server）：运行期改根窗口 Xft.dpi → scale_factor
    # 跟随、on_scale_changed 触发重绘；set_size / set_position → 独立 Xlib 观测窗口真实改变。
    # 自动段全自动（无需人工段），故不进 CTest：建真实窗口且会改动会话级 RESOURCE_MANAGER。
    if (AURORA_BACKEND_X11)
        aurora_add_verify_probe(aurora_verify_x11_geometry "${_aurora_verify_dir}/x11_geometry_live_probe.cpp")
        list(APPEND _aurora_verify_targets aurora_verify_x11_geometry)

    # ---- X11 程序化窗控全屏（真实 X server + 运行中的 WM）：`set_fullscreen` 真接线验收 ——
    # 独立取证窗口属性 `_NET_WM_STATE` 含 `_NET_WM_STATE_FULLSCREEN` 原子（WM 已受理）、应用级快照
    # 收敛 `FullScreen`、零 WARN；退出原子移除且几何还原。无头 CI 建不了真实 X server、也发不出
    # 「WM 把窗口铺满显示器」这一事实，故不进 CTest。几何覆盖因 X11 后端未链 XRandr，多显示器下
    # 降级为 NOTE，原子判据为绑定证据。构建须 -DAURORA_BACKEND_X11=ON。
    aurora_add_verify_probe(aurora_verify_x11_window_mode "${_aurora_verify_dir}/x11_window_mode_live_probe.cpp")
    list(APPEND _aurora_verify_targets aurora_verify_x11_window_mode)
    endif ()

    # ---- X11 Xdnd 拖入 / 拖出桥（真实 X 服务器）：`XdndAware` 广告 + 四态派发 + 动作协商 +
    # selection round-trip 取数 + 拖出 grab/`XdndSelection` 所有权/消息序列。自动段以「本窗口
    # 自拖放」完成全链路无人值守验收（要约 → 数据往返 → 终态 Succeeded/Copy），跨进程会话
    # （从文件管理器拖文件）交 --interactive 人工段。
    if (AURORA_BACKEND_X11)
        aurora_add_verify_probe(aurora_verify_x11_drag "${_aurora_verify_dir}/x11_drag_live_probe.cpp")
        list(APPEND _aurora_verify_targets aurora_verify_x11_drag)
    endif ()

    # ---- X11 XIM 输入法桥（风格协商 / PreeditCallbacks 回调 / IC 焦点宣告 / 候选窗锚点）----
    # 自动段验收协商与焦点接线（不要求本机装输入法；无 XIM 服务器按合法降级 SKIP）；
    # preedit/上屏内容段交 --interactive 人工（需真实 XIM 进程驱动组合）。
    if (AURORA_BACKEND_X11)
        aurora_add_verify_probe(aurora_verify_x11_ime "${_aurora_verify_dir}/x11_ime_live_probe.cpp")
        list(APPEND _aurora_verify_targets aurora_verify_x11_ime)
    endif ()

    # ---- Linux XDG 跨平台系统通知（libnotify.so.4 → libdbus-1.so.3 → notify-send 三级运行时降级）----
    # 自动段验收 API 面（last_notification 往返 / 三档紧急度 / 去重 / recording 注入 / 激活回调注入 /
    # pump_events 安全）；「屏幕真的出现气泡」与「点击触发回调」靠 --interactive 人工段。本探针仅
    # 在桌面 Linux 可构建（含 #error 守卫），WSLg/Weston 下经 XDG 桌面通知服务可验。
    if (AURORA_BACKEND_X11 OR AURORA_BACKEND_WAYLAND)
        aurora_add_verify_probe(aurora_verify_linux_notification "${_aurora_verify_dir}/linux_notification_live_probe.cpp")
        list(APPEND _aurora_verify_targets aurora_verify_linux_notification)
    endif ()
