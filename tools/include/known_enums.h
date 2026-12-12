// ============================================================================
// known_enums — single source of truth (SSOT) for the toolchain "known enums" registry
// ----------------------------------------------------------------------------
// Consumers: tools/gen/gen_api.cpp (writes the enums section of aurora_api.json),
//            tools/servers/aurora_mcp.cpp, tools/servers/aurora_cli.cpp,
//            tools/servers/aurora_lsp.cpp (completion and validation).
//
// Why this header exists: previously four files each kept a hand-copied literal table, which had
// actually drifted and contained wrong values — the LSP's `Alignment` was written as
// {Leading, Center, Trailing} (the real value has 9 positions), the other three were missing
// `DrawerSide` / `Orientation` / `SplitterOrientation` / `ToastPosition` (all real property types),
// and `LengthKind` / `Curve` / `ColorPalette` registered values that do not exist in the code,
// which would make the LSP / MCP suggest names that do not compile.
//
// Maintenance rules:
// 1. Key = the type name appearing in property descriptors (`props[].type`), or a
//    public-module enum exposed for AI enumeration (e.g. `JsonType` from aurora/core/json.h),
//    not an arbitrary name; `Curve` is `class Curve` (easing.h:39), whose values come from the
//    discriminating enum `CurveKind`. `ColorPalette` is a set of named constants under
//    `au::colors::` (color.h), not an enum.
// 2. Values must match the real members in `include/aurora/**` verbatim; keep this in sync when
//    adding or renaming enums. `tests/integration/itest_known_enums.cpp` guards both "value existence"
//    and "property type coverage".
// ============================================================================
#pragma once

#include <map>
#include <string>
#include <vector>

namespace aurora::tools {

/// @brief Known-enums registry (key = type name, value = the member names available for that type,
/// all taken from the real code values).
[[nodiscard]] inline auto known_enums() -> std::map<std::string, std::vector<std::string>> {
    std::map<std::string, std::vector<std::string>> enums;

    // ---- layout and alignment ----
    enums["Alignment"] = {"TopLeft",     "TopCenter",  "TopRight",     "CenterLeft", "Center",
                          "CenterRight", "BottomLeft", "BottomCenter", "BottomRight"};
    enums["MainAxisAlignment"] = {"Start", "Center", "End", "SpaceBetween", "SpaceAround", "SpaceEvenly"};
    enums["CrossAxisAlignment"] = {"Start", "Center", "End", "Stretch", "Baseline"};
    enums["MainAxisSize"] = {"Min", "Max"};
    enums["StackFit"] = {"Loose", "Expand", "Passthrough"};
    enums["LengthKind"] = {"WrapContent", "Expand", "Fixed", "Fraction"};
    enums["ScrollSnapAlignment"] = {"Start", "Center", "End"};

    // ---- text ----
    enums["TextAlign"] = {"Left", "Right", "Center", "Start", "End", "Justify"};
    enums["TextDirection"] = {"LTR", "RTL"};
    enums["TextOverflow"] = {"Clip", "Ellipsis", "Fade"};
    enums["TextDecoration"] = {"None", "Underline", "Overline", "LineThrough"};
    enums["FontWeight"] = {"Thin", "ExtraLight", "Light", "Normal", "Medium", "SemiBold", "Bold", "ExtraBold", "Black"};
    enums["FontStyle"] = {"Normal", "Italic"};

    // ---- button ----
    enums["ButtonVariant"] = {"Filled", "Tonal", "Outlined", "Text"};
    enums["ButtonSizeTier"] = {"Small", "Medium"};

    // ---- popup ----
    enums["PopupAnchor"] = {"BelowStart", "BelowEnd", "AboveStart", "AboveEnd"};

    // ---- image / media ----
    enums["BoxFit"] = {"Fill", "Contain", "Cover", "FitWidth", "FitHeight", "None", "ScaleDown"};

    // ---- chart ----
    enums["LegendPosition"] = {"Top", "Bottom", "Right"};

    // ---- animation (CurveKind, the discriminating enum of class Curve) ----
    enums["Curve"] = {"Linear",      "EaseIn",        "EaseOut",        "EaseInOut",   "EaseInSine",
                      "EaseOutSine", "EaseInOutSine", "EaseInQuad",     "EaseOutQuad", "EaseInOutQuad",
                      "EaseInCubic", "EaseOutCubic",  "EaseInOutCubic", "BounceOut",   "Custom"};
    // 动画域其余两枚只读判别枚举**不入表**，理由是它们不构成任何可填写的取值域：
    // `AnimationStatus`（播放/反向/完成/停止）与 `PlaybackMode`（Once/Repeat）都只经 getter 读出
    // （`AnimationController::status()` / `mode()`），既不是 widget 属性键（`props[].type` 零命中），
    // 也不作为工具链入参出现（`repeat(int count, bool alternate)` 收的是计数与布尔，不收枚举）。
    // 入表会让 LSP / MCP 把「读出来的状态」当成「填进去的值」提示出去，那类建议根本编译不过；
    // `itest_known_enums.cpp` 的覆盖腿也只按属性类型对账，不要求公共枚举全量入表。

    // ---- input ----
    enums["CursorShape"] = {"Arrow",      "IBeam", "PointingHand", "ResizeNS",   "ResizeEW", "ResizeNWSE",
                            "ResizeNESW", "Move",  "Crosshair",    "NotAllowed", "Wait"};
    enums["KeyCode"] = {"Unknown",
                        "A",
                        "B",
                        "C",
                        "D",
                        "E",
                        "F",
                        "G",
                        "H",
                        "I",
                        "J",
                        "K",
                        "L",
                        "M",
                        "N",
                        "O",
                        "P",
                        "Q",
                        "R",
                        "S",
                        "T",
                        "U",
                        "V",
                        "W",
                        "X",
                        "Y",
                        "Z",
                        "D0",
                        "D1",
                        "D2",
                        "D3",
                        "D4",
                        "D5",
                        "D6",
                        "D7",
                        "D8",
                        "D9",
                        "Space",
                        "Enter",
                        "Escape",
                        "Tab",
                        "Backspace",
                        "Delete",
                        "ArrowLeft",
                        "ArrowRight",
                        "ArrowUp",
                        "ArrowDown",
                        "Shift",
                        "Control",
                        "Alt",
                        "Meta",
                        "Home",
                        "End",
                        "PageUp",
                        "PageDown",
                        "Minus",
                        "Equal",
                        "LeftBracket",
                        "RightBracket",
                        "Backslash",
                        "Semicolon",
                        "Quote",
                        "Comma",
                        "Period",
                        "Slash",
                        "Backquote",
                        "F1",
                        "F2",
                        "F3",
                        "F4",
                        "F5",
                        "F6",
                        "F7",
                        "F8",
                        "F9",
                        "F10",
                        "F11",
                        "F12"};

    // ---- widget-specific enums (previously missing from all four registries, which made property
    // values impossible to validate / complete) ----
    enums["DrawerSide"] = {"Left", "Right"};
    enums["Orientation"] = {"Horizontal", "Vertical"};
    enums["SplitterOrientation"] = {"Horizontal", "Vertical"};
    enums["ToastPosition"] = {"Bottom", "Top"};
    // ---- gesture ----
    enums["DragAxis"] = {"None", "Horizontal", "Vertical"};

    // ---- theming (both axes of the theme model must be enumerable for AI codegen) ----
    // Style axis (aurora/theming/theme_style.h): the design language a Theme instance belongs to.
    // `Material` doubles as the fallback for environments with no style evidence.
    enums["ThemeStyle"] = {"Material", "Windows", "MacOs", "Gnome", "Kde"};
    // Desktop shell evidence feeding the style resolution on Linux/BSD (same header).
    enums["DesktopEnvironment"] = {"Unknown", "Gnome", "Kde", "Other"};
    // Light/dark axis (aurora/theming/color_scheme.h): previously absent from this registry, which
    // left the second axis un-enumerable while the first one was registered.
    enums["ColorScheme"] = {"Unspecified", "Light", "Dark"};

    // ---- webview ----
    // 取值逐字来自 `web_view.cpp` 的 `mode_to_string`（序列化落盘的字符串即这两枚），
    // 不是枚举成员的 C++ 限定名——属性值校验与补全都按字符串比对。
    enums["WebViewMode"] = {"Interactive", "Snapshot"};

    // ---- json (au::json::Type: the public JSON module's value discriminator, AI-enumerable) ----
    enums["JsonType"] = {"Null", "Bool", "Int", "UInt", "Double", "RawNumber", "String", "Array", "Object"};

    // ---- named colors (au::colors::AURORA_*, not an enum; provides value hints for the Color property) ----
    enums["ColorPalette"] = {"AURORA_WHITE", "AURORA_BLACK", "AURORA_BLUE",   "AURORA_RED",
                             "AURORA_GREEN", "AURORA_GRAY",  "AURORA_YELLOW", "AURORA_TRANSPARENT"};

    // ---- network (aurora::net public enums; not widget property types, but AI-enumerable API surface) ----
    enums["AddressFamily"] = {"IPv4", "IPv6", "LocalPath"};
    enums["ConnectivityChangeCause"] = {"SubscriptionStart", "PeriodicSample", "FailureEvidence",
                                        "SuccessfulConnect", "HostRefresh",    "StalenessMarked"};
    enums["ConnectivitySource"] = {"None", "IpHelper", "DynamicStore", "LinkFiles"};
    enums["NetworkState"] = {"Unknown", "Online", "Offline"};
    enums["ExportSurface"] = {"Log", "Timeline", "InspectorJson", "ErrorDetail"};
    enums["ExchangeLeg"] = {"Send", "Stream", "ServerSentEvents", "WebSocket"};
    enums["FieldClass"] = {"Public", "Sensitive", "Secret"};
    enums["HttpStage"] = {"Connect", "TlsHandshake", "ConnectionAcquired", "RequestSent", "FirstByte", "BodyDone"};
    enums["AuthScheme"] = {"Basic", "Bearer", "Unsupported"};
    enums["HttpErrorClass"] = {"Invalid", "Dns",      "Unreachable", "Proxy",    "Tls",
                               "Timeout", "Protocol", "Status",      "Cancelled"};
    enums["LengthByteOrder"] = {"Big", "Little"};
    enums["Method"] = {"Get", "Head", "Post", "Put", "Patch", "Delete"};
    enums["ProgressPhase"] = {"Upload", "Download"};
    enums["ProxyKind"] = {"Direct", "HttpConnect", "Socks5"};
    enums["SinkFlow"] = {"Continue", "Stop"};
    enums["ShutdownMode"] = {"Read", "Write", "Both"};
    enums["TlsVersion"] = {"Tls10", "Tls11", "Tls12", "Tls13"};
    enums["WsMessageKind"] = {"Text", "Binary"};

    // ---- declarative binding (aurora::Resource / aurora::StreamResource, state/resource.h) ----
    enums["ResourcePhase"] = {"Loading", "Ready", "Failed"};
    enums["StreamPolicy"] = {"Append", "Replace"};

    return enums;
}

}  // namespace aurora::tools
