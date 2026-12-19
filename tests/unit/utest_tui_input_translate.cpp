/// 测试类型: unit
/// 目标单元: src/aurora/window/detail/tui_input_translate.cpp
/// 测试说明: 终端字节流增量折算——方向键/功能键/修饰组合/SGR 鼠标/UTF-8/残缺序列分帧

#include "framework/aurora_test.h"

#ifdef AURORA_BACKEND_TUI

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "aurora/event/event.h"
#include "aurora/event/keycode.h"
#include "aurora/window/detail/tui_input_translate.h"

namespace aurora::test_cases::utest_tui_input_translate {

namespace {

/// @brief 一次喂入产出的语义事件快照（仅保留断言需要的字段）。
struct Captured {
    std::vector<int> keys;  ///< 按键键码序列
    std::vector<ModifierKey> mods;  ///< 与 keys 对应的修饰位
    std::vector<std::string> texts;  ///< 文本输入序列
    std::vector<MouseEvent> mice;  ///< 鼠标事件
};

/// @brief 把字节串喂入折算器并收集事件。
/// @param translator 折算器。
/// @param bytes 字节串（可含 NUL 外的任意 ASCII/UTF-8）。
/// @return 事件快照。
auto feed(aurora::window::detail::TuiInputTranslator &translator, std::string_view bytes) -> Captured {
    Captured captured;
    const auto emit = [&captured](aurora::Event &event) {
        if (auto *key = dynamic_cast<aurora::KeyEvent *>(&event)) {
            captured.keys.push_back(key->key);
            captured.mods.push_back(key->modifiers);
        } else if (auto *text = dynamic_cast<aurora::TextInputEvent *>(&event)) {
            captured.texts.push_back(text->text);
        } else if (auto *mouse = dynamic_cast<aurora::MouseEvent *>(&event)) {
            captured.mice.push_back(*mouse);
        }
    };
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
    translator.feed(reinterpret_cast<const std::uint8_t *>(bytes.data()), bytes.size(), emit);
    return captured;
}

}  // namespace

AURORA_TEST_CASE(arrow_key_sequence) {
    aurora::window::detail::TuiInputTranslator translator;
    const Captured captured = feed(translator, "\x1b[A");
    AURORA_TEST_CHECK_EQ(captured.keys.size(), 1U);
    AURORA_TEST_CHECK_EQ(captured.keys.at(0), static_cast<int>(aurora::KeyCode::ArrowUp));
    AURORA_TEST_CHECK_EQ(static_cast<int>(captured.mods.at(0)), static_cast<int>(aurora::ModifierKey::None));
}

AURORA_TEST_CASE(ctrl_c_emits_control_modifier) {
    aurora::window::detail::TuiInputTranslator translator;
    const Captured captured = feed(translator, "\x03");
    AURORA_TEST_CHECK_EQ(captured.keys.size(), 1U);
    AURORA_TEST_CHECK_EQ(captured.keys.at(0), static_cast<int>(aurora::KeyCode::C));
    AURORA_TEST_CHECK((captured.mods.at(0) & aurora::ModifierKey::Control) != 0U);
}

AURORA_TEST_CASE(sgr_mouse_press_maps_cells_to_dp) {
    aurora::window::detail::TuiInputTranslator translator(8, 16);
    const Captured captured = feed(translator, "\x1b[<0;3;2M");
    AURORA_TEST_CHECK_EQ(captured.mice.size(), 1U);
    const aurora::MouseEvent &mouse = captured.mice.at(0);
    AURORA_TEST_CHECK(mouse.action == aurora::MouseAction::Press);
    AURORA_TEST_CHECK(mouse.button == aurora::MouseButton::Left);
    AURORA_TEST_CHECK_EQ(static_cast<int>(mouse.position.x), 16);
    AURORA_TEST_CHECK_EQ(static_cast<int>(mouse.position.y), 16);
}

AURORA_TEST_CASE(sgr_mouse_release_and_middle_button) {
    aurora::window::detail::TuiInputTranslator translator(8, 16);
    const Captured captured = feed(translator, "\x1b[<1;5;4m");
    AURORA_TEST_CHECK_EQ(captured.mice.size(), 1U);
    const aurora::MouseEvent &mouse = captured.mice.at(0);
    AURORA_TEST_CHECK(mouse.action == aurora::MouseAction::Release);
    AURORA_TEST_CHECK(mouse.button == aurora::MouseButton::Middle);
    AURORA_TEST_CHECK_EQ(static_cast<int>(mouse.position.x), 32);
    AURORA_TEST_CHECK_EQ(static_cast<int>(mouse.position.y), 48);
}

AURORA_TEST_CASE(split_escape_sequence_keeps_pending_bytes) {
    aurora::window::detail::TuiInputTranslator translator;
    const Captured first = feed(translator, "\x1b[");
    AURORA_TEST_CHECK(first.keys.empty());
    AURORA_TEST_CHECK_EQ(translator.pending_size(), 2U);
    const Captured second = feed(translator, "A");
    AURORA_TEST_CHECK_EQ(second.keys.size(), 1U);
    AURORA_TEST_CHECK_EQ(second.keys.at(0), static_cast<int>(aurora::KeyCode::ArrowUp));
    AURORA_TEST_CHECK_EQ(translator.pending_size(), 0U);
}

AURORA_TEST_CASE(ctrl_arrow_modifier_parameter) {
    aurora::window::detail::TuiInputTranslator translator;
    const Captured captured = feed(translator, "\x1b[1;5D");
    AURORA_TEST_CHECK_EQ(captured.keys.size(), 1U);
    AURORA_TEST_CHECK_EQ(captured.keys.at(0), static_cast<int>(aurora::KeyCode::ArrowLeft));
    AURORA_TEST_CHECK((captured.mods.at(0) & aurora::ModifierKey::Control) != 0U);
}

AURORA_TEST_CASE(utf8_text_split_across_feeds) {
    aurora::window::detail::TuiInputTranslator translator;
    const Captured first = feed(translator, "\xE4\xB8");
    AURORA_TEST_CHECK(first.texts.empty());
    AURORA_TEST_CHECK_EQ(translator.pending_size(), 2U);
    const Captured second = feed(translator, "\xAD");
    AURORA_TEST_CHECK_EQ(second.texts.size(), 1U);
    AURORA_TEST_CHECK(second.texts.at(0) == "\xE4\xB8\xAD");
}

AURORA_TEST_CASE(printable_emits_key_and_text) {
    aurora::window::detail::TuiInputTranslator translator;
    const Captured captured = feed(translator, "a");
    AURORA_TEST_CHECK_EQ(captured.keys.size(), 1U);
    AURORA_TEST_CHECK_EQ(captured.keys.at(0), static_cast<int>(aurora::KeyCode::A));
    AURORA_TEST_CHECK_EQ(captured.texts.size(), 1U);
    AURORA_TEST_CHECK(captured.texts.at(0) == "a");
}

}  // namespace aurora::test_cases::utest_tui_input_translate

#else

namespace aurora::test_cases::utest_tui_input_translate {

// OFF 构建下仍注册同名用例：registry_integrity 要求源码字面量与 runner --list 一一对应。
AURORA_TEST_CASE(arrow_key_sequence) { AURORA_TEST_SKIP("AURORA_BACKEND_TUI=OFF"); }
AURORA_TEST_CASE(ctrl_c_emits_control_modifier) { AURORA_TEST_SKIP("AURORA_BACKEND_TUI=OFF"); }
AURORA_TEST_CASE(sgr_mouse_press_maps_cells_to_dp) { AURORA_TEST_SKIP("AURORA_BACKEND_TUI=OFF"); }
AURORA_TEST_CASE(sgr_mouse_release_and_middle_button) { AURORA_TEST_SKIP("AURORA_BACKEND_TUI=OFF"); }
AURORA_TEST_CASE(split_escape_sequence_keeps_pending_bytes) { AURORA_TEST_SKIP("AURORA_BACKEND_TUI=OFF"); }
AURORA_TEST_CASE(ctrl_arrow_modifier_parameter) { AURORA_TEST_SKIP("AURORA_BACKEND_TUI=OFF"); }
AURORA_TEST_CASE(utf8_text_split_across_feeds) { AURORA_TEST_SKIP("AURORA_BACKEND_TUI=OFF"); }
AURORA_TEST_CASE(printable_emits_key_and_text) { AURORA_TEST_SKIP("AURORA_BACKEND_TUI=OFF"); }

}  // namespace aurora::test_cases::utest_tui_input_translate

#endif  // AURORA_BACKEND_TUI
