#include "aurora/window/surface.h"

#include <algorithm>
#include <chrono>
#include <thread>

#include "aurora/render/png.h"

namespace aurora {

auto Surface::wait_events(double timeout_ms) -> void {
    if (timeout_ms == 0.0) {
        return;
    }
    // 无限等待兜底为 1000ms 分段：默认实现无唤醒通道，不可真正无限睡。
    const double capped = (timeout_ms < 0.0) ? 1000.0 : std::min(timeout_ms, 1000.0);
    std::this_thread::sleep_for(std::chrono::duration<double, std::milli>(capped));
}

auto Surface::save_snapshot(const std::string &path) -> Result<bool> {
    const std::uint8_t *px = data();
    if (px == nullptr) {
        return Result<bool>{
            make_error_raw(ErrorCode::GeneralNotSupported,
                           "save_snapshot: Surface::data() returned nullptr (framebuffer capture unavailable)")};
    }
    const auto sz = framebuffer_size();
    const auto r = write_png(path.c_str(), static_cast<int>(sz.width), static_cast<int>(sz.height), px);
    if (!r) {
        return Result<bool>{r.error()};
    }
    return Result<bool>{true};
}

}  // namespace aurora
