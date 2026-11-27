// WASM/HTML5 拖放桥：把浏览器 `DataTransfer` 的四态会话接到 Aurora 的
// `SystemDropEvent` + `DragAction` 契约上（specification/06-app-platform.md §8.9）。
//
// 为什么单独成 TU：Emscripten 的 `html5.h` 没有 dragenter/dragover/dragleave/drop/dragstart 回调，
// 必须经 EM_JS 挂原生监听器；这些 JS 片段和 `extern "C"` 结算口都属于实现细节，不能进安装头。
// 折算逻辑仍全部在零平台头的 `system_drag_translate.h`，本 TU 只做原生值搬运与事件投递。
//
// 数据口径（用户已裁定）：浏览器 `File` 是内存字节 + 文件名，不是宿主路径，故拖入文件按
// `File.type`（空类型落 `application/octet-stream`）作 MIME 暴露原始字节；`files()` 在
// WASM 恒空，不做 `file://` 伪路径。文件读取是异步的（`file.arrayBuffer()`），JS 侧读齐后
// 才提交 Drop，C++ 侧因此拿到的是 `from_bytes` 的内存载荷，不引入跨帧悬空引用。

#include "aurora/core/platform.h"

#if defined(AURORA_PLATFORM_WASM) && defined(AURORA_BACKEND_WASM)

#include <emscripten.h>

#include <cstdlib>
#include <cstring>
#include <span>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "aurora/event/detail/system_drag_backend.h"
#include "aurora/event/detail/system_drag_ingress.h"
#include "aurora/event/event.h"
#include "aurora/window/detail/system_drag_translate.h"
#include "aurora/window/wasm_surface.h"

namespace aurora::detail {

namespace {

// @brief 一次 `DataTransfer` 条目：MIME + 原始字节（`is_text` 决定 JS 侧 setData / File 的写法）。
struct WasmDragEntry {
    std::string mime;
    std::vector<std::uint8_t> bytes;
    bool is_text = false;
};

// @brief drop 提交前由 JS 逐条登记的资源（按 Surface 暂存，避免进程级单槽在多窗口串台）。
[[nodiscard]] auto wasm_drag_scratch() -> std::unordered_map<std::intptr_t, std::vector<WasmDragEntry>> & {
    static std::unordered_map<std::intptr_t, std::vector<WasmDragEntry>> table;
    return table;
}

// @brief 拖出要约在 `dragstart` 之前由 C++ 暂存（浏览器要求 setData 在 dragstart 同步完成）。
struct PendingOffer {
    std::vector<WasmDragEntry> entries;
    DragAction default_action = DragAction::Copy;
};

[[nodiscard]] auto wasm_pending_offer() -> PendingOffer & {
    static PendingOffer offer;
    return offer;
}

// ⚠️ wasm 堆交接：JS 侧 `UTF8ToString` / `HEAPU8.set` 认的就是这段线性内存，地址以
// `std::intptr_t` 过界，手工分配与 reinterpret_cast 是该边界的固有形态。
// NOLINTBEGIN(cppcoreguidelines-owning-memory, cppcoreguidelines-no-malloc, cppcoreguidelines-pro-type-reinterpret-cast, performance-no-int-to-ptr, -warnings-as-errors)

// @brief JS 侧申请交接缓冲（仅用于拖入条目；JS 用完即经 `aurora_wasm_drag_free` 归还）。
extern "C" EMSCRIPTEN_KEEPALIVE auto aurora_wasm_drag_alloc(int bytes) -> std::intptr_t {
    if (bytes <= 0) {
        return 0;
    }
    return reinterpret_cast<std::intptr_t>(std::malloc(static_cast<std::size_t>(bytes)));
}

// @brief 归还交接缓冲（JS 侧成功与异常路径共用）。
extern "C" EMSCRIPTEN_KEEPALIVE auto aurora_wasm_drag_free(std::intptr_t address) -> void {
    std::free(reinterpret_cast<void *>(address));
}

// @brief JS 登记一条 drop 条目；`kind` 0 = 文本（UTF-8），1 = 文件字节。
//
// 文本条目的 DOM 格式名在此折算成规范 MIME（未登记的别名 / 私有格式直接丢弃）；文件条目的
// MIME 由浏览器 `File.type` 给出，按原样收下——它不是 MIME 表词汇，而是浏览器自己的类型标识。
extern "C" EMSCRIPTEN_KEEPALIVE auto aurora_wasm_drag_add_entry(std::intptr_t surface, int kind,
                                                                 std::intptr_t mime_ptr, int mime_len,
                                                                 std::intptr_t data_ptr, int data_len) -> void {
    if (mime_ptr == 0 || data_ptr == 0 || mime_len <= 0 || data_len < 0) {
        return;
    }
    const auto *mime_first = reinterpret_cast<const char *>(mime_ptr);
    const std::span<const char> mime_view{mime_first, static_cast<std::size_t>(mime_len)};
    const std::string raw{mime_view.begin(), mime_view.end()};
    const bool is_text = (kind == 0);
    std::string mime = raw;
    if (is_text) {
        const auto mapped = drag::mime_from_wasm_data_transfer_type(raw);
        if (!mapped.has_value()) {
            return;  // 未登记格式不猜、不兜底成空 MIME
        }
        mime = *mapped;
    }
    const auto *data_first = reinterpret_cast<const std::uint8_t *>(data_ptr);
    const std::span<const std::uint8_t> data_view{data_first, static_cast<std::size_t>(data_len)};
    WasmDragEntry entry;
    entry.mime = std::move(mime);
    entry.bytes.assign(data_view.begin(), data_view.end());
    entry.is_text = is_text;
    wasm_drag_scratch()[surface].push_back(std::move(entry));
}

// NOLINTEND(cppcoreguidelines-owning-memory, cppcoreguidelines-no-malloc, cppcoreguidelines-pro-type-reinterpret-cast, performance-no-int-to-ptr, -warnings-as-errors)

// @brief 把一组条目写成 JS 侧要约（由 `aurora_wasm_drag_take_offer` 在 dragstart 同步调用）。
// clang-format off
EM_JS(void, au_wasm_drag_offer_begin_js, (std::intptr_t surface), {
    if (globalThis.__auroraDrag === undefined) {
        globalThis.__auroraDrag = {offers: {}, listeners: {}, offerBits: {}};
    }
    globalThis.__auroraDrag.offers[String(surface)] = [];
});
// clang-format on

// @brief 往 JS 侧要约追加一条；`is_text` 决定 `setData` 还是 `items.add(File)`。
// clang-format off
EM_JS(void, au_wasm_drag_offer_add_js,
      (std::intptr_t surface, std::intptr_t mime_ptr, int mime_len, std::intptr_t data_ptr, int data_len, int is_text), {
          const mime = UTF8ToString(mime_ptr, mime_len);
          const bytes = Array.from(HEAPU8.subarray(data_ptr, data_ptr + data_len));
          const key = String(surface);
          if (globalThis.__auroraDrag === undefined || globalThis.__auroraDrag.offers[key] === undefined) {
              return;
          }
          globalThis.__auroraDrag.offers[key].push({mime: mime, bytes: bytes, isText: is_text !== 0});
      });
// clang-format on

// @brief JS 侧要约封口，同时记下源侧允许的 DOM 动作位。
// clang-format off
EM_JS(void, au_wasm_drag_offer_end_js, (std::intptr_t surface, int effect_bits), {
    if (globalThis.__auroraDrag !== undefined) {
        globalThis.__auroraDrag.offerBits = globalThis.__auroraDrag.offerBits || {};
        globalThis.__auroraDrag.offerBits[String(surface)] = effect_bits;
    }
});
// clang-format on

// @brief 在 canvas 上挂原生 DnD 监听器；浏览器事件只在 JS 侧到达，这里完成必要的值搬运。
// clang-format off
EM_JS(void, au_wasm_drag_listen_js, (std::intptr_t surface, const char *selector), {
    if (globalThis.__auroraDrag === undefined) {
        globalThis.__auroraDrag = {offers: {}, listeners: {}, offerBits: {}};
    }
    const sel = UTF8ToString(selector);
    const element = document.querySelector(sel);
    if (element === null) {
        return;
    }
    const key = String(surface) + '|' + sel;
    if (globalThis.__auroraDrag.listeners[key] !== undefined) {
        return;
    }
    const listeners = [];
    const add = (name, fn) => {
        element.addEventListener(name, fn, false);
        listeners.push([name, fn]);
    };
    const effectBits = (text) => {
        const value = text || "";
        let bits = 0;
        if (value.indexOf('copy') >= 0) {
            bits |= 1;
        }
        if (value.indexOf('move') >= 0) {
            bits |= 2;
        }
        if (value.indexOf('link') >= 0) {
            bits |= 4;
        }
        return bits;
    };
    const dropEffectName = (bits) => (bits === 1 ? 'copy' : bits === 2 ? 'move' : bits === 4 ? 'link' : 'none');
    const allowedName = (bits) => {
        if (bits === 1) {
            return 'copy';
        }
        if (bits === 2) {
            return 'move';
        }
        if (bits === 4) {
            return 'link';
        }
        if (bits === 3) {
            return 'copyMove';
        }
        if (bits === 5) {
            return 'copyLink';
        }
        if (bits === 6) {
            return 'linkMove';
        }
        if (bits === 7) {
            return 'all';
        }
        return 'none';
    };
    const flags = (ev) => ((ev.shiftKey ? 1 : 0) | (ev.ctrlKey ? 2 : 0) | (ev.altKey ? 4 : 0) |
                           (ev.metaKey ? 8 : 0));
    const point = (ev) => {
        const rect = element.getBoundingClientRect();
        return [Math.round(ev.clientX - rect.left), Math.round(ev.clientY - rect.top)];
    };
    const phase = (ev, code) => {
        const xy = point(ev);
        const allowed = _aurora_wasm_drag_phase(surface, code, xy[0], xy[1], flags(ev),
                                                 effectBits(ev.dataTransfer ? ev.dataTransfer.effectAllowed : ""));
        const name = dropEffectName(allowed);
        if (ev.dataTransfer) {
            ev.dataTransfer.dropEffect = name;
        }
        // 合成 DragEvent 的 DataTransfer 在 headless 里不保留 dropEffect 赋值，故另留一条
        // 折算结果供真机驱动断言；真实拖拽仍照常写 DOM 属性。
        if (globalThis.__auroraDragTrace !== undefined) {
            globalThis.__auroraDragTrace.push('effect=' + code + ':' + name);
        }
    };
    add('dragenter', (ev) => {
        ev.preventDefault();
        phase(ev, 0);
    });
    add('dragover', (ev) => {
        ev.preventDefault();
        phase(ev, 1);
    });
    add('dragleave', (ev) => {
        ev.preventDefault();
        phase(ev, 2);
    });
    add('dragstart', (ev) => {
        const bits = _aurora_wasm_drag_take_offer(surface);
        if (bits === 0) {
            ev.preventDefault();
            return;
        }
        if (ev.dataTransfer) {
            ev.dataTransfer.effectAllowed = allowedName(bits);
        }
        const items = (globalThis.__auroraDrag.offers[String(surface)] || []);
        for (const item of items) {
            if (item.isText) {
                ev.dataTransfer.setData(item.mime, new TextDecoder().decode(new Uint8Array(item.bytes)));
            } else {
                ev.dataTransfer.items.add(new File([new Uint8Array(item.bytes)], 'aurora-drag', {type: item.mime}));
            }
        }
    });
    add('dragend', (ev) => {
        const name = ev.dataTransfer ? ev.dataTransfer.dropEffect : 'none';
        const bits = name === 'copy' ? 1 : name === 'move' ? 2 : name === 'link' ? 4 : 0;
        _aurora_wasm_drag_end(surface, bits);
    });
    add('drop', (ev) => {
        ev.preventDefault();
        const dt = ev.dataTransfer;
        if (dt === null) {
            return;
        }
        const enqueue = (mime, bytes, isText) => {
            const mime_len = lengthBytesUTF8(mime) + 1;
            const mime_ptr = _aurora_wasm_drag_alloc(mime_len);
            const data_ptr = _aurora_wasm_drag_alloc(bytes.length || 1);
            if (mime_ptr === 0 || data_ptr === 0) {
                _aurora_wasm_drag_free(mime_ptr);
                _aurora_wasm_drag_free(data_ptr);
                return;
            }
            stringToUTF8(mime, mime_ptr, mime_len);
            HEAPU8.set(bytes, data_ptr);
            _aurora_wasm_drag_add_entry(surface, isText ? 0 : 1, mime_ptr, mime_len - 1, data_ptr, bytes.length);
            _aurora_wasm_drag_free(mime_ptr);
            _aurora_wasm_drag_free(data_ptr);
        };
        const utf8 = (text) => {
            const encoded = unescape(encodeURIComponent(text));
            const bytes = new Uint8Array(encoded.length);
            for (let i = 0; i < encoded.length; ++i) {
                bytes[i] = encoded.charCodeAt(i) & 0xFF;
            }
            return bytes;
        };
        const entries = [];
        for (const type of dt.types) {
            if (type === 'Files') {
                continue;  // 文件项按 File.type 单独处理，不把 `Files` 当作 MIME
            }
            const text = dt.getData(type);
            if (text.length > 0) {
                entries.push([type, utf8(text), true]);
            }
        }
        const submit = () => {
            for (const entry of entries) {
                enqueue(entry[0], entry[1], entry[2]);
            }
            const xy = point(ev);
            _aurora_wasm_drag_phase(surface, 3, xy[0], xy[1], flags(ev), effectBits(dt.effectAllowed));
        };
        const files = Array.from(dt.files || []);
        if (files.length === 0) {
            submit();
            return;
        }
        Promise.all(files.map((file) => file.arrayBuffer()))
            .then((buffers) => {
                for (let i = 0; i < files.length; ++i) {
                    entries.push([files[i].type || 'application/octet-stream', new Uint8Array(buffers[i]), false]);
                }
                submit();
            })
            .catch(() => {
                // 文件读取失败仍有兜底：只提交文本条目，不把异常吞成一整个丢失的 drop。
                submit();
            });
    });
    globalThis.__auroraDrag.listeners[key] = listeners;
});
// clang-format on

// @brief 与 `au_wasm_drag_listen_js` 配对的卸载口。
// clang-format off
EM_JS(void, au_wasm_drag_unlisten_js, (std::intptr_t surface, const char *selector), {
    if (globalThis.__auroraDrag === undefined) {
        return;
    }
    const sel = UTF8ToString(selector);
    const key = String(surface) + '|' + sel;
    const listeners = globalThis.__auroraDrag.listeners[key];
    if (listeners !== undefined) {
        const element = document.querySelector(sel);
        if (element !== null) {
            for (const pair of listeners) {
                element.removeEventListener(pair[0], pair[1], false);
            }
        }
        delete globalThis.__auroraDrag.listeners[key];
    }
    delete globalThis.__auroraDrag.offers[String(surface)];
});
// clang-format on

// @brief JS 提交一次四态相位；返回目标写定的允许动作位（供 JS 回写 dropEffect）。
extern "C" EMSCRIPTEN_KEEPALIVE auto aurora_wasm_drag_phase(std::intptr_t surface, int phase, int x, int y,
                                                             int modifier_flags, int effect_bits) -> int {
    SystemDropPhase mapped = SystemDropPhase::Leave;  // 未知相位由上方 default 提前返回，此处仅初始化
    switch (phase) {
        case 0:
            mapped = SystemDropPhase::Enter;
            break;
        case 1:
            mapped = SystemDropPhase::Over;
            break;
        case 2:
            mapped = SystemDropPhase::Leave;
            break;
        case 3:
            mapped = SystemDropPhase::Drop;
            break;
        default:
            return 0;
    }
    SystemDropEvent event;
    event.phase = mapped;
    event.position = Point{.x = static_cast<float>(x), .y = static_cast<float>(y)};
    event.modifiers = drag::modifiers_from_wasm_drag_flags((modifier_flags & 1) != 0, (modifier_flags & 2) != 0,
                                                            (modifier_flags & 4) != 0, (modifier_flags & 8) != 0);
    event.proposed = system_drag::proposed_action_for(
        event.modifiers, drag::action_from_wasm_effect_bits(static_cast<std::uint32_t>(effect_bits)));

    auto &entries = wasm_drag_scratch()[surface];
    if (mapped == SystemDropPhase::Drop) {
        std::unordered_map<std::string, std::vector<std::uint8_t>> data;
        for (const WasmDragEntry &entry : entries) {
            if (!data.contains(entry.mime)) {
                event.formats.push_back(entry.mime);  // 先序即优先级；同名格式只认第一条
                data.emplace(entry.mime, entry.bytes);
            }
        }
        event.payload = DragPayload::from_bytes(std::move(data));
    }
    entries.clear();

    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast, performance-no-int-to-ptr)
    auto *const target = reinterpret_cast<WasmSurface *>(surface);
    const auto sink = [target](SystemDropEvent &e) -> DragAction {
        if (target == nullptr) {
            return DragAction::None;
        }
        target->dispatch_wasm_drop(e);
        return e.allowed;
    };
    const DragAction allowed = system_drag::ingress::dispatch(event, sink);
    return static_cast<int>(drag::wasm_effect_bits_from_action(allowed));
}

// @brief dragstart 时把 C++ 暂存的要约搬进 JS（浏览器只在此刻允许写 dataTransfer）。
extern "C" EMSCRIPTEN_KEEPALIVE auto aurora_wasm_drag_take_offer(std::intptr_t surface) -> int {
    PendingOffer &offer = wasm_pending_offer();
    if (offer.entries.empty()) {
        return 0;  // 没有要约：JS 侧 preventDefault，不发起无数据的拖放
    }
    au_wasm_drag_offer_begin_js(surface);
    // NOLINTBEGIN(cppcoreguidelines-owning-memory, cppcoreguidelines-no-malloc, cppcoreguidelines-pro-type-reinterpret-cast, performance-no-int-to-ptr, -warnings-as-errors)
    for (const WasmDragEntry &entry : offer.entries) {
        const int mime_len = static_cast<int>(entry.mime.size());
        const int data_len = static_cast<int>(entry.bytes.size());
        const auto mime_ptr = reinterpret_cast<std::intptr_t>(std::malloc(static_cast<std::size_t>(mime_len) + 1U));
        const auto data_ptr = reinterpret_cast<std::intptr_t>(std::malloc(static_cast<std::size_t>(data_len) + 1U));
        if (mime_ptr == 0 || data_ptr == 0) {
            std::free(reinterpret_cast<void *>(mime_ptr));
            std::free(reinterpret_cast<void *>(data_ptr));
            continue;
        }
        std::memcpy(reinterpret_cast<void *>(mime_ptr), entry.mime.data(), static_cast<std::size_t>(mime_len));
        std::memcpy(reinterpret_cast<void *>(data_ptr), entry.bytes.data(), static_cast<std::size_t>(data_len));
        au_wasm_drag_offer_add_js(surface, mime_ptr, mime_len, data_ptr, data_len, entry.is_text ? 1 : 0);
        std::free(reinterpret_cast<void *>(mime_ptr));
        std::free(reinterpret_cast<void *>(data_ptr));
    }
    // NOLINTEND(cppcoreguidelines-owning-memory, cppcoreguidelines-no-malloc, cppcoreguidelines-pro-type-reinterpret-cast, performance-no-int-to-ptr, -warnings-as-errors)
    const auto bits = drag::wasm_effect_bits_from_action(offer.default_action);
    au_wasm_drag_offer_end_js(surface, static_cast<int>(bits));
    offer = PendingOffer{};
    return static_cast<int>(bits);
}

// @brief dragend 结算拖出会话（首登记者赢：程序化 cancel 之后到达的 dragend 自然作废）。
extern "C" EMSCRIPTEN_KEEPALIVE auto aurora_wasm_drag_end(std::intptr_t /*surface*/, int effect_bits) -> void {
    if (effect_bits == 0) {
        complete_drag_out_session(SystemDragOutcome::Cancelled, DragAction::None);
        return;
    }
    complete_drag_out_session(SystemDragOutcome::Succeeded, drag::action_from_wasm_effect_bits(static_cast<std::uint32_t>(effect_bits)));
}

}  // namespace

auto wasm_drag_install(const std::intptr_t surface, const char *const canvas_selector) -> void {
    static bool backend_registered = false;
    if (!backend_registered) {
        backend_registered = true;
        SystemDragOutBackend backend;
        backend.begin = [](const DragOffer &offer) -> bool {
            PendingOffer &pending = wasm_pending_offer();
            pending = PendingOffer{};
            pending.default_action = offer.default_action;
            for (const std::string &mime : offer.formats) {
                Result<std::vector<std::uint8_t>> result = offer.provide(mime);
                if (!result.ok()) {
                    continue;  // 某一格式取不到就少广告一种，不把失败伪装成空载荷
                }
                WasmDragEntry entry;
                entry.mime = mime;
                entry.bytes = std::move(result.value());
                entry.is_text = mime.starts_with("text/");
                pending.entries.push_back(std::move(entry));
            }
            return !pending.entries.empty();
        };
        backend.cancel = []() -> void { wasm_pending_offer() = PendingOffer{}; };
        register_system_drag_out_backend(std::move(backend));
    }
    au_wasm_drag_listen_js(surface, canvas_selector);
}

auto wasm_drag_uninstall(const std::intptr_t surface, const char *const canvas_selector) -> void {
    au_wasm_drag_unlisten_js(surface, canvas_selector);
}

}  // namespace aurora::detail

#endif  // AURORA_PLATFORM_WASM && AURORA_BACKEND_WASM
