#pragma once
#include "aurora/core/platform.h"

// X11/Xlib Surface（ARCHITECTURE.md §8.4）：Linux 桌面原生窗口后端，零三方依赖（仅 libX11）。
// 仅在 defined(AURORA_PLATFORM_LINUX) && !defined(AURORA_PLATFORM_ANDROID) && AURORA_BACKEND_X11 时提供；
// Wayland 会话下经 XWayland 无缝显示（DISPLAY 由 compositor 提供）。
// Xlib 依赖：Debian/Ubuntu `apt install libx11-dev`；Fedora `dnf install libX11-devel`。
//
// 设计要点：
// - pimpl 隔离：公共头不含 <X11/Xlib.h>，避免 X11 宏（None/Bool/Status…）污染消费者；
//   全部平台逻辑在 src/aurora/window/x11_surface.cpp。
// - 上屏路径：软件 Painter RGBA 帧缓冲 → 按 Visual 掩码 CPU swizzle 到 X 原生像素序
//   （常见 BGRX）→ XPutImage 全量 blit（对齐 Win32Surface 的 swizzle+BitBlt 策略）。
// - 事件翻译：ButtonPress/MotionNotify → MouseEvent；Button4/5 → ScrollEvent；
//   KeyPress/Release → KeyEvent（keysym → KeyCode）；Xutf8LookupString（XIM）→ TextInputEvent；
//   ClientMessage(WM_DELETE_WINDOW) → should_close；FocusIn/Out + Map/Unmap → WindowState。
// - 帧循环：wait_events 经 poll(2) 阻塞在 X 连接 fd + 自唤醒管道；request_wake 线程安全。
// - 构造不抛异常：连接失败（无 DISPLAY/纯 TTY）时 is_available() 为 false，
//   工厂据此返回 Result 错误（错误归属调用方，AI 可枚举）。

#if defined(AURORA_PLATFORM_LINUX) && !defined(AURORA_PLATFORM_ANDROID) && defined(AURORA_BACKEND_X11)

#include <memory>
#include <string>

#include "aurora/window/surface.h"

namespace aurora {

/// @brief X11/Xlib 后端：软件 Painter 帧缓冲经 XPutImage 上屏，Xlib 事件翻译为 aurora `Event`。
///
/// 一帧生命周期与其他后端一致：`begin_frame` → `painter()` 绘制 → `present`。
/// 窗口样式（置顶/无边框/尺寸限制）经 EWMH/_MOTIF_WM_HINTS/XSizeHints 映射。
/// @note Thread: main-thread only（request_wake 除外，线程安全）
class X11Surface final : public Surface {
  public:
    /// @brief 构造（X 连接 + 窗口创建）：三参重载以默认窗口样式转发到五参重载；不抛异常。
    /// @param w 窗口初始宽度（逻辑像素）。
    /// @param h 窗口初始高度（逻辑像素）。
    /// @param title 窗口标题（UTF-8）。
    X11Surface(int w, int h, const std::string &title) : X11Surface(w, h, title, WindowStyleOptions{}) {}
    /// @brief 完整构造：连接 X 服务器（`XOpenDisplay`）并创建窗口，样式经 EWMH/_MOTIF_WM_HINTS/XSizeHints 映射。
    /// 失败（无 DISPLAY/纯 TTY）不抛异常，`is_available()` 为 false，由工厂转为 Result 错误。
    /// @param w 窗口初始宽度（逻辑像素）。
    /// @param h 窗口初始高度（逻辑像素）。
    /// @param title 窗口标题（UTF-8）。
    /// @param style 窗口样式选项（置顶/无边框/尺寸限制等）。
    /// @param visibility 初始可见性（Normal/Hidden 等）。
    X11Surface(int w, int h, const std::string &title, const WindowStyleOptions &style,
               WindowVisibility visibility = WindowVisibility::Normal);
    /// @brief 析构：销毁窗口、关闭 X 连接、释放 XImage/光标/IM 资源并关闭自唤醒管道。
    ~X11Surface() override;

    /// @brief 禁用拷贝构造：持有唯一 X 连接/窗口资源，拷贝会产生双重所有者。
    X11Surface(const X11Surface &) = delete;
    /// @brief 禁用拷贝赋值：同拷贝构造，唯一 X 资源不可复制。
    /// @return 已删除重载，不存在实际返回路径。
    X11Surface &operator=(const X11Surface &) = delete;
    /// @brief 禁用移动：连接/窗口生命周期与对象同寿，资源无「移交给新属主」的语义。
    X11Surface(X11Surface &&) = delete;
    X11Surface &operator=(X11Surface &&) = delete;

    /// @brief X 连接与窗口是否创建成功（无 DISPLAY/纯 TTY 环境为 false）。
    /// 工厂 `create_window(X11Options)` 据此返回 `Result` 错误而非崩溃。
    /// @return X 连接与窗口均就绪为 true，否则 false。
    [[nodiscard]] auto is_available() const -> bool;

    /// @brief 开始一帧：清空上帧残留脏区，按真实窗口几何（XGetGeometry）对齐 Painter 缓冲并预铺浅色底色。
    /// @param width 窗口逻辑宽（dp；×scale 得物理宽，非正时回落窗口实测）。
    /// @param height 窗口逻辑高（dp）。
    /// @return 恒返回 true（尺寸非法按 1px 兜底，无失败路径）。
    [[nodiscard]] auto begin_frame(int width, int height) -> Result<bool> override;
    /// @brief 取软件绘制器：Painter 持有本帧 RGBA 缓冲，供上层组件 CPU 绘制。
    /// @return 内部 Painter 的引用（生命周期与本对象一致）。
    [[nodiscard]] auto painter() -> Painter & override;
    /// @brief 上屏当前帧：RGBA 帧缓冲按 Visual 掩码 CPU swizzle 到 X 原生像素序后 `XPutImage`。
    /// 脏区非空时仅 blit 脏矩形（一次性消费）；成功上屏计入 `frame_count()`。
    /// @return 恒返回 true（未连接/缓冲未就绪时静默跳过本次上屏，不报错）。
    [[nodiscard]] auto present() -> Result<bool> override;
    /// @brief 当前帧像素（设备像素缓冲，RGBA）：DEBUG 下覆写返回 Painter 缓冲；
    /// Release（未开 `AURORA_ENABLE_DEBUG`）回落基类默认值 nullptr，使 `save_snapshot` 返回 disabled。
    /// @return 当前帧 RGBA 像素首指针；Release 构建返回 nullptr。
    [[nodiscard]] auto data() const -> const std::uint8_t * override;
    /// @brief 帧缓冲物理像素尺寸：X11 painter 按 DPI 物理分辨率分配（`begin` 的逻辑 dp × scale），
    /// 故返回 painter 缓冲像素尺寸而非逻辑 `size()`——缩放比≠1 时二者不同，漏覆写会让
    /// `save_snapshot` 写出的 PNG 宽高与像素数据错位、像素读回只取到缓冲左上角一块。
    /// @return Painter 帧缓冲的物理像素尺寸；缓冲未分配时回退逻辑尺寸 × scale。
    [[nodiscard]] auto framebuffer_size() const -> Size override;
    /// @brief 真实窗口截图：`XGetImage` 抓窗口 → 按 Visual 掩码提取 RGBA → `write_png`。
    /// 覆写基类默认（unsupported）；Release（未开 `AURORA_ENABLE_DEBUG`）回落 unsupported 错误。
    /// @param path 输出 PNG 文件路径。
    /// @return 抓取并写盘成功返回 true；失败或 Release 下返回错误 Result。
    [[nodiscard]] auto capture_window(const std::string &path) -> Result<bool> override;
    /// @brief 窗口当前逻辑尺寸（转发 Impl 缓存的窗口几何）。
    /// @return 窗口尺寸（设备无关像素）。
    [[nodiscard]] auto size() const -> Size override;
    /// @brief 窗口客户区左上角的屏幕位置（`XTranslateCoordinates` → 根窗口，物理像素）。
    /// @return 屏幕坐标（物理像素）；未连接或窗口已销毁时返回 (0,0)。
    [[nodiscard]] auto position() const -> Point override;
    /// @brief 程序化移动窗口到屏幕坐标（`XMoveWindow`，物理像素，与 GLFW / Win32 同口径）。
    /// @param p 目标客户区左上角坐标（物理像素，几何快照直接下发，不做 scale 换算）。
    auto set_position(Point p) -> void override;
    /// @brief 程序化设置窗口客户区尺寸（`XResizeWindow`，逻辑 dp → 物理像素经本后端唯一 scale 真值点换算）。
    /// 服务端装饰（SSD）下即客户区尺寸，WM 另行加框；客户端装饰（CSD）下窗口矩形即内容矩形。
    /// 与 GLFW 同口径接收逻辑 dp（几何恢复按当前 `scale_factor` 折回后下发）。
    /// @param s 目标客户区尺寸（设备无关像素）。
    auto set_size(Size s) -> void override;
    /// @brief 已呈现帧数：每次 `present()` 真正 `XPutImage` 上屏自增（与 Win32 同口径）。
    /// @return 迄今真正上屏的帧数。
    [[nodiscard]] auto frame_count() const -> int override;
    /// @brief begin_frame 铺的浅色底色（与 begin_frame 内 fill_rect 同色）：供脏区裁剪重绘重铺底色。
    /// @return 底色 RGBA（245,245,247,255，与通用默认一致）。
    [[nodiscard]] auto clear_color() const -> Color override { return Color{245, 245, 247, 255}; }
    /// @brief 像素密度：解析 X 资源 `Xft.dpi`（dpi/96），无声明时 1.0。
    /// 运行期根窗口 `RESOURCE_MANAGER`（`PropertyNotify`）变化后重读并上报
    /// `set_scale_change_handler` 注册的回调，使跨屏 / 系统缩放切换后 UI 自动跟随。
    /// @return DPI 缩放因子，1.0 表示无缩放。
    [[nodiscard]] auto scale_factor() const -> float override;
    /// @brief 是否已收到关闭窗口请求：`ClientMessage(WM_DELETE_WINDOW)` 置位。
    /// @return 收到关闭请求为 true，主循环据此退出。
    [[nodiscard]] auto should_close() const -> bool override;
    /// @brief 运行期显隐：`XMapWindow` / `XUnmapWindow`。同值不重发 X 请求（幂等）。
    /// @param on true 映射窗口，false 撤销映射。
    auto set_visible(bool on) -> void override;
    /// @brief 当前是否映射在屏（读回 `XGetWindowAttributes.map_state == IsViewable`）。
    /// @return 映射且可见为 true；未映射或被上级遮挡为 false。
    [[nodiscard]] auto is_visible() const -> bool override;
    /// @brief 运行期置顶：发 EWMH `_NET_WM_STATE_ABOVE` 客户机消息（ADD / REMOVE）。
    ///
    /// 与建窗期 `style.always_on_top` 的 `XChangeProperty(PropModeAppend)` 不同——后者只反映
    /// 建窗意图，WM 不据此调整层序。WM 可拒绝该请求，读回以属性实值为准。
    /// @param on true 置顶，false 取消置顶。
    auto set_always_on_top(bool on) -> void override;
    /// @brief 当前是否置顶（读回窗口 `_NET_WM_STATE` 属性中的 `_NET_WM_STATE_ABOVE`）。
    /// @return 属性含该状态为 true；WM 未受理或窗口失效为 false。
    [[nodiscard]] auto is_always_on_top() const -> bool override;
    /// @brief 程序化设定几何态（幂等）：EWMH `_NET_WM_STATE` ADD / REMOVE 目标态请求
    /// （取代 CSD 钮的 TOGGLE 切换语义）；`Minimized` 走 `XIconifyWindow`。
    /// @param m 目标几何态。
    auto set_window_mode(WindowMode m) -> void override;
    /// @brief 程序化设置全屏：转发 `set_window_mode(FullScreen / Normal)`。
    ///
    /// X11 的 `FullScreen` 经 EWMH `_NET_WM_STATE_FULLSCREEN` 原子交给 WM 接管（含进出全屏的
    /// 几何还原），`set_fullscreen` 与 `set_window_mode(FullScreen)` 同源，幂等。
    /// @param on true 进入全屏，false 还原到进入前几何（由 WM 完成）。
    auto set_fullscreen(bool on) -> void override;
    /// @brief 程序化最小化：转发 `set_window_mode(Minimized)`（`XIconifyWindow` 经 WM 收走窗口）。
    ///
    /// 与 CSD 最小化钮同源；幂等由 WM 受理态保证。还原腿依赖 OS（任务栏/WM 还原），本库不另存
    /// 最小化意图——`set_window_mode(Normal)` / `toggle_maximize()` 落到 WM 的「去 iconic」请求。
    auto minimize() -> void override;
    /// @brief 程序化切换最大化：按当前 `d.mode` 调 `set/unset_maximized`（EWMH
    ///        `_NET_WM_STATE_MAXIMIZED_*` 原子目标态请求，与 CSD 钮 `csd_toggle_maximize` 同源）。
    ///
    /// 直算目标态（Normal <-> Maximized），不做「读当前再补一次翻转」——异步 WM 下后者次序不可靠。
    /// 幂等由 `set_window_mode` 保证。
    auto toggle_maximize() -> void override;
    /// @brief 撤销本后端的关闭请求（关闭闸门否决时调用）：`WM_DELETE_WINDOW` 与 CSD 关闭钮
    ///        置的位可清（ICCCM 语义下客户端本就可以不销毁窗口）；`DestroyNotify` 置的位
    ///        **拒绝清**（XID 已失效，清位会造出收不掉的僵尸宿主并触发 BadWindow）。
    auto cancel_close() -> void override;
    /// @brief 程序化请求关闭：向本窗口发送 `WM_DELETE_WINDOW` ClientMessage（与 OS 关闭钮同路径，
    ///        由事件泵置位 `close_requested`，等效于用户点 ×）；未连接或窗口已销毁时忽略。
    auto close() -> void override;
    /// @brief 非阻塞抽取并派发 X 队列中的全部事件（翻译为 aurora `Event` 后上抛）。
    auto poll_platform_events() -> void override;
    /// @brief 阻塞等待 X 事件/唤醒/超时：poll(2) 于 X 连接 fd + 自唤醒管道。
    /// @param timeout_ms 最长等待毫秒数；负值表示无限等待，0 表示立即返回。
    auto wait_events(double timeout_ms) -> void override;
    /// @brief 跨线程唤醒主循环（线程安全）：向自唤醒管道写 1 字节打断 wait_events。
    auto request_wake() -> void override;
    /// @brief 安装宿主注入的「附加事件源」（WebView 引擎的 GLib 主上下文 fd 并入 poll 集）。
    /// @param watches 待监听 fd 集的提供者（传空撤销）。
    /// @param pump fd 就绪后的推进函数（传空撤销）。
    auto set_extra_event_source(std::function<std::vector<Surface::ExtraWatch>()> watches, std::function<void()> pump)
        -> void override;

    /// @brief 增量上屏脏区（设备坐标）：非空时 present() 仅 swizzle+XPutImage 脏矩形，
    /// 而非整窗（对齐 Win32Surface 的增量 blit 策略）；脏区一次性消费。
    /// @param device_rects 本帧脏矩形列表（设备坐标），空表示全量 blit。
    auto set_present_dirty(const std::vector<Rect> &device_rects) -> void override;

    /// @brief 事件处理器：Xlib 事件翻译为 aurora `Event` 后上抛，由 Application 统一派发。
    /// @param h 事件回调，接收翻译后的归一化事件。
    auto set_event_handler(const EventHandler &h) -> void override;
    /// @brief 运行时更新窗口标题（XStoreName + _NET_WM_NAME，UTF-8）。
    /// @param title 新窗口标题（UTF-8）。
    auto set_title(const std::string &title) -> void override;

    /// @brief 运行期热更 CSD 标题栏样式（装饰带立即重绘；仅客户端装饰策略下可见）。
    /// @param style 新的标题栏样式。
    auto set_title_bar_style(const TitleBarStyle &style) -> void override;
    /// @brief 运行期热更窗框样式（X11 无外延阴影 margin，厚度只影响内缘热区宽度）。
    /// @param style 新的窗框样式。
    auto set_window_frame_style(const WindowFrameStyle &style) -> void override;
    /// @brief CSD 安全区：自绘标题栏带高度经安全区上报，应用内容由框架自动下沉。
    /// @return 四向内边距；非客户端装饰策略或塌缩态为全零。
    [[nodiscard]] auto content_inset() const -> EdgeInsets override;

    /// @brief 运行时更新悬停光标形状：`XCreateFontCursor` + `XDefineCursor` + `XFlush`。
    /// 句柄按 `CursorShape` 取值序缓存在 Impl（`XCreateFontCursor` 每次调用都产生新资源，
    /// 反复悬停切换必泄漏），析构统一 `XFreeCursor`。
    /// 后端映射：Arrow→`XC_left_ptr`、IBeam→`XC_xterm`、PointingHand→`XC_hand2`、ResizeNS→`XC_sb_v_double_arrow`、
    /// ResizeEW→`XC_sb_h_double_arrow`、ResizeNWSE→`XC_top_left_corner`、ResizeNESW→`XC_top_right_corner`、
    /// Move→`XC_fleur`、Crosshair→`XC_crosshair`、NotAllowed→`XC_X_cursor`、Wait→`XC_watch`。
    /// @param shape 光标语义形状，按上表映射为 Xlib 游标字形。
    /// @note 以 `AURORA_BACKEND_X11=ON` 编译通过；并在真实 X server
    /// 上运行时读回（XFIXES `XFixesGetCursorImage`）确认 11 个形状逐个改变了屏幕显示光标且两两互异，
    /// 名称与上表逐项吻合（left_ptr / xterm / hand2 / sb_v_double_arrow / sb_h_double_arrow /
    /// top_left_corner / top_right_corner / fleur / crosshair / X_cursor / watch）。
    /// 复验工具：`tools/verify/x11_cursor_live_probe.cpp`；协议级回归：`utest_x11_surface`
    /// 的 `AURORA_LIVE_X11=1` 用例。
    /// @warning 本 TU 会被 `<X11/X.h>` 的 `#define CursorShape 0` 宏污染（本项目类型同名），
    /// 任何引入 Xlib 的翻译单元都必须在 Xlib 头之后 `#undef CursorShape`，详见 x11_surface.cpp。
    auto set_cursor(CursorShape shape) -> void override;

    /// @brief 控件发起窗口拖拽移动：经 EWMH `_NET_WM_MOVERESIZE` 把移动请求交给 WM。
    /// 与 CSD 标题栏空白处拖拽同一路径；指针屏幕坐标由 XQueryPointer 现取。
    auto begin_window_move() -> void override;
    /// @brief 控件发起窗口边缘缩放：经 EWMH `_NET_WM_MOVERESIZE` 把八向缩放请求交给 WM。
    /// @param edge 拖拽的窗口边缘，按 `WindowResizeEdge` 枚举序映射到 EWMH 方向码；None 忽略。
    auto begin_window_resize(WindowResizeEdge edge) -> void override;

    // ---- 输入法（XIM/Xlib R6 公共面）----

    /// @brief 接管组合插入点查询（Surface 契约见 surface.h）：XIM 侧用作 `XNSpotLocation`
    /// （组合串/候选窗锚点，客户窗口物理 px），组合期每次 preedit 更新与焦点切换时拉取。
    /// @param provider 返回插入点客户区矩形（物理像素）的回调，供 XIM XNSpotLocation。
    auto set_composition_caret_provider(std::function<Rect()> provider) -> void override;

    /// @brief XIM 桥的本端状态（真机验收探针的观测面：「本端与 IM 协商到什么」的物证）。
    struct ImeState {
        bool im_open = false;  ///< XOpenIM 成功（无 XIM 服务器/未设 XMODIFIERS 时 false = 纯 keysym 路径）。
        bool ic_created = false;  ///< XCreateIC 成功。
        bool preedit_callbacks =
            false;  ///< 协商到 XIMPreeditCallbacks（组合事件可回推）；false = PreeditNothing 降级。
        bool focused = false;  ///< 当前持有 X IM 焦点（XSetICFocus 已发且未 XUnsetICFocus）。
        std::string preedit;  ///< 最近一次 preedit 回调的串（UTF-8；空 = 无组合）。
        int draw_callbacks = 0;  ///< preedit draw 回调次数（含清空帧）。
        int spot_updates = 0;  ///< XNSpotLocation 实际下发次数（去重后）。
    };

    /// @brief 取 XIM 桥本端状态（探针逐项断言用；无 X 会话时全零）。
    /// @return ImeState 值拷贝：IM/IC/preedit/焦点与回调计数的当前快照。
    [[nodiscard]] auto ime_state() const -> ImeState;

    /// @brief 原生窗口句柄：X11 `Window`（XID）经 uintptr_t 装入 void*。
    [[nodiscard]] auto native_handle() const -> void * override;

    /// @brief 该窗口所在的 X 服务器连接：`Display*` 装入 void*（未连接 = nullptr）。
    /// 与 `native_handle()`（XID Window）配对使用——wgpu Xlib surface 创建（
    /// `WGPUSurfaceSourceXlibWindow`）等外部 GPU 接线需要两者同源。
    [[nodiscard]] auto native_display() const -> void *;

    /// @brief AT-SPI2 无障碍桥（`a11y::Provider`）：首次根注入前 / 降级（无 libdbus、
    /// 无会话总线、`NO_AT_BRIDGE=1`）时恒 nullptr。
    /// @return AT-SPI2 桥指针（本对象拥有；降级路径恒 nullptr）。
    [[nodiscard]] auto accessibility_provider() const -> a11y::Provider * override;

    /// @brief 语义树根注入（`Window::present_root` 每帧调用；宿主通道）。
    /// 首次调用即尝试建桥（dlopen libdbus + 连 a11y 总线 + Socket.Embed——AT-SPI 没有
    /// `WM_GETOBJECT` 式查询触发点，构造期连上总线是 GNOME/Qt 应用同款形态）；失败永久降级。
    /// @param root 语义树根控件指针。
    auto set_accessibility_root(Widget *root) -> void override;

    /// @brief 全部 Xlib 状态（Display/Window/GC/XImage/XIM/唤醒管道），见 x11_surface.cpp。
    /// public 而非 private：XIM preedit 回调（C 函数指针经 client_data 收发 user data）需在
    /// 类外以 `Impl*` 转发，与 Wayland 后端 C listener 同一理由。
    struct Impl;

  private:
    std::unique_ptr<Impl> impl_;
};

}  // namespace aurora

#endif  // AURORA_BACKEND_X11 / AURORA_PLATFORM_LINUX
