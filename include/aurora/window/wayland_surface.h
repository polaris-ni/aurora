#pragma once
#include "aurora/core/platform.h"

// 原生 Wayland Surface（ARCHITECTURE.md §8.4）：Linux 桌面 Wayland 会话原生窗口后端。
// 仅在 defined(AURORA_PLATFORM_LINUX) && !defined(AURORA_PLATFORM_ANDROID) && AURORA_BACKEND_WAYLAND 时提供；
// 依赖：wayland-client + wayland-cursor + xkbcommon + wayland-protocols（xdg-shell）。
// Debian/Ubuntu `apt install libwayland-dev libxkbcommon-dev wayland-protocols`（wayland-cursor 随 libwayland-dev）；
// Fedora `dnf install wayland-devel libxkbcommon-devel wayland-protocols-devel`。
//
// 设计要点：
// - pimpl 隔离：公共头不含 <wayland-client.h> 与 scanner 生成头（xdg-shell 胶水仅
//   存在于 build 目录），全部平台逻辑在 src/aurora/window/wayland_surface.cpp。
// - 上屏路径：软件 Painter RGBA 帧缓冲 → CPU swizzle（预乘 alpha）到
//   WL_SHM_FORMAT_ARGB8888（小端 BGRA；内容区 alpha=255 与旧 XRGB 路径逐值等价，
//   四周阴影边距带半透 alpha）→ wl_shm 共享内存 wl_buffer →
//   attach + damage_buffer + commit（双缓冲槽轮换，busy 时 roundtrip 等 release）。
// - 阴影边距（CSD shadow margin，libadwaita 范式）：wl_surface buffer 比 window geometry
//   四周各大出阴影边距（detail::csd_geometry.h），margin 承载衰减阴影与窗口外缩放热区；
//   `xdg_surface.set_window_geometry` 只报内容矩形，opaque region 同步限定在内容区；
//   最大化/全屏/平铺态边距塌缩为 0。`size()` 为整幅表面口径，应用内容偏移由
//   `content_inset()` 经 ContentInsetRoot 壳折算。
// - 窗口壳：wl_surface + xdg_surface + xdg_toplevel；configure 驱动尺寸/状态
//   （maximized/fullscreen/activated）；close 事件 → should_close。
//   服务端装饰经 zxdg_decoration_manager_v1 协商（KDE 有；GNOME 无 → 无标题栏，
//   frameless 语义等价，属合成器限制而非缺陷）。
// - 事件翻译：wl_pointer → MouseEvent/ScrollEvent；wl_keyboard 经 xkbcommon
//   keymap → KeyEvent + TextInputEvent（xkb_state_key_get_utf8）。
// - 帧循环：wait_events 经 poll(2) 阻塞在 wl_display fd + 自唤醒管道
//   （prepare_read/read_events 单线程范式）；request_wake 线程安全。
// - 构造不抛异常：连接失败（无 WAYLAND_DISPLAY/纯 TTY）时 is_available() 为 false，
//   工厂据此返回 Result 错误（错误归属调用方，AI 可枚举）。

#if defined(AURORA_PLATFORM_LINUX) && !defined(AURORA_PLATFORM_ANDROID) && defined(AURORA_BACKEND_WAYLAND)

#include <cstdint>
#include <memory>
#include <string>

#include "aurora/window/surface.h"

namespace aurora {

/// @brief 原生 Wayland 后端：软件 Painter 帧缓冲经 wl_shm 上屏，Wayland 事件翻译为 aurora `Event`。
///
/// 一帧生命周期与其他后端一致：`begin_frame` → `painter()` 绘制 → `present`。
/// 窗口样式映射：maximize/fullscreen 经 xdg_toplevel 请求；min/max 尺寸经
/// xdg_toplevel_set_min/max_size；服务端装饰按合成器能力协商。
/// @note Thread: main-thread only（request_wake 除外，线程安全）
class WaylandSurface final : public Surface {
  public:
    /// @brief 便捷构造：默认窗口样式与 Normal 可见性，转调全参构造。
    /// @param w 窗口宽（逻辑像素）。
    /// @param h 窗口高（逻辑像素）。
    /// @param title 窗口标题（UTF-8，xdg_toplevel_set_title）。
    WaylandSurface(int w, int h, const std::string &title) : WaylandSurface(w, h, title, WindowStyleOptions{}) {}
    /// @brief 创建 wl_surface + xdg_toplevel 窗口壳；连接失败不抛异常，见 is_available()。
    /// @param w 窗口宽（逻辑像素）。
    /// @param h 窗口高（逻辑像素）。
    /// @param title 窗口标题（UTF-8）。
    /// @param style 高级样式选项（最大化/全屏/装饰策略等）。
    /// @param visibility 初始可见性策略；Hidden 档首帧不 commit（避免可见后隐藏闪烁）。
    WaylandSurface(int w, int h, const std::string &title, const WindowStyleOptions &style,
                   WindowVisibility visibility = WindowVisibility::Normal);
    /// @brief 销毁 xdg 窗口壳与 Wayland 对象（seat/pointer/shm 缓冲等），不动他窗连接。
    ~WaylandSurface() override;

    /// @brief 禁止拷贝：Wayland 对象与 event listener 所有权唯一。
    WaylandSurface(const WaylandSurface &) = delete;
    /// @brief 禁止拷贝赋值：listener user-data 绑定本对象，任何使用均为编译期错误。
    /// @return 删除声明无运行期返回值。
    WaylandSurface &operator=(const WaylandSurface &) = delete;
    /// @brief 禁止移动：listener 的 user-data 指针绑定 this，移动后原地址失效即悬垂。
    WaylandSurface(WaylandSurface &&) = delete;
    WaylandSurface &operator=(WaylandSurface &&) = delete;

    /// @brief Wayland 连接与窗口壳是否创建成功（无 WAYLAND_DISPLAY/纯 TTY 环境为 false）。
    /// 工厂 `create_window(WaylandOptions)` 据此返回 `Result` 错误而非崩溃。
    /// @return 连接与窗口壳可用时 true。
    [[nodiscard]] auto is_available() const -> bool;

    /// @brief 开始新帧：清空脏区记录并按 configure 驱动的逻辑尺寸重建软件缓冲、铺底色。
    /// @param width 期望帧宽；后端忽略，以 xdg configure 写入的尺寸为准（调用方入参可能滞后一帧）。
    /// @param height 期望帧高；同上，以 configure 尺寸为准。
    /// @return 缓冲就绪时 true；尺寸非法时 false 及错误信息。
    [[nodiscard]] auto begin_frame(int width, int height) -> Result<bool> override;
    /// @brief 当前帧的软件栅格化 Painter（写入 RGBA 帧缓冲，present 时 swizzle 上屏）。
    /// @return Painter 引用，生命周期同本 Surface。
    [[nodiscard]] auto painter() -> Painter & override;
    /// @brief 提交当前帧：RGBA（预乘 alpha）→ ARGB8888 swizzle 进 wl_shm 缓冲，
    /// attach+damage+commit（双缓冲槽轮换，busy 时 roundtrip 等 release；脏区非空仅 damage 脏矩形）。
    /// @return 提交成功 true；连接失效时 false 及错误信息。
    [[nodiscard]] auto present() -> Result<bool> override;
    /// @brief 当前帧像素（设备像素缓冲，RGBA）：DEBUG 下覆写返回 Painter 缓冲；
    /// Release（未开 `AURORA_ENABLE_DEBUG`）回落基类默认值 nullptr，使 `save_snapshot` 返回 disabled。
    /// @return 帧像素只读指针；无缓冲或未开 DEBUG 时 nullptr。
    [[nodiscard]] auto data() const -> const std::uint8_t * override;
    /// @brief 帧缓冲物理像素尺寸：Wayland painter 按 DPI 物理分辨率分配（整幅表面 = 内容 + 阴影边距），
    /// 故返回 painter 缓冲像素尺寸而非逻辑 `size()`——缩放比≠1 时二者不同，漏覆写会让
    /// `save_snapshot` 写出的 PNG 宽高与像素数据错位、像素读回只取到缓冲左上角一块。
    /// @return Painter 帧缓冲的物理像素尺寸；缓冲未分配时回退整幅逻辑尺寸 × scale。
    [[nodiscard]] auto framebuffer_size() const -> Size override;
    /// @brief 整幅表面逻辑尺寸（dp）：内容（window geometry）尺寸 + 2×阴影边距；
    /// 最大化/全屏/平铺/非 CSD 态边距塌缩为 0，与内容尺寸相等。
    /// @return wl_surface buffer 对应的逻辑 Size（configure 内容尺寸经边距放大）。
    [[nodiscard]] auto size() const -> Size override;
    /// @brief 程序化移动窗口：xdg-shell 没有客户端可用的定位请求，显式 no-op。
    ///
    /// Wayland 的窗口位置由合成器（含其平铺/吸附策略）决定，client 既不能查询也不能设置；
    /// `position()` 亦为基类默认 `(0,0)`。几何持久化在本后端的恢复腿按「位置不可设」如实降级。
    /// @param p 目标屏幕坐标（物理像素；本后端忽略）。
    auto set_position(Point p) -> void override;
    /// @brief 程序化设置窗口**外框**尺寸（逻辑 dp）：经 xdg_toplevel 的 min/max 约束「提议」。
    ///
    /// xdg-shell 没有「直接设尺寸」请求：client 只能给出约束，最终尺寸由合成器经
    /// `xdg_toplevel.configure` 决定。实现把 min 与 max 同时收窄到目标内容尺寸（外框减去
    /// CSD 阴影边距），等 configure 到达后立即还原样式约束——否则窗口会被永久锁成固定尺寸。
    /// 与 X11 / GLFW 同口径：入参是整窗逻辑尺寸（几何快照按当前 `scale_factor` 折回后下发）。
    /// @param s 目标外框尺寸（设备无关像素）。
    auto set_size(Size s) -> void override;
    /// @brief 已呈现帧数：每次 `present()` 真正 attach+commit 上屏自增（Hidden 档不 commit 故不计）。
    /// @return 成功 commit 的帧计数。
    [[nodiscard]] auto frame_count() const -> int override;
    /// @brief begin_frame 铺的浅色底色（与 begin_frame 内 fill_rect 同色）：供脏区裁剪重绘重铺底色。
    /// @return RGB(245,245,247) 不透明浅色。
    [[nodiscard]] auto clear_color() const -> Color override { return Color{245, 245, 247, 255}; }
    /// @brief 像素密度：wl_output scale（整数缩放），多屏取窗口所在输出。
    /// @return 窗口所在输出的缩放倍数；未连接/无输出时 1.0。
    [[nodiscard]] auto scale_factor() const -> float override;
    /// @brief 用户是否请求关闭窗口（xdg_toplevel close 事件置位）。
    /// @return close 事件或 close() 调用后 true。
    [[nodiscard]] auto should_close() const -> bool override;
    /// @brief 撤销本后端的关闭请求（关闭闸门否决时调用）：toplevel close 与 CSD 关闭钮置的位
    ///        可清（xdg 语义下客户端本就可以不销毁表面）；连接错误置的位**拒绝清**（连接已死）。
    auto cancel_close() -> void override;
    /// @brief 处理 Wayland 事件队列（wl_display_dispatch_pending），翻译为 aurora `Event` 派发；
    /// 兼作 IME 输入态声明的兜底驱动点（GPU 宿主帧必经此函数）。
    auto poll_platform_events() -> void override;
    /// @brief 阻塞等待 Wayland 事件/唤醒/超时：poll(2) 于 wl_display fd + 自唤醒管道。
    /// @param timeout_ms 等待上限毫秒；0 或已请求关闭/未连接时立即返回，负值按无限分段等待。
    auto wait_events(double timeout_ms) -> void override;
    /// @brief 跨线程唤醒主循环（线程安全）：向自唤醒管道写 1 字节打断 wait_events。
    auto request_wake() -> void override;
    /// @brief 安装宿主注入的「附加事件源」（WebView 引擎的 GLib 主上下文 fd 并入 poll 集）。
    /// @param watches 待监听 fd 集的提供者（传空撤销）。
    /// @param pump fd 就绪后的推进函数（传空撤销）。
    auto set_extra_event_source(std::function<std::vector<Surface::ExtraWatch>()> watches, std::function<void()> pump)
        -> void override;

    /// @brief 增量上屏脏区（设备坐标）：非空时 present() 仅 swizzle+damage_buffer 脏矩形，
    /// 而非整窗（对齐 Win32/X11 的增量 blit 策略）；脏区一次性消费。
    /// @param device_rects 本帧脏矩形列表（设备像素坐标）；空 = 全量上屏。
    auto set_present_dirty(const std::vector<Rect> &device_rects) -> void override;

    /// @brief 事件处理器：Wayland 事件翻译为 aurora `Event` 后上抛，由 Application 统一派发。
    /// @param h 事件接收器；为空时事件仅更新内部状态、不上抛。
    auto set_event_handler(const EventHandler &h) -> void override;
    /// @brief 运行时更新窗口标题（xdg_toplevel_set_title，UTF-8）。
    /// @param title 新标题（UTF-8）。
    auto set_title(const std::string &title) -> void override;

    /// @brief 运行时更新悬停光标形状——**客户端主题光标真接线**（自绘位图经 cursor
    /// `wl_surface` 提交后由 `wl_pointer.set_cursor` 交合成器接受）。
    ///
    /// Wayland 没有「服务端换光标」这回事：客户端必须自备一个 cursor `wl_surface`，把形状的
    /// ARGB 位图 attach+commit 上去，再带着**本次进入表面时的 serial** 调
    /// `wl_pointer.set_cursor`，合成器才会用它覆盖系统默认光标。本实现走
    /// `libwayland-cursor`（`wl_cursor_theme_load` 按 `24 × scale` 设备像素加载 XCursor 主题，
    /// `wl_cursor_image_get_buffer` 直接取主题自有的 ARGB `wl_buffer`，无需本端二次上传）：
    /// - 形状 → 主题名取 `cursor_rfc_name`（`window/cursor_map.h`，即 freedesktop 规范名，
    ///   与 W3C CSS `cursor` 关键字同源）；主题缺该名时回退 `default` → `left_ptr`，
    ///   三者皆缺则一次性 WARN 并保持当前光标（不隐藏系统光标）。
    /// - `set_cursor` 常在 `wl_pointer.enter` 之前被调用（首帧/无指针会话）：此时只落盘
    ///   `pending_cursor_shape`，serial 一到（`ptr_enter`）立即补下发，故无需调用方重试。
    /// - 每次 `enter` 都强制重下发：合成器在指针重新进入时回到默认光标，去重只做在「同一
    ///   焦点期内同形状同缩放」。
    /// - 缩放变化（`wl_output.scale`）→ 重载主题并按新尺寸重下发。
    /// - 动画光标（如 `wait`）取首帧静态图，不做逐帧定时重提交：合成器侧的动画光标由主题
    ///   自身决定，本端不模拟（已知限制）。
    /// 备选更省路径 `wp_cursor_shape_manager_v1`（免自管 buffer）需合成器提供该扩展，本机
    /// WSLg Weston 未发布（实测 registry globals 无之），故不走该路。
    /// @note 读回口径：Wayland 客户端**无任何 API 可查询「屏幕上当前显示的光标」**（不同于
    /// Win32 `GetCursorInfo` / X11 XFIXES）。可机器判定的只有本端提交了什么，见 `cursor_state()`
    /// 与 `tools/verify/wayland_cursor_live_probe.cpp`；「屏幕像素确已改变」不在证明范围内。
    /// @param shape 目标光标形状；映射为 freedesktop 主题名下发，缺失名回退 default→left_ptr。
    auto set_cursor(CursorShape shape) -> void override;

    /// @brief `set_cursor` 的本端提交状态（真机验收探针的观测面，见 `set_cursor` 的读回口径）。
    ///
    /// 全部字段都是「本进程向合成器提交了什么」的物证，而非屏幕读回；未连接/无指针/主题缺失
    /// 时 `applied` 为 false 且其余字段保持初值（不抛、不崩，便于无头环境安全调用）。
    struct CursorState {
        bool applied = false;  ///< 至少成功提交过一次（cursor 表面 commit + `wl_pointer_set_cursor`）。
        bool pointer_entered = false;  ///< 是否收到过 `wl_pointer.enter`（无 enter 则无合法 serial）。
        CursorShape shape = CursorShape::Arrow;  ///< 最近一次成功提交的语义形状。
        std::string resolved_name;  ///< 主题侧实际命中的光标名（`wl_cursor::name`，可与请求名不同）。
        int image_width = 0;  ///< 命中图像宽（设备像素；0 = 未命中）。
        int image_height = 0;  ///< 命中图像高（设备像素）。
        int buffer_scale = 1;  ///< cursor 表面的 `set_buffer_scale`（图像非缩放整数倍时退化 1）。
        int hotspot_x = 0;  ///< 热点（表面逻辑坐标，已按 `buffer_scale` 折算）。
        int hotspot_y = 0;  ///< 热点纵坐标（表面逻辑坐标，同 hotspot_x 口径）。
        std::uint64_t buffer_id = 0;  ///< 提交的 `wl_buffer` 身份（主题持有；不同形状通常不同）。
        int image_count = 0;  ///< 该光标的动画帧数（>1 即动画光标，本端只取首帧）。
        int theme_size = 0;  ///< 主题加载尺寸（设备像素 = 24 × scale）。
        int commits = 0;  ///< cursor 表面 commit 次数（去重后每次形状/缩放变化 +1，同形状幂等不加）。
    };

    /// @brief 取 `set_cursor` 的本端提交状态（探针逐项断言用；无 Wayland 会话时全零）。
    /// @return CursorState 快照（本端提交物证，非屏幕读回）。
    [[nodiscard]] auto cursor_state() const -> CursorState;

    // ---- 输入法（text-input-unstable-v3）----

    /// @brief `set_composition_caret_provider` 的接管（Surface 契约见 surface.h）。
    ///
    /// Wayland 侧该 provider 兼任 **enable/disable 判据**：present() 每帧拉取，非零盒（焦点在
    /// 文本控件）→ `zwp_text_input_v3_enable`，零盒 → `disable`——v3 的输入焦点是「本客户端
    /// 声明」而非服务端拥有，不 enable 则合成器/输入法不会把组合事件送进来。返回盒的物理像素
    /// 几何另作 `set_cursor_rectangle`（表面本地物理 px，候选窗定位）；本后端不需要像素级
    /// ClientToScreen 换算，故零盒退化为「无文本焦点」而非「默认位置」。
    /// @param provider 插入点查询（返回逻辑坐标零宽竖盒）；兼任 enable/disable 判据。
    auto set_composition_caret_provider(std::function<Rect()> provider) -> void override;

    /// @brief text-input 桥的本端状态（真机验收探针的观测面，与 `CursorState` 同口径的
    /// 「本端提交了什么」物证，非合成器/输入法侧读回）。
    struct TextInputState {
        bool manager_bound = false;  ///< 合成器发布 zwp_text_input_manager_v3 并已绑定（false = 优雅缺席，桥不生效）。
        bool input_created = false;  ///< 已取得 seat 的 zwp_text_input_v3 对象。
        bool entered = false;  ///< text-input 收到过 enter（键盘焦点在本表面）。
        bool enabled = false;  ///< 当前处于 enable 态（判据 = caret provider 非零盒）。
        std::string preedit;  ///< 最近一次 preedit_string 内容（空 = 无组合）。
        int commits = 0;  ///< 客户端 commit 次数（状态批量生效轮次，去重后每次变化 +1）。
        int delete_requests = 0;  ///< delete_surrounding_text 折算为编辑键事件的次数。
        bool protocol_disabled = false;  ///< 构建时未启用 text-input-v3 代码生成（协议 XML 缺失或后端关闭）。
    };

    /// @brief 取 text-input 桥的本端状态（探针断言用；协议缺席时仅 protocol 字段可辨）。
    /// @return TextInputState 快照（本端提交物证口径）。
    [[nodiscard]] auto text_input_state() const -> TextInputState;

    /// @brief 刷新一次 IME 输入态声明（enable 判据 + 候选窗插入点盒）。
    /// 软件宿主在 `present()` 内自刷；GPU 宿主（WgpuWaylandSurface）的帧不经过本类 present，
    /// 在其转发的 `poll_platform_events()` 里经此入口刷新。内部按「与上次相同即零请求」去重，
    /// 每帧调用无协议开销。
    auto refresh_ime_input_state() -> void;

    /// @brief 运行期更新 CSD 标题栏样式（存入 Impl 并触发重绘，下帧 draw_decoration 生效）。
    /// @param style 新的标题栏样式（配色/高度/按钮布局）。
    auto set_title_bar_style(const TitleBarStyle &style) -> void override;
    /// @brief 运行期更新 CSD 窗框样式（存入 Impl、重算 window geometry 后触发重绘）。
    ///
    /// 与标题栏样式不同之处：投影厚度直接改变整幅 buffer 尺寸，故除重绘外还须同步
    /// window geometry 与 `content_inset`，否则应用侧布局会按旧安全区排一帧。
    /// @param style 新的窗框样式（投影开关/厚度/基色/模糊半径与外轮廓圆角）。
    auto set_window_frame_style(const WindowFrameStyle &style) -> void override;
    /// @brief 控件发起窗口拖拽移动（Wayland：xdg_toplevel_move，须在 Press 派发栈内调用）。
    auto begin_window_move() -> void override;
    /// @brief 控件发起窗口边缘缩放（Wayland：xdg_toplevel_resize）。
    /// @param edge 被拖拽的窗口边/角标识。
    auto begin_window_resize(WindowResizeEdge edge) -> void override;
    /// @brief 运行期更新 CSD 标题栏图标（shared_ptr 共享像素避免深拷贝）并触发重绘。
    /// @param icon 图标图像（共享所有权）；nullptr 清除。
    auto set_title_bar_icon(const std::shared_ptr<Image> &icon) -> void override;
    /// @brief 客户端装饰安全区内边距：表面原点到应用内容原点的总偏移——含阴影边距
    /// （左/右/底/顶各一份，顶部再叠加 CSD 标题栏高度）；最大化/平铺态边距塌缩仅余标题栏，
    /// 全屏/SSD/无装饰时全零。
    /// @return 各边内缩距离（逻辑 dp）；SSD 或无装饰时全零。
    [[nodiscard]] auto content_inset() const -> EdgeInsets override;
    /// @brief 程序化关闭：置 close_requested，下帧退出主循环。
    auto close() -> void override;
    /// @brief 程序化最小化：xdg_toplevel_set_minimized。
    auto minimize() -> void override;
    /// @brief 程序化切换最大化：按当前 mode 调 set/unset_maximized。
    auto toggle_maximize() -> void override;
    /// @brief 程序化全屏：xdg_toplevel_set/unset_fullscreen。
    /// @param on true 进入全屏，false 退出全屏。
    auto set_fullscreen(bool on) -> void override;
    /// @brief 程序化设定几何态（幂等）：set/unset_maximized 与 set/unset_fullscreen 按目标态
    /// 组合，立即经 notify_window_mode 上报；稍后到达的 configure 以相同值幂等收敛。
    /// @param m 目标几何态。
    auto set_window_mode(WindowMode m) -> void override;
    /// @brief 原生窗口句柄：`wl_surface*`。
    [[nodiscard]] auto native_handle() const -> void * override;

    /// @brief 该窗口所在的 Wayland 合成器连接：`wl_display*`（未连接 = nullptr）。
    /// 与 `native_handle()`（wl_surface*）配对使用——wgpu Wayland surface 创建（
    /// `WGPUSurfaceSourceWaylandSurface`）等外部 GPU 接线需要两者同源。
    [[nodiscard]] auto native_display() const -> void *;

    /// @brief AT-SPI2 无障碍桥（`a11y::Provider`）：首次根注入前 / 降级（无 libdbus、
    /// 无会话总线、`NO_AT_BRIDGE=1`）时恒 nullptr。
    /// @return 桥裸指针，所有权归本 Surface；降级或未激活时 nullptr。
    [[nodiscard]] auto accessibility_provider() const -> a11y::Provider * override;

    /// @brief 语义树根注入（`Window::present_root` 每帧调用；宿主通道）。
    /// 首次调用即尝试建桥（dlopen libdbus + 连 a11y 总线 + Socket.Embed）；失败永久降级。
    /// @param root 当前语义树根 Widget；首次非空触发建桥。
    /// @note 申报偏差：xdg-shell 不暴露窗口屏幕原点 ⇒ 几何按窗口本地 px 申报。
    auto set_accessibility_root(Widget *root) -> void override;

    /// @brief 是否正在自绘 CSD 装饰（标题栏 + 阴影边距）：合成器无 xdg-decoration SSD 且
    /// 装饰策略需要兜底时为 true。GPU 宿主（WgpuWaylandSurface）据此决定是否需要把装饰
    /// （overlay/underlay 两层）录制进当帧。
    /// @return 本窗口走客户端装饰自绘时 true。
    [[nodiscard]] auto uses_client_decorations() const -> bool;

    /// @brief 把本帧 CSD 自绘装饰**录制**为 `DisplayList`（不触帧缓冲），供 GPU 宿主追加
    /// 回放进当帧——swapchain 独占 `wl_surface`，`present()` 里的软件光栅上不了屏，故装饰
    /// 必须走命令通道。绘制内容与软件路径逐命令同源（`csd::paint_title_bar` 单一实现）。
    ///
    /// 坐标为**逻辑 dp**（与帧级 DL 同口径，缩放在回放侧生效）。本帧无装饰可画（无 CSD
    /// 标题栏、或全屏且未揭示顶边条）时返回 false 且不清空/不改写 `dl`，调用方据此跳过回放。
    /// @param dl 追加录制目标的帧级 DisplayList（无装饰时保持原样）。
    /// @return 本帧有装饰被录制时 true。
    /// @note 用后端自带的独立录制 Painter，可在 app 帧 DL 录制期间安全调用（互不嵌套）。
    auto record_client_decoration(DisplayList &dl) -> bool;

    /// @brief 把本帧窗口阴影**录制**为 `DisplayList` underlay（不触帧缓冲），供 GPU 宿主在
    /// app 帧 DL **之前**回放——阴影必须位于不透明内容底色之下（margin 半透衰减带）。
    /// GPU/DL 路径的阴影源为 `csd::paint_window_shadow`；软件 wl_shm 路径不经此通道
    /// （Painter 画布恒不透明画不出真 alpha），改由 `present()` 的
    /// `csd::compose_shadow_margins_bgra` 在 swizzle 后直接合成，两路视觉参数同源。
    ///
    /// 坐标为**逻辑 dp**（与帧级 DL 同口径，缩放在回放侧生效），内容矩形原点平移至
    /// (margin, margin)。阴影边距塌缩为 0（最大化/全屏/平铺/非 CSD）时返回 false 且不改写
    /// `dl`，调用方据此跳过回放。
    /// @param dl 追加录制目标的帧级 DisplayList（无阴影时保持原样）。
    /// @return 本帧有阴影被录制时 true。
    auto record_client_decoration_underlay(DisplayList &dl) -> bool;

    /// @brief 全部 Wayland/xkb 状态（display/registry/shm 双缓冲/seat/唤醒管道），见 wayland_surface.cpp。
    /// public 而非 private：C 协议 listener（自由函数指针表）需在类外以 `Impl*` 收发 user data。
    struct Impl;

  private:
    std::unique_ptr<Impl> impl_;
};

}  // namespace aurora

#endif  // AURORA_BACKEND_WAYLAND / AURORA_PLATFORM_LINUX
