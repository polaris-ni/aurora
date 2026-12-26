#include "aurora/window/platform.h"

// linux_platform.cpp — `platform.h` 内联函数的 Linux 侧实现载体。
//
// 为何独立 TU：GTK 配置启发式要读 settings.ini，若把 <fstream>/<cstdlib>/<string> 与逐行解析
// 留在公共头，所有平台消费者都会被拖进文件流头与解析代码。故声明留在公共头、实现落在本 TU
// ——与 win32_platform.cpp / macos_platform.cpp 同一纪律。
#ifdef AURORA_PLATFORM_LINUX

#include <cstdlib>
#include <fstream>
#include <string>

namespace aurora::detail {

namespace {

/// @brief 读取一份 GTK settings.ini 的全部文本（路径拼接与打开逻辑集中于此）。
/// @param version GTK 配置目录名（`gtk-4.0` / `gtk-3.0`）。
/// @return 打开成功且有内容时返回逐行拼接文本；文件不存在或为空时返回空串。
auto read_gtk_settings_lines(const char *version) -> std::string {
    const char *xdg = std::getenv("XDG_CONFIG_HOME");
    const char *home = std::getenv("HOME");
    const std::string base =
        (xdg != nullptr && *xdg != '\0') ? std::string(xdg) : std::string(home == nullptr ? "" : home) + "/.config";
    std::ifstream in(base + "/" + version + "/settings.ini");
    if (!in.is_open()) {
        return {};
    }
    std::string content;
    std::string line;
    while (std::getline(in, line)) {
        content += line;
        content.push_back('\n');
    }
    return content;
}

}  // namespace

auto linux_os_color_scheme() -> ColorScheme {
    // 契约（platform.h 头注）：读 $XDG_CONFIG_HOME/gtk-{4.0,3.0}/settings.ini（缺省
    // ~/.config/...），gtk-application-prefer-dark-theme=true 或 gtk-theme 含 -dark 后缀
    // 判 Dark，其余判 Light；两版配置都读不到时返回 Unspecified 交调用方回落。
    for (const char *ver : {"gtk-4.0", "gtk-3.0"}) {
        const std::string content = read_gtk_settings_lines(ver);
        if (content.empty()) {
            continue;
        }
        const bool prefer_dark =
            content.find("gtk-application-prefer-dark-theme") != std::string::npos &&
            content.find("true") != std::string::npos;
        const bool dark_theme =
            content.find("gtk-theme") != std::string::npos && content.find("-dark") != std::string::npos;
        return (prefer_dark || dark_theme) ? ColorScheme::Dark : ColorScheme::Light;
    }
    return ColorScheme::Unspecified;
}

auto linux_os_accessibility_settings() -> AccessibilitySettings {
    // 与 os_color_scheme() 读同一份 GTK settings.ini：
    // - `gtk-enable-animations=false`：GTK 侧的「减弱动效」（GNOME 的无障碍开关写的就是这一键）。
    // - `gtk-theme` 含 `HighContrast`：高对比只是主题名约定（无专用键），与判 `-dark` 同一档证据。
    // 字号缩放无统一读点（dconf 不引入 D-Bus），保持默认 1.0。
    AccessibilitySettings settings;
    for (const char *ver : {"gtk-4.0", "gtk-3.0"}) {
        const std::string content = read_gtk_settings_lines(ver);
        if (content.empty()) {
            continue;
        }
        if (content.find("gtk-enable-animations") != std::string::npos &&
            content.find("false") != std::string::npos) {
            settings.reduce_motion = true;
        }
        if (content.find("gtk-theme") != std::string::npos && content.find("HighContrast") != std::string::npos) {
            settings.high_contrast = true;
        }
        return settings;
    }
    return settings;
}

}  // namespace aurora::detail

#endif
