#include "aurora/window/surface.h"

#include "aurora/render/png.h"

namespace aurora {

HeadlessSurface::HeadlessSurface(std::string png_path, Size size) : png_path_(std::move(png_path)), size_(size) {}

auto HeadlessSurface::set_png_path(std::string png_path) -> void {
    png_path_ = std::move(png_path);
}

auto HeadlessSurface::frame_count() const -> int {
    return frame_;
}

auto HeadlessSurface::wait_events(double /*timeout_ms*/) -> void {}

auto HeadlessSurface::begin_frame(int width, int height) -> Result<bool> {
    painter_.begin(width, height);
    size_ = Size{.width = static_cast<float>(width), .height = static_cast<float>(height)};
    return Result<bool>{true};
}

auto HeadlessSurface::painter() -> Painter & {
    return painter_;
}

auto HeadlessSurface::present() -> Result<bool> {
    ++frame_;
    if (!png_path_.empty()) {
        auto r = write_png(png_path_.c_str(), painter_.width(), painter_.height(), painter_.data());
        if (!r) {
            return r;
        }
    }
    return Result<bool>{true};
}

auto HeadlessSurface::size() const -> Size {
    return size_;
}

auto HeadlessSurface::data() const -> const std::uint8_t * {
    return painter_.data();
}

auto HeadlessSurface::should_close() const -> bool {
    return should_close_;
}

auto HeadlessSurface::set_should_close(bool v) -> void {
    should_close_ = v;
}

auto HeadlessSurface::cancel_close() -> void {
    should_close_ = false;
}

auto HeadlessSurface::set_window_mode(WindowMode m) -> void {
    window_mode_ = m;
    notify_window_mode(m);
}

auto HeadlessSurface::window_mode() const -> WindowMode {
    return window_mode_;
}

auto HeadlessSurface::set_cursor(CursorShape shape) -> void {
    cursor_log_.push_back(shape);
}

auto HeadlessSurface::cursor_log() const -> const std::vector<CursorShape> & {
    return cursor_log_;
}

auto HeadlessSurface::last_cursor() const -> std::optional<CursorShape> {
    if (cursor_log_.empty()) {
        return std::nullopt;
    }
    return cursor_log_.back();
}

auto HeadlessSurface::clear_cursor_log() -> void {
    cursor_log_.clear();
}

auto HeadlessSurface::simulate_window_state(WindowState s) const -> void {
    notify_window_state(s);
}

auto HeadlessSurface::simulate_window_mode(WindowMode m) const -> void {
    notify_window_mode(m);
}

auto HeadlessSurface::simulate_present_request() const -> void {
    if (present_request_) {
        present_request_();
    }
}

auto HeadlessSurface::set_owner(const Surface *owner) -> void {
    owner_ = owner;
}

auto HeadlessSurface::owner_surface() const -> const Surface * {
    return owner_;
}

auto HeadlessSurface::set_enabled(bool on) -> void {
    enabled_ = on;
}

auto HeadlessSurface::enabled() const -> bool {
    return enabled_;
}

auto HeadlessSurface::raise() -> void {
    ++raise_count_;
}

auto HeadlessSurface::focus_window() -> void {
    ++focus_count_;
}

auto HeadlessSurface::raise_count() const -> int {
    return raise_count_;
}

auto HeadlessSurface::focus_count() const -> int {
    return focus_count_;
}

auto HeadlessSurface::display_id() const -> int {
    return display_id_;
}

auto HeadlessSurface::set_display_id(int id) -> void {
    display_id_ = id;
}

auto HeadlessSurface::position() const -> Point {
    return origin_;
}

auto HeadlessSurface::set_position(Point p) -> void {
    origin_ = p;
}

auto HeadlessSurface::set_size(Size s) -> void {
    size_ = s;
}

auto HeadlessSurface::set_visible(bool on) -> void {
    if (visible_ == on) {
        return;
    }
    visible_ = on;
    notify_window_state(on ? WindowState::Visible : WindowState::Hidden);
}

auto HeadlessSurface::is_visible() const -> bool {
    return visible_;
}

auto HeadlessSurface::set_always_on_top(bool on) -> void {
    always_on_top_ = on;
}

auto HeadlessSurface::is_always_on_top() const -> bool {
    return always_on_top_;
}

auto HeadlessSurface::emit_scale_change(float scale) const -> void {
    notify_scale_change(scale);
}

auto HeadlessSurface::emit_os_color_scheme_change(ColorScheme scheme) const -> void {
    notify_os_color_scheme_change(scheme);
}

auto HeadlessSurface::set_content_inset(EdgeInsets insets) -> void {
    content_inset_ = insets;
}

auto HeadlessSurface::content_inset() const -> EdgeInsets {
    return content_inset_;
}

}  // namespace aurora
