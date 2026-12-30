// ============================================================================
// known_enums — single source of truth (SSOT) for the toolchain "known enums" registry
// ----------------------------------------------------------------------------
// Consumers: tools/gen/gen_api.cpp (writes the enums section of aurora_api.json),
//            tools/servers/aurora_mcp.cpp, tools/servers/aurora_cli.cpp,
//            tools/servers/aurora_lsp.cpp (completion and validation).
//
// Maintenance rules:
// 1. The curated table only lists real public `enum class` types. Key = the enum's flat
//    `short_name()` (which also appears in property descriptors' `props[].type`); the member list
//    and the C++ qualified name (`cpp_qualifier()`, relative to `namespace aurora`) are both derived
//    from `EnumTraits<E>` at runtime — no member names are hand-copied here.
// 2. Only enums that serve as tool-configurable property/reference vocabulary are listed; pure
//    internal state machines and named color constants are not.
// 3. `tests/integration/itest_known_enums.cpp` guards the curated key count and property type coverage.
// ============================================================================
#pragma once

#include <map>
#include <string>
#include <utility>
#include <vector>

#include "aurora/animation/easing.h"
#include "aurora/core/enum_traits.h"
#include "aurora/core/enums.h"
#include "aurora/core/json.h"
#include "aurora/core/types.h"
#include "aurora/event/gesture.h"
#include "aurora/event/keycode.h"
#include "aurora/net/address.h"
#include "aurora/net/connectivity.h"
#include "aurora/net/framer.h"
#include "aurora/net/http.h"
#include "aurora/net/http_auth.h"
#include "aurora/net/http_hook.h"
#include "aurora/net/http_observability.h"
#include "aurora/net/http_stream.h"
#include "aurora/net/observability.h"
#include "aurora/net/proxy.h"
#include "aurora/net/tls.h"
#include "aurora/net/transport.h"
#include "aurora/net/websocket.h"
#include "aurora/state/resource.h"
#include "aurora/theming/color_scheme.h"
#include "aurora/theming/theme_style.h"
#include "aurora/webview/web_view.h"
#include "aurora/widget/alignment.h"
#include "aurora/widget/button.h"
#include "aurora/widget/chart_common.h"
#include "aurora/widget/divider.h"
#include "aurora/widget/drawer.h"
#include "aurora/widget/popup.h"
#include "aurora/widget/scroll_viewport.h"
#include "aurora/widget/splitter.h"
#include "aurora/widget/toast.h"

namespace aurora::tools {

namespace detail {

/// @brief Result of building the curated table: flat key -> member names and flat key -> qualified C++ name.
struct CuratedEnums {  // NOLINT(bugprone-exception-escape)
    std::map<std::string, std::vector<std::string>> values;  ///< key -> member names (declaration order)
    std::map<std::string, std::string> cpp_names;  ///< key -> qualified C++ name relative to namespace aurora
};

/// @brief Append one registered enum to the curated table from its `EnumTraits` (no hand-copied members).
/// @tparam E Registered public enum type.
/// @param out Accumulator receiving the generated entries.
/// @param key Flat type name used as the registry key.
template <typename E>
inline auto add_curated(CuratedEnums &out, const char *key) -> void {
    static_assert(HasEnumTraits<E>, "curated enum must be registered with EnumTraits");
    std::vector<std::string> names;
    const auto entries = EnumTraits<E>::entries();
    names.reserve(entries.size());
    for (const auto &entry : entries) {
        names.emplace_back(entry.name);
    }
    out.cpp_names.emplace(std::string{key}, std::string{EnumTraits<E>::cpp_qualifier()});
    out.values.emplace(std::string{key}, std::move(names));
}

/// @brief Build the curated enum registry (all 52 keys) from `EnumTraits`.
/// @return Generated values and qualified C++ names.
[[nodiscard]] inline auto build_curated_enums() -> CuratedEnums {
    CuratedEnums out;

    // ---- layout and alignment ----
    add_curated<Alignment>(out, "Alignment");
    add_curated<MainAxisAlignment>(out, "MainAxisAlignment");
    add_curated<CrossAxisAlignment>(out, "CrossAxisAlignment");
    add_curated<MainAxisSize>(out, "MainAxisSize");
    add_curated<StackFit>(out, "StackFit");
    add_curated<LengthKind>(out, "LengthKind");
    add_curated<ScrollSnapAlignment>(out, "ScrollSnapAlignment");

    // ---- text ----
    add_curated<TextAlign>(out, "TextAlign");
    add_curated<TextDirection>(out, "TextDirection");
    add_curated<TextOverflow>(out, "TextOverflow");
    add_curated<TextDecoration>(out, "TextDecoration");
    add_curated<FontWeight>(out, "FontWeight");
    add_curated<FontStyle>(out, "FontStyle");

    // ---- button ----
    add_curated<ButtonVariant>(out, "ButtonVariant");
    add_curated<ButtonSizeTier>(out, "ButtonSizeTier");

    // ---- popup ----
    add_curated<PopupAnchor>(out, "PopupAnchor");

    // ---- image / media ----
    add_curated<BoxFit>(out, "BoxFit");

    // ---- chart ----
    add_curated<LegendPosition>(out, "LegendPosition");

    // ---- animation (CurveKind, the discriminating enum of class Curve) ----
    add_curated<CurveKind>(out, "CurveKind");
    // 动画域其余两枚只读判别枚举**不入表**，理由是它们不构成任何可填写的取值域：
    // `AnimationStatus`（播放/反向/完成/停止）与 `PlaybackMode`（Once/Repeat）都只经 getter 读出，
    // 既不是 widget 属性键（`props[].type` 零命中），也不作为工具链入参出现。

    // ---- input ----
    add_curated<CursorShape>(out, "CursorShape");
    add_curated<KeyCode>(out, "KeyCode");

    // ---- widget-specific enums ----
    add_curated<DrawerSide>(out, "DrawerSide");
    add_curated<Orientation>(out, "Orientation");
    add_curated<SplitterOrientation>(out, "SplitterOrientation");
    add_curated<ToastPosition>(out, "ToastPosition");
    add_curated<OverflowStrategy>(out, "OverflowStrategy");

    // ---- gesture ----
    add_curated<DragAxis>(out, "DragAxis");

    // ---- theming (both axes of the theme model must be enumerable for AI codegen) ----
    add_curated<ThemeStyle>(out, "ThemeStyle");
    add_curated<DesktopEnvironment>(out, "DesktopEnvironment");
    add_curated<ColorScheme>(out, "ColorScheme");

    // ---- webview ----
    add_curated<webview::WebViewMode>(out, "WebViewMode");

    // ---- json (aurora::JsonType: the public JSON module's value discriminator, AI-enumerable) ----
    add_curated<JsonType>(out, "JsonType");

    // ---- network (aurora::net public enums; not widget property types, but AI-enumerable API surface) ----
    add_curated<net::AddressFamily>(out, "AddressFamily");
    add_curated<net::ConnectivityChangeCause>(out, "ConnectivityChangeCause");
    add_curated<net::ConnectivitySource>(out, "ConnectivitySource");
    add_curated<net::NetworkState>(out, "NetworkState");
    add_curated<net::ExportSurface>(out, "ExportSurface");
    add_curated<net::http::ExchangeLeg>(out, "ExchangeLeg");
    add_curated<net::FieldClass>(out, "FieldClass");
    add_curated<net::http::HttpStage>(out, "HttpStage");
    add_curated<net::http::AuthScheme>(out, "AuthScheme");
    add_curated<net::http::HttpErrorClass>(out, "HttpErrorClass");
    add_curated<net::LengthByteOrder>(out, "LengthByteOrder");
    add_curated<net::http::Method>(out, "Method");
    add_curated<net::http::ProgressPhase>(out, "ProgressPhase");
    add_curated<net::ProxyKind>(out, "ProxyKind");
    add_curated<net::http::SinkFlow>(out, "SinkFlow");
    add_curated<net::ShutdownMode>(out, "ShutdownMode");
    add_curated<net::TlsVersion>(out, "TlsVersion");
    add_curated<net::WsMessageKind>(out, "WsMessageKind");

    // ---- declarative binding (aurora::Resource / aurora::StreamResource, state/resource.h) ----
    add_curated<ResourcePhase>(out, "ResourcePhase");
    add_curated<StreamPolicy>(out, "StreamPolicy");

    return out;
}

}  // namespace detail

/// @brief Known-enums registry (key = flat type name, value = the member names derived from `EnumTraits`).
/// @return Map of curated key to member names in declaration order.
[[nodiscard]] inline auto known_enums() -> std::map<std::string, std::vector<std::string>> {
    return detail::build_curated_enums().values;
}

/// @brief Qualified C++ name of each curated enum, relative to `namespace aurora` (e.g. `webview::WebViewMode`).
/// @return Map of curated key to `EnumTraits<E>::cpp_qualifier()`.
[[nodiscard]] inline auto known_enum_cpp_names() -> std::map<std::string, std::string> {
    return detail::build_curated_enums().cpp_names;
}

}  // namespace aurora::tools
