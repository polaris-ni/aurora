/// 测试类型: unit
/// 目标单元: include/aurora/core/enum_traits.h
/// 测试说明: 覆盖 EnumTraits 宏登记、泛型 to_string/from_string 的普通与 flags 正反例、
///           静态 hint 零分配错误通路与 Error 布局、嵌套/条件编译枚举往返、KeyCode 102 项往返
///           及快捷键线名分离、13 个非公开枚举的零特化边界

#include <cstddef>
#include <cstdlib>
#include <new>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

#include "aurora/app/clipboard.h"
#include "aurora/core/accessibility.h"
#include "aurora/core/diagnostics.h"
#include "aurora/core/enum_traits.h"
#include "aurora/core/enums.h"
#include "aurora/core/image.h"
#include "aurora/core/json.h"
#include "aurora/core/result.h"
#include "aurora/event/event.h"
#include "aurora/event/keycode.h"
#include "aurora/icon/icon.h"
#include "aurora/image/image_codec.h"
#include "aurora/modifier/modifier_base.h"
#include "aurora/modifier/modifier_paint.h"
#include "aurora/modifier/modifier_transform.h"
#include "aurora/navigation/hero.h"
#include "aurora/net/proxy.h"
#include "aurora/perf/scroll_bench.h"
#include "aurora/render/detail/painter_simd.h"
#include "aurora/render/glyph_atlas.h"
#include "aurora/render/line_break.h"
#include "aurora/render/rhi/wgpu_rhi.h"
#include "aurora/state/detail/reactor.h"
#include "aurora/storage/storage_types.h"
#include "aurora/theming/detail/contrast_audit.h"
#include "aurora/widget/detail/scrollbar.h"
#include "aurora/window/glfw_surface.h"
#include "framework/aurora_test.h"

namespace {
// 零堆分配断言依赖全局 operator new 钩子；MSVC STL 调试模式会为每个容器分配
// iterator-debug proxy，ASan/TSan/MSan 会接管或改写分配器，故这些构建下跳过钩子。
// NOLINTBEGIN(cppcoreguidelines-macro-usage)
#if (defined(_ITERATOR_DEBUG_LEVEL) && _ITERATOR_DEBUG_LEVEL > 0)
#define AURORA_UTEST_ENUM_ALLOC_HOOK 0
#elif defined(__SANITIZE_ADDRESS__) || defined(__SANITIZE_THREAD__) || defined(__SANITIZE_MEMORY__)
#define AURORA_UTEST_ENUM_ALLOC_HOOK 0
#elif defined(__has_feature)
#if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer) || __has_feature(memory_sanitizer)
#define AURORA_UTEST_ENUM_ALLOC_HOOK 0
#endif
#endif
#ifndef AURORA_UTEST_ENUM_ALLOC_HOOK
#define AURORA_UTEST_ENUM_ALLOC_HOOK 1
#endif
// NOLINTEND(cppcoreguidelines-macro-usage)

#if AURORA_UTEST_ENUM_ALLOC_HOOK
thread_local bool g_count_allocations = false;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
thread_local std::size_t g_allocation_count = 0;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
#endif
}  // namespace

#if AURORA_UTEST_ENUM_ALLOC_HOOK

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wmismatched-new-delete"
#endif
// NOLINTBEGIN(cppcoreguidelines-no-malloc, readability-named-parameter)
void *operator new(std::size_t size) {
    if (g_count_allocations) {
        ++g_allocation_count;
    }
    void *ptr = std::malloc(size == 0 ? 1 : size);
    if (ptr == nullptr) {
        throw std::bad_alloc{};
    }
    return ptr;
}

void *operator new[](std::size_t size) { return ::operator new(size); }

void operator delete(void *ptr) noexcept { std::free(ptr); }

void operator delete[](void *ptr) noexcept { std::free(ptr); }

void operator delete(void *ptr, std::size_t) noexcept { std::free(ptr); }

void operator delete[](void *ptr, std::size_t) noexcept { std::free(ptr); }
// NOLINTEND(cppcoreguidelines-no-malloc, readability-named-parameter)
#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic pop
#endif
#endif

namespace aurora::test_cases::utest_enum_traits {

namespace {

template <typename E>
auto raw_enum(int raw) -> E {
    return static_cast<E>(raw);  // NOLINT(clang-analyzer-optin.core.EnumCastOutOfRange)
}

#if AURORA_UTEST_ENUM_ALLOC_HOOK
template <typename Fn>
auto count_allocations(Fn &&fn) -> std::size_t {
    g_allocation_count = 0;
    g_count_allocations = true;
    std::forward<Fn>(fn)();
    g_count_allocations = false;
    return g_allocation_count;
}
#endif

template <typename E>
void check_roundtrip(E value) {
    const auto text = aurora::to_string(value);
    AURORA_TEST_REQUIRE_MSG(!text.empty(), "registered enum to_string must be non-empty");
    const auto parsed = aurora::from_string<E>(text);
    AURORA_TEST_REQUIRE_MSG(parsed.ok(), std::string{"from_string roundtrip failed for "} + std::string{text});
    AURORA_TEST_CHECK(parsed.value() == value);
}

template <FlagsEnum E>
void check_flags_single_bit_contract() {
    using U = std::underlying_type_t<E>;
    U seen = 0;
    bool has_none = false;
    for (const auto &entry : EnumTraits<E>::entries()) {
        const auto bits = static_cast<U>(entry.value);
        if (bits == 0) {
            has_none = true;
            AURORA_TEST_CHECK_EQ(std::string{entry.name}, "None");
            continue;
        }
        AURORA_TEST_CHECK_MSG((bits & (bits - 1)) == 0, "each non-zero flag member must be a single bit");
        AURORA_TEST_CHECK_MSG((seen & bits) == 0, "flag member bits must not overlap");
        seen |= bits;
    }
    AURORA_TEST_CHECK_MSG(has_none, "flags enum must have a zero-valued None member");
}

}  // namespace

// 概念与返回类型：普通枚举零分配 string_view，flags 枚举拼接 std::string。
static_assert(HasEnumTraits<FontWeight>);
static_assert(StringifiableEnum<FontWeight>);
static_assert(!FlagsEnum<FontWeight>);
static_assert(HasEnumTraits<TextDecoration>);
static_assert(FlagsEnum<TextDecoration>);
static_assert(!StringifiableEnum<TextDecoration>);
static_assert(StringifiableOrFlagsEnum<FontWeight>);
static_assert(StringifiableOrFlagsEnum<TextDecoration>);
static_assert(!HasEnumTraits<Json>);
static_assert(std::is_same_v<decltype(aurora::to_string(FontWeight::Bold)), std::string_view>);
static_assert(std::is_same_v<decltype(aurora::to_string(TextDecoration::Underline)), std::string>);
static_assert(noexcept(aurora::to_string(FontWeight::Bold)));
static_assert(aurora::to_string(FontWeight::Bold) == "Bold");
static_assert(aurora::to_string(FontWeight::Normal) == "Normal");
static_assert(aurora::to_string(TextAlign::Center) == "Center");
static_assert(!EnumTraits<FontWeight>::is_flags());
static_assert(EnumTraits<TextDecoration>::is_flags());
static_assert(EnumTraits<FontWeight>::short_name() == "FontWeight");
static_assert(EnumTraits<FontWeight>::cpp_qualifier() == "FontWeight");
static_assert(EnumTraits<webview::WebViewMode>::cpp_qualifier() == "webview::WebViewMode");
static_assert(EnumTraits<webview::WebViewMode>::short_name() == "WebViewMode");

// 13 个非公开枚举中可外部命名的 6 个：不得存在 EnumTraits。
static_assert(!HasEnumTraits<detail::SimdLevel>);
static_assert(!HasEnumTraits<detail::ContrastTier>);
static_assert(!HasEnumTraits<detail::ScrollbarAxis>);
static_assert(!HasEnumTraits<detail::ScrollbarPointerAction>);
static_assert(!HasEnumTraits<detail::SourceNode::NodeRole>);
static_assert(!HasEnumTraits<render::detail::LineBreakClass>);

AURORA_TEST_CASE(font_weight_plain_enum_exact_names_and_failures) {
    AURORA_TEST_CHECK(aurora::to_string(FontWeight::Normal) == "Normal");
    AURORA_TEST_CHECK(aurora::to_string(FontWeight::Bold) == "Bold");
    AURORA_TEST_CHECK(
        aurora::to_string(raw_enum<FontWeight>(150)).empty());  // NOLINT(clang-analyzer-optin.core.EnumCastOutOfRange)
    AURORA_TEST_CHECK(
        aurora::to_string(raw_enum<FontWeight>(999)).empty());  // NOLINT(clang-analyzer-optin.core.EnumCastOutOfRange)

    const auto ok = aurora::from_string<FontWeight>("Normal");
    AURORA_TEST_REQUIRE(ok.ok());
    AURORA_TEST_CHECK(ok.value() == FontWeight::Normal);
    AURORA_TEST_CHECK(aurora::from_string<FontWeight>("Normal").value_or(FontWeight::Thin) == FontWeight::Normal);

    const std::string_view bad_inputs[] = {"normal", "NORMAL", "700", "normal ", "", "Bold "};
    for (const auto input : bad_inputs) {
        const auto bad = aurora::from_string<FontWeight>(input);
        AURORA_TEST_CHECK_MSG(!bad.ok(), std::string{"expected failure for input: "} + std::string{input});
        AURORA_TEST_CHECK(bad.error().code_enum == ErrorCode::GeneralInvalidEnumValue);
        AURORA_TEST_CHECK(bad.error().code() == "general-invalid-enum-value");
        AURORA_TEST_CHECK(bad.error().hint() == detail::enum_hint_view<FontWeight>());
        AURORA_TEST_CHECK(bad.value_or(FontWeight::Black) == FontWeight::Black);
    }
    AURORA_TEST_CHECK(detail::enum_hint_view<FontWeight>() ==
                      "Expected one of: Thin, ExtraLight, Light, Normal, Medium, SemiBold, Bold, ExtraBold, Black");
}

AURORA_TEST_CASE(error_layout_static_hint_lifecycle_and_sizes) {
    static_assert(sizeof(Error) - sizeof(std::string) <= 40,
                  "Error fixed payload budget is 40 bytes beyond std::string");
    static_assert(sizeof(Diagnostic) == sizeof(Error));
    if (sizeof(void *) == 8) {
        AURORA_TEST_CHECK_EQ(sizeof(Error) - sizeof(std::string), 40U);
    }

    const Error base = make_error_static_hint(ErrorCode::GeneralInvalidEnumValue, detail::enum_hint_view<FontWeight>());
    AURORA_TEST_CHECK(base.hint() == detail::enum_hint_view<FontWeight>());
    const std::string json = base.to_json();
    AURORA_TEST_CHECK(json.find("\"code\":\"general-invalid-enum-value\"") != std::string::npos);
    AURORA_TEST_CHECK(json.find("\"hint\":\"Expected one of: Thin") != std::string::npos);
    AURORA_TEST_CHECK_EQ(base.code(), "general-invalid-enum-value");

    Error copy{base};  // NOLINT(performance-unnecessary-copy-initialization)
    AURORA_TEST_CHECK(copy.hint() == base.hint());
    Error assigned;
    assigned = base;
    AURORA_TEST_CHECK(assigned.hint() == base.hint());
    Error assigned_from_other;
    assigned_from_other = copy;
    AURORA_TEST_CHECK(assigned_from_other.hint() == base.hint());

    Error movable{base};
    Error moved{std::move(movable)};
    AURORA_TEST_CHECK(moved.hint() == base.hint());
    AURORA_TEST_CHECK(movable.hint().empty());  // NOLINT(bugprone-use-after-move, clang-analyzer-cplusplus.Move)
    AURORA_TEST_CHECK(movable.code_enum == ErrorCode::GeneralUnknown);
    AURORA_TEST_CHECK(movable.code().empty());

    Error move_assigned_src{base};
    Error move_assigned;
    move_assigned = std::move(move_assigned_src);
    AURORA_TEST_CHECK(move_assigned.hint() == base.hint());
    AURORA_TEST_CHECK(
        move_assigned_src.hint().empty());  // NOLINT(bugprone-use-after-move, clang-analyzer-cplusplus.Move)
    AURORA_TEST_CHECK(move_assigned_src.code_enum == ErrorCode::GeneralUnknown);

    // 优先级：Detail 覆写 hint > 静态候选 hint > 表内默认 hint。
    const Error override_hint = make_error(ErrorCode::GeneralInvalidEnumValue, {}, "custom hint");
    AURORA_TEST_CHECK_EQ(override_hint.hint(), "custom hint");
    const Error table_hint = make_error(ErrorCode::GeneralInvalidEnumValue);
    AURORA_TEST_CHECK_EQ(table_hint.hint(), "Use one of the declared enum member names");
}

AURORA_TEST_CASE(from_string_failure_allocates_nothing) {
#if !AURORA_UTEST_ENUM_ALLOC_HOOK
    AURORA_TEST_SKIP("allocation hook unavailable under debug STL or sanitizer");
#else
    bool failed_as_expected = false;
    const auto allocs = count_allocations([&]() {
        const auto res = aurora::from_string<FontWeight>("bogus");
        failed_as_expected = !res.ok() && res.error().hint() == detail::enum_hint_view<FontWeight>();
    });
    AURORA_TEST_CHECK(failed_as_expected);
    AURORA_TEST_CHECK_MSG(allocs == 0, "from_string failure must not allocate heap memory");

    bool direct_ok = false;
    const auto direct_allocs = count_allocations([&]() {
        const Error err = make_error_static_hint(ErrorCode::GeneralInvalidEnumValue, "Expected one of: A, B");
        direct_ok = err.hint() == "Expected one of: A, B";
    });
    AURORA_TEST_CHECK(direct_ok);
    AURORA_TEST_CHECK_MSG(direct_allocs == 0, "static hint Error construction must not allocate heap memory");
#endif
}

AURORA_TEST_CASE(text_decoration_flags_contract) {
    check_flags_single_bit_contract<TextDecoration>();
    check_flags_single_bit_contract<ClipboardEventKind>();
    check_flags_single_bit_contract<AccessibilityAction>();
    check_flags_single_bit_contract<ModifierKey>();

    AURORA_TEST_CHECK_EQ(aurora::to_string(TextDecoration::None), std::string{"None"});
    const auto combo = TextDecoration::Underline | TextDecoration::LineThrough;
    AURORA_TEST_CHECK_EQ(aurora::to_string(combo), std::string{"Underline | LineThrough"});
    AURORA_TEST_CHECK(aurora::to_string(raw_enum<TextDecoration>(0x80))
                          .empty());  // NOLINT(clang-analyzer-optin.core.EnumCastOutOfRange)

    const auto parsed = aurora::from_string<TextDecoration>("Underline | LineThrough");
    AURORA_TEST_REQUIRE(parsed.ok());
    AURORA_TEST_CHECK(parsed.value() == combo);
    const auto spaced = aurora::from_string<TextDecoration>(" Underline |  LineThrough ");
    AURORA_TEST_REQUIRE(spaced.ok());
    AURORA_TEST_CHECK(spaced.value() == combo);
    const auto duplicate = aurora::from_string<TextDecoration>("Underline | Underline");
    AURORA_TEST_REQUIRE(duplicate.ok());
    AURORA_TEST_CHECK(duplicate.value() == TextDecoration::Underline);

    const std::string_view invalid[] = {"",
                                        "   ",
                                        "|",
                                        "Underline |",
                                        "| Underline",
                                        "Underline || LineThrough",
                                        "None | Underline",
                                        "Underline | None",
                                        "Underline|Bogus",
                                        "underlined"};
    for (const auto input : invalid) {
        const auto bad = aurora::from_string<TextDecoration>(input);
        AURORA_TEST_CHECK_MSG(!bad.ok(), std::string{"expected flags failure for input: "} + std::string{input});
        AURORA_TEST_CHECK(bad.error().code_enum == ErrorCode::GeneralInvalidEnumValue);
        AURORA_TEST_CHECK(bad.error().hint() == detail::enum_hint_view<TextDecoration>());
    }

    // 所有合法组合往返（3 个单成员共 8 种掩码）。
    for (unsigned mask = 0; mask < 8U; ++mask) {
        const auto value = static_cast<TextDecoration>(mask);
        const auto text = aurora::to_string(value);
        AURORA_TEST_REQUIRE_MSG(!text.empty(), "legal flags combination must stringify");
        const auto back = aurora::from_string<TextDecoration>(text);
        AURORA_TEST_REQUIRE_MSG(back.ok(), "stringified flags combination must parse back");
        AURORA_TEST_CHECK(back.value() == value);
    }

    const auto mod = ModifierKey::Shift | ModifierKey::Control;
    AURORA_TEST_CHECK_EQ(aurora::to_string(mod), std::string{"Shift | Control"});
    AURORA_TEST_CHECK(aurora::from_string<ModifierKey>("Shift | Control").value_or(ModifierKey::None) == mod);
    const auto clip = ClipboardEventKind::ContentChanged | ClipboardEventKind::OwnershipLost;
    AURORA_TEST_CHECK(
        aurora::from_string<ClipboardEventKind>(aurora::to_string(clip)).value_or(ClipboardEventKind::None) == clip);
    const auto action = AccessibilityAction::Focus | AccessibilityAction::Invoke;
    AURORA_TEST_CHECK(
        aurora::from_string<AccessibilityAction>(aurora::to_string(action)).value_or(AccessibilityAction::None) ==
        action);
}

AURORA_TEST_CASE(nested_public_enums_roundtrip) {
    check_roundtrip(SvgShape::Kind::Ellipse);
    check_roundtrip(icon::IconData::Kind::Svg);
    check_roundtrip(image::ImageSource::Kind::Memory);
    check_roundtrip(ModifierNode::Kind::Paint);
    check_roundtrip(ModifierNode::PaintKind::Background);
    check_roundtrip(GradientBackground::Type::Radial);
    check_roundtrip(TransformNode::Operation::ScaleXY);
    check_roundtrip(HeroRegistry::CaptureMode::Target);
    check_roundtrip(net::NoProxy::Rule::Kind::Cidr);
    check_roundtrip(ScrollBenchHarness::Result::SettleReason::Idle);
    check_roundtrip(render::GlyphAtlas::Mode::Lcd);
    check_roundtrip(storage::StorageChange::Operation::Remove);
    check_roundtrip(GlfwSurface::RenderMode::HardwareGL);
}

AURORA_TEST_CASE(nested_wgpu_enums_roundtrip_when_enabled) {
#ifdef AURORA_BACKEND_GPU_WGPU
    check_roundtrip(rhi::WgpuRhiOptions::Backend::D3D12);
    check_roundtrip(rhi::WgpuRhiOptions::LinuxHost::Wayland);
#else
    AURORA_TEST_SKIP("AURORA_BACKEND_GPU_WGPU is not enabled");
#endif
}

AURORA_TEST_CASE(keycode_roundtrip_and_shortcut_name_separation) {
    const auto &entries = EnumTraits<KeyCode>::entries();
    AURORA_TEST_REQUIRE_EQ(entries.size(), 102U);
    for (const auto &entry : entries) {
        AURORA_TEST_CHECK_EQ(std::string{aurora::to_string(entry.value)}, std::string{entry.name});
        const auto back = aurora::from_string<KeyCode>(entry.name);
        AURORA_TEST_REQUIRE_MSG(back.ok(), std::string{"KeyCode roundtrip failed: "} + std::string{entry.name});
        AURORA_TEST_CHECK(back.value() == entry.value);
        if (entry.value != KeyCode::Unknown) {
            const char *shortcut = key_name(entry.value);
            const auto parsed_shortcut = key_code_from_name(shortcut);
            AURORA_TEST_REQUIRE_MSG(parsed_shortcut.has_value(),
                                    std::string{"shortcut reverse lookup failed: "} + shortcut);
            // NOLINTNEXTLINE(bugprone-unchecked-optional-access)
            AURORA_TEST_CHECK(*parsed_shortcut == entry.value);
        }
    }
    AURORA_TEST_CHECK(aurora::to_string(KeyCode::D0) == "D0");
    AURORA_TEST_CHECK(std::string{key_name(KeyCode::D0)} == "0");
    AURORA_TEST_CHECK(aurora::to_string(KeyCode::KeypadInsert) == "KeypadInsert");
    AURORA_TEST_CHECK(std::string{key_name(KeyCode::KeypadInsert)} == "KP_Insert");
    AURORA_TEST_CHECK(aurora::from_string<KeyCode>("0").ok() == false);
    AURORA_TEST_CHECK(aurora::from_string<KeyCode>("KP_Insert").ok() == false);
    AURORA_TEST_CHECK(aurora::from_string<KeyCode>("D0").value_or(KeyCode::Unknown) == KeyCode::D0);
    AURORA_TEST_CHECK(aurora::from_string<KeyCode>("KeypadInsert").value_or(KeyCode::Unknown) == KeyCode::KeypadInsert);
    AURORA_TEST_CHECK(aurora::from_string<KeyCode>("Unknown").value_or(KeyCode::D0) == KeyCode::Unknown);
    AURORA_TEST_CHECK(key_code_from_name("KP_Insert").value_or(KeyCode::Unknown) == KeyCode::KeypadInsert);
    AURORA_TEST_CHECK(!key_code_from_name("KeypadInsert").has_value());
    AURORA_TEST_CHECK(!key_code_from_name("Unknown").has_value());
}

AURORA_TEST_CASE(json_type_enum_contract) {
    AURORA_TEST_CHECK(aurora::to_string(JsonType::Object) == "Object");
    AURORA_TEST_CHECK(aurora::from_string<JsonType>("Array").value_or(JsonType::Null) == JsonType::Array);
    AURORA_TEST_CHECK(!aurora::from_string<JsonType>("object").ok());
    AURORA_TEST_CHECK(
        aurora::to_string(raw_enum<JsonType>(99)).empty());  // NOLINT(clang-analyzer-optin.core.EnumCastOutOfRange)
}

}  // namespace aurora::test_cases::utest_enum_traits
