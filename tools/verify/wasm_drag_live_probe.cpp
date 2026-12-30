// ============================================================
// wasm_drag_live_probe — WASM/HTML5 DataTransfer 拖放桥浏览器真机探针
// ------------------------------------------------------------
// 证明对象（specification/06-app-platform/08-platform-shell-5.md §8.9）：
//   ① `dragenter` / `dragover` / `dragleave` / `drop` 经 EM_JS 监听器投进
//      `SystemDropEvent` 四态，并从 `DataTransfer.types` 折出规范 MIME；
//   ② `dropEffect` 回写目标写定的 `allowed`（accept 查询 → 折算器）；合成事件另记折算名到页面
//      trace，供驱动断言（headless 的合成 DataTransfer 不保留 DOM 属性赋值）；
//   ③ 文本文件与 `File` 字节按 MIME 到达控件，`files()` 在 Wasm 恒空；
//   ④ `dragstart` 从 C++ 要约同步写 `dataTransfer`，`dragend` 结算终态。
//
// 不进 CTest：需要真实浏览器 DOM 事件环与 DataTransfer。判据由随库的
// `wasm_drag_cdp_drive.mjs` 驱动，逐条以 `RES|pass|id|detail` 输出。
//
// 构建：cmake --build build-wasm --target aurora_verify_wasm_drag
// 运行：node tools/verify/wasm_drag_cdp_drive.mjs（产物须走本地 HTTP）
// ============================================================

#include <emscripten.h>

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "aurora/app/mime_types.h"
#include "aurora/aurora.h"

namespace au = aurora;

namespace {

/// @brief 把一条观测写进页面全局，供 CDP 读取（不依赖像素 OCR）。
auto trace(const std::string &line) -> void {
#ifdef __clang__
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdollar-in-identifier-extension"
#endif
    // clang-format off
    EM_ASM({
        if (globalThis.__auroraDragTrace === undefined) { globalThis.__auroraDragTrace = []; }
        globalThis.__auroraDragTrace.push(UTF8ToString($0));
        document.title = 'aurora-wasm-drag ready';
    }, line.c_str());
    // clang-format on
#ifdef __clang__
#pragma clang diagnostic pop
#endif
}

auto join(const std::vector<std::string> &items) -> std::string {
    std::string out;
    for (const std::string &item : items) {
        if (!out.empty()) {
            out += ',';
        }
        out += item;
    }
    return out;
}

class DropProbe final : public au::LeafWidget {
  public:
    [[nodiscard]] auto type_name() const -> const char * override { return "DropProbe"; }

  protected:
    auto on_layout(const au::Constraints & /*c*/, const au::BuildContext & /*ctx*/) -> au::Size override {
        return au::Size{.width = 600.0F, .height = 400.0F};
    }
    auto on_paint(au::Painter & /*p*/, const au::Rect & /*bounds*/, const au::BuildContext & /*ctx*/) -> void override {
    }

    [[nodiscard]] auto query_system_drag_accept(const std::vector<std::string> &formats) -> au::DragAction override {
        (void)formats;
        return au::DragAction::Copy;
    }

    auto on_system_drop(au::SystemDropEvent &e) -> void override {
        std::string line = "phase=" + std::to_string(static_cast<int>(e.phase)) + " formats=" + join(e.formats) +
                           " proposed=" + std::to_string(static_cast<int>(e.proposed)) +
                           " allowed=" + std::to_string(static_cast<int>(e.allowed));
        if (e.phase == au::SystemDropPhase::Drop) {
            const auto text = e.text();
            line += " text=" + (text.ok() ? text.value() : std::string{"<err>"});
            const auto bytes = e.bytes("application/octet-stream");
            line += " filebytes=" + std::to_string(bytes.ok() ? bytes.value().size() : 0U);
            const auto files = e.files();
            line += " files=" + std::to_string(files.ok() ? files.value().size() : 0U);
        }
        trace(line);
    }

    [[nodiscard]] auto on_provide_drag() -> std::optional<au::DragOffer> override {
        au::DragOffer offer;
        offer.formats = {std::string{au::AURORA_MIME_TEXT_PLAIN}};
        offer.provide = [](const std::string &mime) -> au::Result<std::vector<std::uint8_t>> {
            if (mime != au::AURORA_MIME_TEXT_PLAIN) {
                return au::make_error_raw(au::ErrorCode::GeneralInvalidArgument, "unsupported mime");
            }
            const std::string payload = "from-aurora";
            return std::vector<std::uint8_t>(payload.begin(), payload.end());
        };
        return offer;
    }

    auto on_system_drag_end(au::SystemDragOutcome outcome, au::DragAction action) -> void override {
        trace(std::string{"end="} + std::to_string(static_cast<int>(outcome)) +
              " action=" + std::to_string(static_cast<int>(action)));
    }
};

}  // namespace

// NOLINTNEXTLINE(bugprone-exception-escape) 浏览器页面无异常出口（验收脚本侧读未捕获日志）
auto main() -> int {
    auto target = std::make_shared<DropProbe>();
    au::Node root{target};
    auto started = std::make_shared<bool>(false);

    au::App()
        .title("aurora-wasm-drag")
        .size(800, 600)
        .view(std::move(root))
        .on_frame([target, started]() -> void {
            if (*started) {
                return;
            }
            *started = true;
            const auto result = target->begin_system_drag();
            trace(std::string{"offer="} + (result.ok() ? "ok" : "err"));
        })
        .run();
    return 0;
}
