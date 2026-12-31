// 客户端自绘装饰（CSD）—— X11 真机验收探针（人工触发的验收工具，不进 CTest）
// ============================================================================
// 用途：在**真实 X server** 上验证 X11Surface 的自绘装饰路径端到端可用：
//   A) DecorationPolicy::ClientSide → _MOTIF_WM_HINTS 撤 WM 口沿后，标题栏带
//      真正绘出（AdwaitaDark 预设底色像素级比对），content_inset 上报栏高；
//   B) Auto（SSD）→ content_inset 恒零、装饰不入侵应用内容（WM 口沿原样）；
//   C) Frameless → 同 B 的零 inset 口径。
// 判定全部离屏（DEBUG 构建的 data() 直读 Painter 缓冲，不依赖窗口映射）。
// 悬停 / 按压 / 拖拽 / 双击的手工目视段不进本探针（见 codespec/manual-test/10-window.md）。
//
// 构建（方式 ① CMake 目标，推荐）：
//   cmake -S . -B build-verify -G Ninja -DCMAKE_BUILD_TYPE=Release
//         -DAURORA_BACKEND_X11=ON -DAURORA_ENABLE_DEBUG=ON -DAURORA_BUILD_VERIFY_TOOLS=ON
//   cmake --build build-verify --target aurora_verify_x11_csd
// 构建（方式 ② 手写命令，须先有一个 DEBUG+X11 构建目录 build-x11-dbg）：
//   g++ -std=c++20 -DAURORA_BACKEND_X11 -DAURORA_ENABLE_DEBUG -DAURORA_PLATFORM_LINUX
//       -I include tools/verify/x11_csd_live_probe.cpp -o /tmp/x11_csd_live_probe
//       build-x11-dbg/libaurora.a build-x11-dbg/third_party/harfbuzz/libharfbuzz.a
//       build-x11-dbg/third_party/freetype/libfreetype.a -lX11 -lz -lpthread -ldl -lm
//
// 运行：DISPLAY=:0 ./aurora_verify_x11_csd        （退出码 0=全过 1=判据失败 2=环境不支持）
//
// 注意：像素判据依赖 AURORA_ENABLE_DEBUG=ON 构建（data() 才暴露帧缓冲）。

#include <cmath>
#include <iomanip>
#include <sstream>
#include <string>

#include "aurora/core/log.h"
#include "aurora/window/x11_surface.h"

using namespace aurora;

namespace {

// 探针的通过 / 总计计数：匿名命名空间内的进程私有记账（无跨 TU 可见性、无初始化顺序问题），
// 就地豁免非 const 全局（同 x11_cursor_live_probe 对 Xlib C ABI 裸数组的豁免先例）。
// NOLINTNEXTLINE(cppcoreguidelines-avoid-non-const-global-variables)
int g_checks = 0;
// NOLINTNEXTLINE(cppcoreguidelines-avoid-non-const-global-variables)
int g_pass = 0;

// raw 通道无格式控制，仿 bench_common.h ffmt 自定精度以对齐原 printf 输出。
auto fixed1(double v) -> std::string {
    std::ostringstream o;
    o << std::fixed << std::setprecision(1) << v;
    return o.str();
}

auto hex6(std::uint32_t v) -> std::string {
    std::ostringstream o;
    o << std::uppercase << std::hex << std::setw(6) << std::setfill('0') << v;
    return o.str();
}

void check(bool ok, const char *name) {
    ++g_checks;
    if (ok) {
        ++g_pass;
        AURORA_LOG_RAW("verify", "[PASS] ", name, "\n");
    } else {
        AURORA_LOG_RAW("verify", "[FAIL] ", name, "\n");
    }
}

std::uint32_t pixel_at(const X11Surface &surf, int x, int y) {
    const int w = static_cast<int>(surf.size().width * surf.scale_factor());
    const std::uint8_t *d = surf.data();
    const std::size_t off =
        ((static_cast<std::size_t>(y) * static_cast<std::size_t>(w)) + static_cast<std::size_t>(x)) * 4U;
    // data() 是帧缓冲裸数组（DEBUG 构建暴露，长度 = w×h×4，X11Surface 契约定死），按偏移就地豁免。
    // NOLINTBEGIN(cppcoreguidelines-pro-bounds-pointer-arithmetic)
    return static_cast<std::uint32_t>(d[off]) | (static_cast<std::uint32_t>(d[off + 1]) << 8U) |
           (static_cast<std::uint32_t>(d[off + 2]) << 16U);
    // NOLINTEND(cppcoreguidelines-pro-bounds-pointer-arithmetic)
}

/// @brief 绘一帧：整幅填白（应用内容），present 后由装饰层幂等覆绘标题栏带。
void paint_content(X11Surface &surf) {
    (void)surf.begin_frame(320, 200);
    Painter &p = surf.painter();
    p.fill_rect(Rect{.origin = Point{.x = 0.0F, .y = 0.0F}, .size = Size{.width = 320.0F, .height = 200.0F}},
                Color{255, 255, 255, 255});
    (void)surf.present();
}

}  // namespace

int main() {
    // ---- A) ClientSide：CSD 标题栏带真绘出 + 安全区上报 ----------------------
    WindowStyleOptions client;
    client.decoration = DecorationPolicy::ClientSide;
    client.title_bar = TitleBarStyle::from_preset(CsdPreset::AdwaitaDark);
    {
        X11Surface surf(320, 200, "csd-probe-client", client, WindowVisibility::Hidden);
        if (!surf.is_available()) {
            AURORA_LOG_RAW("verify", "SKIP: no X display\n");
            return 2;
        }
        const EdgeInsets inset = surf.content_inset();
        AURORA_LOG_RAW("verify", "content_inset: top=", fixed1(inset.top), " left=", fixed1(inset.left),
                       " right=", fixed1(inset.right), " bottom=", fixed1(inset.bottom), "\n");
        check(std::fabs(inset.top - 36.0F) < 0.01F && inset.left == 0.0F && inset.right == 0.0F,
              "client-side content_inset reports title bar height only");
        paint_content(surf);
        const std::uint32_t band = pixel_at(surf, 10, 10);
        const std::uint32_t below = pixel_at(surf, 10, 100);
        AURORA_LOG_RAW("verify", "band=", hex6(band), " below=", hex6(below), " (expect 303030 / FFFFFF)\n");
        check(band == 0x303030U, "client-side title bar band painted with AdwaitaDark bg");
        check(below == 0xFFFFFFU, "client-side app content area not invaded by decoration");
    }

    // ---- B) Auto：SSD 口沿保留，装饰零入侵 ----------------------------------
    {
        WindowStyleOptions auto_ssd;
        auto_ssd.title_bar = client.title_bar;
        X11Surface surf(320, 200, "csd-probe-auto", auto_ssd, WindowVisibility::Hidden);
        if (!surf.is_available()) {
            AURORA_LOG_RAW("verify", "SKIP: no X display\n");
            return 2;
        }
        const EdgeInsets inset = surf.content_inset();
        check(inset.top == 0.0F && inset.left == 0.0F && inset.right == 0.0F && inset.bottom == 0.0F,
              "auto(ssd) content_inset stays zero");
        paint_content(surf);
        check(pixel_at(surf, 10, 10) == 0xFFFFFFU, "auto(ssd) decoration draws nothing into content");
    }

    // ---- C) Frameless：无装饰无热区，口径同 SSD ------------------------------
    {
        WindowStyleOptions frameless;
        frameless.decoration = DecorationPolicy::Frameless;
        X11Surface surf(320, 200, "csd-probe-frameless", frameless, WindowVisibility::Hidden);
        if (!surf.is_available()) {
            AURORA_LOG_RAW("verify", "SKIP: no X display\n");
            return 2;
        }
        const EdgeInsets inset = surf.content_inset();
        check(inset.top == 0.0F && inset.left == 0.0F && inset.right == 0.0F && inset.bottom == 0.0F,
              "frameless content_inset stays zero");
        paint_content(surf);
        check(pixel_at(surf, 10, 10) == 0xFFFFFFU, "frameless decoration draws nothing");
    }

    AURORA_LOG_RAW("verify", "checks=", g_checks, " pass=", g_pass, "\n");
    return (g_pass == g_checks) ? 0 : 1;
}
