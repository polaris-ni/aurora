#include "aurora/window/wasm_surface.h"

#if defined(AURORA_PLATFORM_WASM) && defined(AURORA_BACKEND_WASM)

#include <emscripten.h>
#include <emscripten/html5.h>

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "aurora/event/keycode.h"
#include "aurora/window/wasm_aria.h"

// EM_ASM 的 JS 片段以 `$0`/`$1` 作参数占位符（Emscripten 宏契约，见 em_asm.h）。
// `-Wpedantic` 下 clang 在词法阶段即把这些 token 判为「标识符含 $」扩展并报
// -Wdollar-in-identifier-extension；片段经 `#code` 字符串化、不参与 C++ 求值，属误报。
// 该守卫必须位于首个 `$` token 之前（诊断按文件位置生效），且与文件末尾的 pop
// 同处一个平台守卫内——否则条件为假时 pop 会与未展开的 push 失配。
#ifdef AURORA_COMPILER_CLANG
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdollar-in-identifier-extension"
#endif

namespace aurora {

// HTML5 拖放桥的装配口：实现在 src/aurora/window/wasm_drag.cpp（内部 TU，不随安装头分发）。
namespace detail {
auto wasm_drag_install(std::intptr_t surface, const char *canvas_selector) -> void;
auto wasm_drag_uninstall(std::intptr_t surface, const char *canvas_selector) -> void;
}  // namespace detail

struct WasmSurface::Impl {
    std::string canvas_id_;  ///< 裸 DOM id（getElementById 上屏用）。
    std::string canvas_selector_;  ///< CSS 选择器形态（Emscripten 事件注册/querySelector 用）。
    std::string title_;  ///< 本窗口标题缓存（页面标题由焦点窗口的这份代表）。
    bool title_declared_ = false;  ///< 宿主是否声明过标题（决定易主时要不要重播 DOM）。
    std::unique_ptr<WasmAriaBridge> aria_bridge_;  ///< ARIA 镜像桥（首帧根注入时构造；见 wasm_aria.h）
    Painter painter_;
    int w_ = 0;
    int h_ = 0;
    int frame_ = 0;
    EventHandler event_handler_;

    // 多窗口事件路由支撑（document/window 级单一分发器）：全局仅注册一次回调，
    // 键盘按 focused_surface_ 路由、resize 按实例集合广播。Wasm 为单线程 JS 环境，
    // 实例集合与焦点指针的读写均发生在主线程事件回调内，无需加锁。
    // 集合用 `std::vector` 而非 `unordered_set`：两处遍历都要求**确定顺序**——resize 广播
    // 的刷新次序、焦点窗口销毁后的回落目标（见析构内注释）。指针集合在哈希容器里的遍历
    // 序随哈希布局变化，会让同一操作序列在不同构建/不同插入历史下落到不同窗口
    // （`bugprone-nondeterministic-pointer-iteration-order` 命中的正是这一点）。
    // 增删按指针身份、量级为窗口数（个位数），线性查找的成本可忽略。
    // 函数内/类内 static 惰性构造：首次调用才建、线程安全，本检查担心的跨 TU 初始化顺序在此不存在。
    // 仅浏览器口径命中——native 遍同一份代码不报（CODING_STANDARDS.md §5.2 的口径差异）。
    // NOLINTNEXTLINE(bugprone-dynamic-static-initializers)
    inline static std::vector<WasmSurface *> instances_;
    inline static WasmSurface *focused_surface_ = nullptr;
    inline static bool global_handlers_registered_ = false;
    inline static bool close_requested_ = false;  ///< beforeunload / 程序化 close() 置位；页面级=全部窗口关闭。

    /// @brief 焦点接管的两件事一起做完：路由指针 + 页面标题跟随。四处调用点（构造、
    ///        `focus_window()`、鼠标按下、焦点窗口析构回落）共用，防漏其一。
    static auto take_focus(WasmSurface *s) -> void {
        focused_surface_ = s;
        publish_focused_title();
    }

    /// @brief 把「焦点窗口的标题缓存」重播到 `document.title`（页面单值的唯一写入口）。
    /// @note 无焦点窗口、或它从未声明标题 ⇒ **不动** DOM：页面标题可能是宿主自己写的，
    ///       库无权清空；`set_title("")` 属显式声明，会如实写空串。
    static auto publish_focused_title() -> void {
        if (focused_surface_ == nullptr || !focused_surface_->impl_->title_declared_) {
            return;
        }
        // EM_JS/EM_ASM 体是 JavaScript：clang-format 按 C++ 解析会拆坏 === / => / 实参括号，故整块不排版。
        // clang-format off
        EM_ASM({ document.title = UTF8ToString($0); }, focused_surface_->impl_->title_.c_str());
        // clang-format on
    }

    // ---- Emscripten 事件回调 ----
    static EM_BOOL on_mouse(int type, const EmscriptenMouseEvent *e, void *user_data) {
        auto *self = static_cast<WasmSurface *>(user_data);
        if (!self->impl_->event_handler_) {
            return EM_FALSE;
        }
        MouseEvent ev;
        // EmscriptenMouseEvent 字段为驼峰（html5.h 现行 ABI；snake_case 旧拼写已随 SDK 移除）。
        ev.position = Point{.x = static_cast<float>(e->targetX), .y = static_cast<float>(e->targetY)};
        ev.button = (e->button == 2) ? MouseButton::Right : (e->button == 1) ? MouseButton::Middle : MouseButton::Left;
        ev.action = (type == EMSCRIPTEN_EVENT_MOUSEDOWN) ? MouseAction::Press
                    : (type == EMSCRIPTEN_EVENT_MOUSEUP) ? MouseAction::Release
                                                         : MouseAction::Move;
        // 修饰态：四个 `bool` 字段（实测本机 emsdk 的 `html5.h`，字段名与键盘路径的
        // `EmscriptenKeyboardEvent` 同名同型）。DOM 事件自带该快照，故读取即「那一刻」的状态，
        // 无需额外查询。DOM 不提供 NumLock（浏览器无此键），故本后端指针事件恒四位。
        if (e->shiftKey) {
            ev.modifiers = ev.modifiers | ModifierKey::Shift;
        }
        if (e->ctrlKey) {
            ev.modifiers = ev.modifiers | ModifierKey::Control;
        }
        if (e->altKey) {
            ev.modifiers = ev.modifiers | ModifierKey::Alt;
        }
        if (e->metaKey) {
            ev.modifiers = ev.modifiers | ModifierKey::Meta;
        }
        // 多窗口：最近交互（按下）的 canvas 成为键盘/事件焦点，页面标题随之跟随。
        if (ev.action == MouseAction::Press) {
            take_focus(self);
        }
        self->impl_->event_handler_(ev);
        return EM_TRUE;
    }

    // DOM `KeyboardEvent.key` 名 → 库 `KeyCode` 折算（specification/05-event-navigation.md §2.2）。
    // 不可直接取 `keyCode`：那是 DOM 数字码（Enter=13），与 Aurora 自有稠密枚举（Enter=57）
    // 完全错位——字母恰与 VK 同值掩盖了这一点，控制键在 WASM 上实则整条通道失效
    // （Enter 提交/退格删除/方向键移光标全部打不动，多窗口探针实测坐实）。`key` 名是
    // DOM 规范稳定值，按名折算才是正解。
    static auto dom_key_to_code(const char *k) -> KeyCode {
        using enum KeyCode;
        const std::string_view s{k};
        if (s.size() == 1) {
            const char c = s[0];
            if (c >= 'a' && c <= 'z') {
                return static_cast<KeyCode>(static_cast<int>(A) + (c - 'a'));
            }
            if (c >= 'A' && c <= 'Z') {
                return static_cast<KeyCode>(static_cast<int>(A) + (c - 'A'));
            }
            if (c >= '0' && c <= '9') {
                return static_cast<KeyCode>(static_cast<int>(D0) + (c - '0'));
            }
            switch (c) {
                case ' ':
                    return Space;
                case '-':
                    return Minus;
                case '=':
                    return Equal;
                case '[':
                    return LeftBracket;
                case ']':
                    return RightBracket;
                case '\\':
                    return Backslash;
                case ';':
                    return Semicolon;
                case '\'':
                    return Quote;
                case ',':
                    return Comma;
                case '.':
                    return Period;
                case '/':
                    return Slash;
                case '`':
                    return Backquote;
                default:
                    break;
            }
        }
        if (s == "Enter") {
            return Enter;
        }
        if (s == "Tab") {
            return Tab;
        }
        if (s == "Backspace") {
            return Backspace;
        }
        if (s == "Delete") {
            return Delete;
        }
        if (s == "Escape") {
            return Escape;
        }
        if (s == "ArrowLeft") {
            return ArrowLeft;
        }
        if (s == "ArrowRight") {
            return ArrowRight;
        }
        if (s == "ArrowUp") {
            return ArrowUp;
        }
        if (s == "ArrowDown") {
            return ArrowDown;
        }
        if (s == "Home") {
            return Home;
        }
        if (s == "End") {
            return End;
        }
        if (s == "PageUp") {
            return PageUp;
        }
        if (s == "PageDown") {
            return PageDown;
        }
        if (s == "Shift") {
            return Shift;
        }
        if (s == "Control") {
            return Control;
        }
        if (s == "Alt") {
            return Alt;
        }
        if (s == "Meta") {
            return Meta;
        }
        if (s.size() >= 2 && s.size() <= 3 && s[0] == 'F' && s[1] >= '1' && s[1] <= '9') {
            const int n = (s.size() == 2) ? (s[1] - '0') : ((s[1] - '0') * 10) + (s[2] - '0');
            if (n >= 1 && n <= 12) {
                return static_cast<KeyCode>(static_cast<int>(F1) + (n - 1));
            }
        }
        return Unknown;
    }

    // 把 Emscripten 键盘事件翻译为 Aurora 事件并派发到指定 Surface（focused_surface_ 或测试桩）。
    // 折算口径与 X11 路一致：KeyDown 恒发 KeyEvent；`key` 串为单字符可打印（DOM 规范：字符键
    // 给出该字符，控制键给出 "Enter"/"ArrowLeft" 等名字）时**另发** TextInputEvent 落字——
    // 缺这一步则 WASM 上任何文本框都打不进字符（旧实现只发 KeyEvent）。
    static EM_BOOL dispatch_key_to(WasmSurface *target, int type, const EmscriptenKeyboardEvent *e) {
        if (target == nullptr || !target->impl_->event_handler_) {
            return EM_FALSE;
        }
        KeyEvent ev;
        ev.key = static_cast<int>(dom_key_to_code(e->key));
        ev.action = (type == EMSCRIPTEN_EVENT_KEYDOWN) ? KeyAction::Down : KeyAction::Up;
        if (e->shiftKey) {
            ev.modifiers = ev.modifiers | ModifierKey::Shift;
        }
        if (e->ctrlKey) {
            ev.modifiers = ev.modifiers | ModifierKey::Control;
        }
        if (e->altKey) {
            ev.modifiers = ev.modifiers | ModifierKey::Alt;
        }
        if (e->metaKey) {
            ev.modifiers = ev.modifiers | ModifierKey::Meta;
        }
        target->impl_->event_handler_(ev);
        if (type == EMSCRIPTEN_EVENT_KEYDOWN) {
            const char c = e->key[0];
            if (c != '\0' && e->key[1] == '\0' && static_cast<unsigned char>(c) >= 0x20 && c != 0x7F) {
                TextInputEvent te;
                te.text.assign(1, c);
                target->impl_->event_handler_(te);
            }
        }
        return EM_TRUE;
    }

    // 全局 document 级键盘分发器：仅注册一次，按当前焦点 Surface 路由（多窗口语义）。
    static EM_BOOL on_key_dispatch(int type, const EmscriptenKeyboardEvent *e, void * /*user_data*/) {
        return dispatch_key_to(focused_surface_, type, e);
    }

    // 查询本 canvas 当前 CSS 尺寸并更新（window resize 时各实例自行刷新）。
    auto update_css_size() -> void {
        double css_w = 0.0;
        double css_h = 0.0;
        emscripten_get_element_css_size(canvas_selector_.c_str(), &css_w, &css_h);
        if (css_w > 0 && css_h > 0) {
            w_ = static_cast<int>(css_w);
            h_ = static_cast<int>(css_h);
        }
    }

    // 全局 window 级 resize 分发器：仅注册一次，遍历所有实例刷新各自 canvas 尺寸
    // （浏览器窗口 resize 影响全部 canvas 布局，应广播而非只给焦点窗口）。
    static EM_BOOL on_resize_dispatch(int /*type*/, const EmscriptenUiEvent * /*e*/, void * /*user_data*/) {
        for (auto *s : instances_) {
            s->impl_->update_css_size();
        }
        return EM_TRUE;
    }

    // 页面卸载回调：置位关闭请求后返回 nullptr（不弹离开确认框，放行卸载）。
    static const char *on_before_unload(int /*type*/, const void * /*reserved*/, void * /*user_data*/) {
        close_requested_ = true;
        return nullptr;
    }
};

WasmSurface::WasmSurface(int w, int h, const char *canvas_id) : impl_(std::make_unique<Impl>()) {
    Impl &d = *impl_;
    d.w_ = w;
    d.h_ = h;
    // 入参统一按 DOM id 理解（可带 '#' 前缀，两种写法等价）。派生两种形态分开使用：
    // `present()` 上屏走 getElementById（须裸 id），事件注册/尺寸查询走 Emscripten 的
    // querySelector（须 CSS 选择器）——同一字符串两用必坏一边（裸 id 不是合法选择器，
    // 注册静默失败；带 '#' 又查不到元素），历史默认值 "#canvas" 曾踩中此坑。
    std::string id = canvas_id;
    if (!id.empty() && id.front() == '#') {
        id.erase(0, 1);
    }
    d.canvas_id_ = id;
    d.canvas_selector_ = "#" + id;
    // 鼠标事件按 canvas 元素注册（多窗口各 canvas 独立，天然可用）。
    emscripten_set_mousedown_callback(d.canvas_selector_.c_str(), this, true, &Impl::on_mouse);
    emscripten_set_mouseup_callback(d.canvas_selector_.c_str(), this, true, &Impl::on_mouse);
    emscripten_set_mousemove_callback(d.canvas_selector_.c_str(), this, true, &Impl::on_mouse);
    // HTML5 DnD 没有 Emscripten html5.h 回调（拖放事件族未纳入该头文件），由内部桥用
    // EM_JS 在同一 canvas 上挂原生监听器；按 canvas 选择器隔离，多窗口互不串台。
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
    detail::wasm_drag_install(reinterpret_cast<std::intptr_t>(this), d.canvas_selector_.c_str());
    // 键盘 / resize 注册在 document / window 级：多窗口下必须「单一分发器 + 按焦点路由」，
    // 否则各 Surface 各自注册 document 级键盘回调会被后者覆盖，仅最后创建的窗口能收到。
    // 故全局仅注册一次，由全局回调按 focused_surface_ 路由键盘、按实例集合广播 resize。
    Impl::instances_.push_back(this);
    // 新建窗口即接管键盘焦点（同桌面平台「新建窗口被激活」语义）；首个窗口因此天然
    // 有焦点，无需等第一次鼠标点击。此刻本窗口尚无标题（工厂随后才 `set_title`），
    // 故 take_focus 不会写 DOM，页面标题留到那次声明时由本窗口接管。
    Impl::take_focus(this);
    if (!Impl::global_handlers_registered_) {
        emscripten_set_keydown_callback(EMSCRIPTEN_EVENT_TARGET_DOCUMENT, nullptr, true, &Impl::on_key_dispatch);
        emscripten_set_keyup_callback(EMSCRIPTEN_EVENT_TARGET_DOCUMENT, nullptr, true, &Impl::on_key_dispatch);
        emscripten_set_resize_callback(EMSCRIPTEN_EVENT_TARGET_WINDOW, nullptr, true, &Impl::on_resize_dispatch);
        // 页面卸载 → 置位关闭请求（返回 false = 不弹确认框，放行卸载）。整页关闭即全部
        // 窗口关闭，故为页面级单标志、所有实例共享读取。
        emscripten_set_beforeunload_callback(nullptr, &Impl::on_before_unload);
        Impl::global_handlers_registered_ = true;
    }
}

WasmSurface::~WasmSurface() {
    Impl &d = *impl_;
    // 仅注销本 canvas 的鼠标回调；document/window 级全局分发器常驻（进程生命周期内
    // 有效，实例清空后遍历自然跳过，无副作用）。
    emscripten_set_mousedown_callback(d.canvas_selector_.c_str(), nullptr, true, nullptr);
    emscripten_set_mouseup_callback(d.canvas_selector_.c_str(), nullptr, true, nullptr);
    emscripten_set_mousemove_callback(d.canvas_selector_.c_str(), nullptr, true, nullptr);
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
    detail::wasm_drag_uninstall(reinterpret_cast<std::intptr_t>(this), d.canvas_selector_.c_str());
    // 桥先于实例表清算：析构内 deactivate 会注销广播表并移除本页镜像容器（防孤儿树）。
    d.aria_bridge_.reset();
    std::erase(Impl::instances_, this);
    if (Impl::focused_surface_ == this) {
        // 焦点窗口销毁：路由指针回落到任一存活实例（浏览器无「下一个激活窗口」概念，
        // 取集合首元素即「最早创建的存活窗口」——`instances_` 是插入有序的 vector，故该
        // 回落对同一操作序列恒确定），空集则归 nullptr。回落即「焦点易主」，页面标题
        // 须跟着新焦点窗口走——否则关闭一个改过标题的窗口后，标签页上挂着的是幽灵标题。
        Impl::take_focus(Impl::instances_.empty() ? nullptr : Impl::instances_.front());
    }
}

auto WasmSurface::begin_frame(int w, int h) -> Result<bool> {
    impl_->painter_.begin(w, h);
    impl_->w_ = w;
    impl_->h_ = h;
    return true;
}

auto WasmSurface::painter() -> Painter & {
    return impl_->painter_;
}

auto WasmSurface::present() -> Result<bool> {
    const int w = impl_->painter_.width();
    const int h = impl_->painter_.height();
    if (w <= 0 || h <= 0) {
        return true;
    }
    const std::uint8_t *src = impl_->painter_.data();
    // 通过 EM_ASM 将 WASM 线性内存中的 RGBA 帧缓冲拷贝到 Canvas 2D：
    // 1. 获取 canvas 元素与 2D 上下文
    // 2. 创建 ImageData(w, h)
    // 3. 将 WASM 内存 src 拷贝到 ImageData.data（Uint8ClampedArray）
    // 4. putImageData 到 canvas
    // 注意：Painter 输出 RGBA，Canvas ImageData 也是 RGBA，无需 swizzle。
    // EM_JS/EM_ASM 体是 JavaScript：clang-format 按 C++ 解析会拆坏 === / => / 实参括号，故整块不排版。
    // clang-format off
    EM_ASM(
        {
            const canvas = document.getElementById(UTF8ToString($3));
            if (!canvas) {
                return;
            }
            const ctx = canvas.getContext('2d');
            if (!ctx) {
                return;
            }
            // 确保 canvas 尺寸匹配帧缓冲
            if (canvas.width != $1 || canvas.height != $2) {
                canvas.width = $1;
                canvas.height = $2;
            }
            const img = ctx.createImageData($1, $2);
            // 从 WASM 内存拷贝 RGBA 数据到 ImageData.data
            for (let i = 0; i < $1 * $2 * 4; i++) {
                img.data[i] = HEAPU8[$0 + i];
            }
            ctx.putImageData(img, 0, 0);
        },
        src, w, h, impl_->canvas_id_.c_str());
    // clang-format on
    ++impl_->frame_;
    return true;
}

auto WasmSurface::size() const -> Size {
    return Size{.width = static_cast<float>(impl_->w_), .height = static_cast<float>(impl_->h_)};
}

auto WasmSurface::should_close() const -> bool {
    return Impl::close_requested_;
}

auto WasmSurface::cancel_close() -> void {
    Impl::close_requested_ = false;
}

auto WasmSurface::close() -> void {
    Impl::close_requested_ = true;
}

auto WasmSurface::focus_window() -> void {
    Impl::take_focus(this);
}

auto WasmSurface::raise() -> void {
    // EM_JS/EM_ASM 体是 JavaScript：clang-format 按 C++ 解析会拆坏 === / => / 实参括号，故整块不排版。
    // clang-format off
    EM_ASM(
        {
            const canvas = document.getElementById(UTF8ToString($0));
            // 节点已不在文档里（宿主删了画布）⇒ 无从提升，静默返回。
            if (canvas && canvas.parentNode) {
                canvas.parentNode.appendChild(canvas);
            }
        },
        impl_->canvas_id_.c_str());
    // clang-format on
}

auto WasmSurface::focused_canvas_id() -> std::string {
    return Impl::focused_surface_ != nullptr ? Impl::focused_surface_->impl_->canvas_id_ : std::string{};
}

auto WasmSurface::data() const -> const std::uint8_t * {
    return impl_->painter_.data();
}

auto WasmSurface::frame_count() const -> int {
    return impl_->frame_;
}

auto WasmSurface::clear_color() const -> Color {
    return Color{245, 245, 247, 255};
}

auto WasmSurface::set_event_handler(const EventHandler &h) -> void {
    impl_->event_handler_ = h;
}

auto WasmSurface::dispatch_wasm_drop(SystemDropEvent &e) -> void {
    if (impl_->event_handler_) {
        impl_->event_handler_(e);
    }
}

auto WasmSurface::set_title(const std::string &title) -> void {
    impl_->title_ = title;
    impl_->title_declared_ = true;  // 「声明过」才是分水岭：空串也是宿主的显式要求
    if (Impl::focused_surface_ == this) {
        Impl::publish_focused_title();
    }
}

auto WasmSurface::title() const -> const std::string & {
    return impl_->title_;
}

auto WasmSurface::wait_events(double /*timeout_ms*/) -> void {}

auto WasmSurface::accessibility_provider() const -> a11y::Provider * {
    return impl_->aria_bridge_.get();
}

auto WasmSurface::set_accessibility_root(Widget *root) -> void {
    if (impl_->aria_bridge_ == nullptr) {
        impl_->aria_bridge_ = std::make_unique<WasmAriaBridge>("aurora-a11y-" + impl_->canvas_id_);
    }
    impl_->aria_bridge_->set_root(root);
}

}  // namespace aurora

#ifdef AURORA_COMPILER_CLANG
#pragma clang diagnostic pop
#endif

#endif  // AURORA_BACKEND_WASM / AURORA_PLATFORM_WASM
