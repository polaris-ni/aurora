# ============================================================
# AuroraVerifyGraphics.cmake — GLFW / GPU / CSD / Wayland 真机验收探针（由 AuroraVerify.cmake 在原有位置 include）
# ------------------------------------------------------------
# include() 不创建新作用域：父模块的变量、函数与目标在此直接可见；
# 本文件的内容按原顺序整段拆出，include 顺序即原定义顺序。
# ============================================================

    # ---- GLFW 光标（跨平台真实窗口）：GLFW 无光标查询 API → 自动能力核对 + 人工目视（--interactive）----
    if (AURORA_BACKEND_GLFW)
        aurora_add_verify_probe(aurora_verify_glfw_cursor "${_aurora_verify_dir}/glfw_cursor_live_probe.cpp")
        list(APPEND _aurora_verify_targets aurora_verify_glfw_cursor)

    # ---- GLFW DPI 缩放上报（跨平台真实窗口）：接线/换算自动核对 + 跨屏拖动人工验收 ----
    # 自动段验「回调通道接通 + frame/逻辑/scale 三者同源」（任何 DPI 环境均可证伪）；
    # 跨屏拖动触发 content scale 变更只能由人操作，故人工段未做记 PENDING MANUAL（退出码 3）。
    aurora_add_verify_probe(aurora_verify_glfw_dpi "${_aurora_verify_dir}/glfw_dpi_live_probe.cpp")
    list(APPEND _aurora_verify_targets aurora_verify_glfw_dpi)

    # ---- GLFW 程序化窗控全屏（跨平台真实窗口）：`set_fullscreen` 的 borderless 铺满真接线验收 ——
    # 主段独立观测窗口几何（Linux：Xlib + glfwGetX11Display；Windows：HWND + Monitor API；macOS
    # 降级 NOTE）比对 GLFW 显示器视口，确认覆盖整屏（±2px）；应用级快照收敛 FullScreen、零 WARN；
    # 退出几何还原。无头 CI 建不了真实窗口，故不进 CTest。构建须 -DAURORA_BACKEND_GLFW=ON。
    aurora_add_verify_probe(aurora_verify_glfw_window_mode "${_aurora_verify_dir}/glfw_window_mode_live_probe.cpp")
    list(APPEND _aurora_verify_targets aurora_verify_glfw_window_mode)

    # ---- GLFW GPU 特性（跨平台真实窗口）：常驻流式纹理与 GPU 层缓存真机核对 ----
    # 自动段核对能力位/契约位/流式逐版本像素/层缓存跨帧持久性；--interactive 人工目视。
    # GPU 通道随 GLFW 后端恒编入，无独立开关。
    aurora_add_verify_probe(aurora_verify_glfw_gpu_features "${_aurora_verify_dir}/glfw_gpu_features_live_probe.cpp")
    list(APPEND _aurora_verify_targets aurora_verify_glfw_gpu_features)
    endif ()

    # ---- Win32 wgpu GPU 栅格（真实窗口 + 离屏直驱）：宿主装配 / 能力契约 / 流式逐版本像素 /
    # 层缓存跨帧持久性 / 平台 present 多帧上屏。需 WGPU 通道编译进库（AURORA_BACKEND_GPU_WGPU）。
    if (WIN32 AND AURORA_BACKEND_GPU_WGPU AND AURORA_BACKEND_WIN32)
        aurora_add_verify_probe(aurora_verify_win32_wgpu "${_aurora_verify_dir}/win32_wgpu_live_probe.cpp")
        list(APPEND _aurora_verify_targets aurora_verify_win32_wgpu)
    endif ()

    # ---- X11 客户端自绘装饰（真实 X server）：ClientSide 撤 WM 口沿后标题栏带真绘出 +
    # content_inset 上报 + Auto/Frameless 零入侵口径。像素判据需 DEBUG 构建（data() 暴露帧缓冲）。
    if (AURORA_BACKEND_X11 AND AURORA_ENABLE_DEBUG)
        aurora_add_verify_probe(aurora_verify_x11_csd "${_aurora_verify_dir}/x11_csd_live_probe.cpp")
        list(APPEND _aurora_verify_targets aurora_verify_x11_csd)
    endif ()

    # ---- Win32 客户端自绘装饰（真实桌面）：WM_NCCALCSIZE 吞框几何 + WM_NCHITTEST 逐点热区
    # 回归（SendMessage 直报，不依赖抓屏）+ DEBUG data() 像素判据（AdwaitaDark 栏带/hover/press
    # 分层/零入侵）+ 释放触发与拖离取消 + 降级归零 + 热更 + 最大化触发与 rcWork 几何。
    # 像素判据需 DEBUG 构建（data() 暴露帧缓冲）；期望值取库内共享层同一份函数
    # （src/aurora/window/detail/csd_*.h），故需 src 包含目录（同 WASAPI/ALSA 探针先例）。
    if (WIN32 AND AURORA_BACKEND_WIN32 AND AURORA_ENABLE_DEBUG)
        aurora_add_verify_probe(aurora_verify_win32_csd "${_aurora_verify_dir}/win32_csd_live_probe.cpp")
        target_include_directories(aurora_verify_win32_csd PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
        list(APPEND _aurora_verify_targets aurora_verify_win32_csd)
    endif ()

    # ---- X11 wgpu GPU 栅格（Linux 真实窗口 + 离屏直驱，WSLg vGPU 可验）：与 Win32 探针同段结构，
    # 宿主动态类型为 WgpuX11Surface，另加 XGetImage 截图落盘物证。需 WGPU+X11 通道编译进库。
    if (AURORA_BACKEND_GPU_WGPU AND AURORA_BACKEND_X11)
        aurora_add_verify_probe(aurora_verify_x11_wgpu "${_aurora_verify_dir}/x11_wgpu_live_probe.cpp")
        list(APPEND _aurora_verify_targets aurora_verify_x11_wgpu)
    endif ()

    # ---- Wayland 光标（Linux/Wayland 真实窗口）：客户端主题光标提交物证 + 人工目视 ----
    # Wayland 无「屏幕当前光标」读回 API（不同于 Win32 GetCursorInfo / X11 XFIXES），故自动段判据
    # 落在「本端向合成器提交了什么」（主题命中名/位图尺寸/热点/buffer 身份/提交次数）。
    if (AURORA_BACKEND_WAYLAND)
        aurora_add_verify_probe(aurora_verify_wayland_cursor "${_aurora_verify_dir}/wayland_cursor_live_probe.cpp")
        list(APPEND _aurora_verify_targets aurora_verify_wayland_cursor)
    endif ()

    # ---- Wayland 窗口尺寸提议（真实合成器）：set_size 经 xdg_toplevel min/max 提议，
    # configure 落地后 size() 才变；set_position 如实 no-op。自动段全自动，故不进 CTest
    # （建真实窗口，且尺寸提议会改变用户桌面上的窗口几何）。
    if (AURORA_BACKEND_WAYLAND)
        aurora_add_verify_probe(aurora_verify_wayland_geometry "${_aurora_verify_dir}/wayland_geometry_live_probe.cpp")
        list(APPEND _aurora_verify_targets aurora_verify_wayland_geometry)
    endif ()

    # ---- Wayland text-input-unstable-v3 输入法桥（manager 绑定 / enter-enable 判据 / 组合事件）----
    # 合成器未发布 v3（WSLg Weston 常态）时自动段验收「优雅降级」；manager 在场时逐条断言
    # enable/disable/去重。preedit/上屏内容段交 --interactive（需合成器侧输入法进程）。
    # 依赖构建期代码生成门 AURORA_HAVE_WL_TEXT_INPUT（wayland-protocols 的 v3 XML）。
    if (AURORA_BACKEND_WAYLAND)
        aurora_add_verify_probe(aurora_verify_wayland_ime "${_aurora_verify_dir}/wayland_ime_live_probe.cpp")
        list(APPEND _aurora_verify_targets aurora_verify_wayland_ime)
    endif ()

    # ---- Wayland wl_data_device 系统拖放桥（拖入四态 + 拖出终态）----
    # 自动段跑在**进程内 mock 合成器**上（服务端自建 wl_display + wl_compositor / wl_seat /
    # wl_data_device_manager 三段，客户端经 socketpair 连上，走真实 wl_data_device 协议报文）。
    # 为何 mock：Wayland 没有客户端指针传送 API，「把指针泊进本窗口」无人值守做不到（X11 侧
    # 同一约束的表现见 x11_drag_live_probe）。冒烟腿（有 WAYLAND_DISPLAY 时建真实
    # WaylandSurface 泵帧）与 --interactive 人工段补「真实合成器上装得上」的覆盖。
    # 依赖 wayland-server 开发包（aurora 只链 wayland-client）：命中才定义目标。
    if (AURORA_BACKEND_WAYLAND)
        find_package(PkgConfig REQUIRED)
        pkg_check_modules(AURORA_WAYLAND_SERVER QUIET wayland-server)
        if (AURORA_WAYLAND_SERVER_FOUND)
            aurora_add_verify_probe(aurora_verify_wayland_drag "${_aurora_verify_dir}/wayland_drag_live_probe.cpp")
            # 探针直连库内部头（`window/detail/wayland_drag.h` 的桥面与 `system_drag_translate.h`
            # 的折算层不在公共 API，验收的是内部接线本身；口径同 csd/WASAPI/ALSA 探针）。
            target_include_directories(aurora_verify_wayland_drag PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
            target_include_directories(aurora_verify_wayland_drag PRIVATE
                    ${AURORA_WAYLAND_SERVER_INCLUDE_DIRS})
            target_link_libraries(aurora_verify_wayland_drag PRIVATE ${AURORA_WAYLAND_SERVER_LIBRARIES})
            list(APPEND _aurora_verify_targets aurora_verify_wayland_drag)
        else ()
            aurora_log("aurora_verify_wayland_drag skipped: wayland-server not found (pkg-config)")
        endif ()
    endif ()

    # ---- Wayland wgpu GPU 栅格（Linux 真实窗口 + 离屏直驱，WSLg Weston 可验）：与 X11 探针同段
    # 结构，宿主动态类型为 WgpuWaylandSurface（WaylandOptions+GpuWgpu 直达）；Wayland 无抓屏
    # 原语故无截图项，装饰归属由 --interactive 人工目视核对。需 WGPU+WAYLAND 通道编译进库。
    if (AURORA_BACKEND_GPU_WGPU AND AURORA_BACKEND_WAYLAND)
        aurora_add_verify_probe(aurora_verify_wayland_wgpu "${_aurora_verify_dir}/wayland_wgpu_live_probe.cpp")
        list(APPEND _aurora_verify_targets aurora_verify_wayland_wgpu)
    endif ()
