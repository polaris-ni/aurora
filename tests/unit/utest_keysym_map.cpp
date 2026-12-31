/// 测试类型: unit
/// 目标单元: src/aurora/window/keysym_map.h
/// 测试说明: X11 / Wayland 共用的 keysym → KeyCode 映射全表。字母 / 数字 / 功能键 / 导航 / 标点的
///           既有条目逐个锁定，以及**数字小键盘**（Keypad0-9 连号区间 + 导航六键 + 运算键 +
///           小数点 / 分隔符）的新增条目、`KP_Enter` 并入 `KeyCode::Enter` 的既有决定、
///           `KP_Equal` 因无对应码位而落 Unknown；以及**反向表**（`keycode_to_keysym`）与正向表
///           的全枚举往返（反向服务的消费方是 OS 级全局热键的 `XKeysymToKeycode`）
/// 平台门控: 无（该头是纯常量表，不含任何平台头依赖，故任何平台都可编译与断言）

#include "aurora/window/keysym_map.h"
#include "framework/aurora_test.h"

namespace aurora::test_cases::utest_keysym_map {

namespace ks = aurora::detail::keysym;

AURORA_TEST_CASE(letter_and_digit_ranges_map_by_offset) {
    AURORA_TEST_CHECK(aurora::detail::keysym_to_keycode(ks::AURORA_KEYSYM_a) == KeyCode::A);
    AURORA_TEST_CHECK(aurora::detail::keysym_to_keycode(ks::AURORA_KEYSYM_z) == KeyCode::Z);
    AURORA_TEST_CHECK(aurora::detail::keysym_to_keycode(ks::AURORA_KEYSYM_A) == KeyCode::A);
    AURORA_TEST_CHECK(aurora::detail::keysym_to_keycode(ks::AURORA_KEYSYM_Z) == KeyCode::Z);
    AURORA_TEST_CHECK(aurora::detail::keysym_to_keycode(ks::AURORA_KEYSYM_0) == KeyCode::D0);
    AURORA_TEST_CHECK(aurora::detail::keysym_to_keycode(ks::AURORA_KEYSYM_9) == KeyCode::D9);
}

AURORA_TEST_CASE(function_and_navigation_keys_map) {
    AURORA_TEST_CHECK(aurora::detail::keysym_to_keycode(ks::AURORA_KEYSYM_F1) == KeyCode::F1);
    AURORA_TEST_CHECK(aurora::detail::keysym_to_keycode(ks::AURORA_KEYSYM_F12) == KeyCode::F12);
    AURORA_TEST_CHECK(aurora::detail::keysym_to_keycode(ks::AURORA_KEYSYM_Left) == KeyCode::ArrowLeft);
    AURORA_TEST_CHECK(aurora::detail::keysym_to_keycode(ks::AURORA_KEYSYM_Right) == KeyCode::ArrowRight);
    AURORA_TEST_CHECK(aurora::detail::keysym_to_keycode(ks::AURORA_KEYSYM_Up) == KeyCode::ArrowUp);
    AURORA_TEST_CHECK(aurora::detail::keysym_to_keycode(ks::AURORA_KEYSYM_Down) == KeyCode::ArrowDown);
    AURORA_TEST_CHECK(aurora::detail::keysym_to_keycode(ks::AURORA_KEYSYM_Home) == KeyCode::Home);
    AURORA_TEST_CHECK(aurora::detail::keysym_to_keycode(ks::AURORA_KEYSYM_End) == KeyCode::End);
    AURORA_TEST_CHECK(aurora::detail::keysym_to_keycode(ks::AURORA_KEYSYM_Prior) == KeyCode::PageUp);
    AURORA_TEST_CHECK(aurora::detail::keysym_to_keycode(ks::AURORA_KEYSYM_Next) == KeyCode::PageDown);
}

// 主键盘 Insert（0xFF63）与小键盘 `KeypadInsert`（0xFF9E）在 X11 / Wayland 上各占独立码点，故本后端
// 是**唯一**能把两区分开的后端——主档因此单列一档、不与 `KeypadInsert` 合并（Win32 / GLFW 分不开，
// 恒给主档）。两条互串断言是这条的本体：任意一方被并掉都会转红。
AURORA_TEST_CASE(main_keyboard_insert_maps_to_insert) {
    AURORA_TEST_CHECK(ks::AURORA_KEYSYM_Insert == 0xFF63UL);
    AURORA_TEST_CHECK(aurora::detail::keysym_to_keycode(ks::AURORA_KEYSYM_Insert) == KeyCode::Insert);
    AURORA_TEST_CHECK(aurora::detail::keysym_to_keycode(ks::AURORA_KEYSYM_Insert) != KeyCode::KeypadInsert);
    AURORA_TEST_CHECK(aurora::detail::keysym_to_keycode(ks::AURORA_KEYSYM_KP_Insert) == KeyCode::KeypadInsert);
    AURORA_TEST_CHECK(aurora::detail::keysym_to_keycode(ks::AURORA_KEYSYM_KP_Insert) != KeyCode::Insert);
}

// KP_Enter 并入 Enter 是既有决定（头注释已落定），此处锁住它不被某次「补全小键盘」改动推翻。
AURORA_TEST_CASE(keypad_enter_shares_the_main_enter_code) {
    AURORA_TEST_CHECK(aurora::detail::keysym_to_keycode(ks::AURORA_KEYSYM_Return) == KeyCode::Enter);
    AURORA_TEST_CHECK(aurora::detail::keysym_to_keycode(ks::AURORA_KEYSYM_KP_Enter) == KeyCode::Enter);
}

// Keypad0-9 在 X11 是连号区间（0xFFB0..0xFFB9），与主键盘数字行同形走区间判。
// 逐值锁死是为了守住「区间首项 + 偏移」这条映射在两端都被钉住：删掉任一端都会静默丢键。
AURORA_TEST_CASE(keypad_digits_map_by_contiguous_range) {
    AURORA_TEST_CHECK(aurora::detail::keysym_to_keycode(ks::AURORA_KEYSYM_KP_0) == KeyCode::Keypad0);
    AURORA_TEST_CHECK(aurora::detail::keysym_to_keycode(ks::AURORA_KEYSYM_KP_0 + 1UL) == KeyCode::Keypad1);
    AURORA_TEST_CHECK(aurora::detail::keysym_to_keycode(ks::AURORA_KEYSYM_KP_0 + 5UL) == KeyCode::Keypad5);
    AURORA_TEST_CHECK(aurora::detail::keysym_to_keycode(ks::AURORA_KEYSYM_KP_9) == KeyCode::Keypad9);
    // 区间的上界不得越界：Keypad9 的下一位（0xFFBA）在 X11 未定义，落 Unknown。
    AURORA_TEST_CHECK(aurora::detail::keysym_to_keycode(ks::AURORA_KEYSYM_KP_9 + 1UL) == KeyCode::Unknown);
    // 区间的下界紧邻 `KeypadDivide`（0xFFAF）——它**不是**越界值，而是另一个已映射键。
    // 这条同时守住「Keypad0-9 的区间判不得把紧邻的运算键吞进来」。
    AURORA_TEST_CHECK(ks::AURORA_KEYSYM_KP_0 - 1UL == ks::AURORA_KEYSYM_KP_Divide);
    AURORA_TEST_CHECK(aurora::detail::keysym_to_keycode(ks::AURORA_KEYSYM_KP_0 - 1UL) == KeyCode::KeypadDivide);
}

AURORA_TEST_CASE(keypad_navigation_and_operator_keys_map) {
    AURORA_TEST_CHECK(aurora::detail::keysym_to_keycode(ks::AURORA_KEYSYM_KP_Insert) == KeyCode::KeypadInsert);
    AURORA_TEST_CHECK(aurora::detail::keysym_to_keycode(ks::AURORA_KEYSYM_KP_Delete) == KeyCode::KeypadDelete);
    AURORA_TEST_CHECK(aurora::detail::keysym_to_keycode(ks::AURORA_KEYSYM_KP_Begin) == KeyCode::KeypadBegin);
    AURORA_TEST_CHECK(aurora::detail::keysym_to_keycode(ks::AURORA_KEYSYM_KP_Home) == KeyCode::KeypadHome);
    AURORA_TEST_CHECK(aurora::detail::keysym_to_keycode(ks::AURORA_KEYSYM_KP_End) == KeyCode::KeypadEnd);
    AURORA_TEST_CHECK(aurora::detail::keysym_to_keycode(ks::AURORA_KEYSYM_KP_Prior) == KeyCode::KeypadPrior);
    AURORA_TEST_CHECK(aurora::detail::keysym_to_keycode(ks::AURORA_KEYSYM_KP_Next) == KeyCode::KeypadNext);
    AURORA_TEST_CHECK(aurora::detail::keysym_to_keycode(ks::AURORA_KEYSYM_KP_Add) == KeyCode::KeypadAdd);
    AURORA_TEST_CHECK(aurora::detail::keysym_to_keycode(ks::AURORA_KEYSYM_KP_Subtract) == KeyCode::KeypadSubtract);
    AURORA_TEST_CHECK(aurora::detail::keysym_to_keycode(ks::AURORA_KEYSYM_KP_Multiply) == KeyCode::KeypadMultiply);
    AURORA_TEST_CHECK(aurora::detail::keysym_to_keycode(ks::AURORA_KEYSYM_KP_Divide) == KeyCode::KeypadDivide);
    AURORA_TEST_CHECK(aurora::detail::keysym_to_keycode(ks::AURORA_KEYSYM_KP_Decimal) == KeyCode::KeypadDecimal);
    AURORA_TEST_CHECK(aurora::detail::keysym_to_keycode(ks::AURORA_KEYSYM_KP_Separator) == KeyCode::KeypadSeparator);
}

// 小键盘导航键与主键盘导航键在 X11 上是**不同 keysym**，故本后端天然可区分——
// 这正是 Win32 侧做不到、必须借 lParam 扫描码的那一段。两组映射必须各自成立、互不串码。
AURORA_TEST_CASE(keypad_navigation_does_not_alias_mainboard_keys) {
    AURORA_TEST_CHECK(aurora::detail::keysym_to_keycode(ks::AURORA_KEYSYM_KP_Home) !=
                      aurora::detail::keysym_to_keycode(ks::AURORA_KEYSYM_Home));
    AURORA_TEST_CHECK(aurora::detail::keysym_to_keycode(ks::AURORA_KEYSYM_KP_End) !=
                      aurora::detail::keysym_to_keycode(ks::AURORA_KEYSYM_End));
    AURORA_TEST_CHECK(aurora::detail::keysym_to_keycode(ks::AURORA_KEYSYM_KP_Prior) !=
                      aurora::detail::keysym_to_keycode(ks::AURORA_KEYSYM_Prior));
    AURORA_TEST_CHECK(aurora::detail::keysym_to_keycode(ks::AURORA_KEYSYM_KP_Next) !=
                      aurora::detail::keysym_to_keycode(ks::AURORA_KEYSYM_Next));
    // Insert 同理：本后端分得开，故主键盘 Insert 与 `KeypadInsert` 必须各归各档。
    AURORA_TEST_CHECK(aurora::detail::keysym_to_keycode(ks::AURORA_KEYSYM_KP_Insert) !=
                      aurora::detail::keysym_to_keycode(ks::AURORA_KEYSYM_Insert));
    // `KeypadBegin`（0xFF9D）与 `KeypadHome`（0xFF95）是**两个不同**的 keysym：前者是小键盘 5 无
    // NumLock 时的 Home 位，后者是小键盘 Home 键位。两者不得混为同一码。
    AURORA_TEST_CHECK(ks::AURORA_KEYSYM_KP_Begin != ks::AURORA_KEYSYM_KP_Home);
}

// KP_Equal（0xFFBD）在 KeyCode 里无对应码位（小键盘等号无独立 GUI 语义），故落 Unknown，
// 而不是臆造一个码位。这条锁住「不建模」这个决定。
AURORA_TEST_CASE(keypad_equal_has_no_code_and_falls_back_to_unknown) {
    AURORA_TEST_CHECK(aurora::detail::keysym_to_keycode(ks::AURORA_KEYSYM_KP_Equal) == KeyCode::Unknown);
}

AURORA_TEST_CASE(unmapped_keysym_falls_back_to_unknown) {
    AURORA_TEST_CHECK(aurora::detail::keysym_to_keycode(0UL) == KeyCode::Unknown);
    AURORA_TEST_CHECK(aurora::detail::keysym_to_keycode(0xFFFFFFFFUL) == KeyCode::Unknown);
}

// 补齐既有测试未覆盖的具名键与标点键 switch 分支：Escape / Tab / BackSpace / Delete /
// Space / 左右修饰键（Shift·Control·Alt·Super）/ 以及全部主键盘标点（minus~grave）。
// 这些分支与已锁定的区间判、KP_* 段共同构成 keysym_map 的完整映射表。
AURORA_TEST_CASE(remaining_named_and_punctuation_keys_map) {
    AURORA_TEST_CHECK(aurora::detail::keysym_to_keycode(ks::AURORA_KEYSYM_Escape) == KeyCode::Escape);
    AURORA_TEST_CHECK(aurora::detail::keysym_to_keycode(ks::AURORA_KEYSYM_Tab) == KeyCode::Tab);
    AURORA_TEST_CHECK(aurora::detail::keysym_to_keycode(ks::AURORA_KEYSYM_BackSpace) == KeyCode::Backspace);
    AURORA_TEST_CHECK(aurora::detail::keysym_to_keycode(ks::AURORA_KEYSYM_Delete) == KeyCode::Delete);
    AURORA_TEST_CHECK(aurora::detail::keysym_to_keycode(ks::AURORA_KEYSYM_space) == KeyCode::Space);

    // 左右修饰键各合并到同一逻辑键（不区分左右物理键）。
    AURORA_TEST_CHECK(aurora::detail::keysym_to_keycode(ks::AURORA_KEYSYM_Shift_L) == KeyCode::Shift);
    AURORA_TEST_CHECK(aurora::detail::keysym_to_keycode(ks::AURORA_KEYSYM_Shift_R) == KeyCode::Shift);
    AURORA_TEST_CHECK(aurora::detail::keysym_to_keycode(ks::AURORA_KEYSYM_Control_L) == KeyCode::Control);
    AURORA_TEST_CHECK(aurora::detail::keysym_to_keycode(ks::AURORA_KEYSYM_Control_R) == KeyCode::Control);
    AURORA_TEST_CHECK(aurora::detail::keysym_to_keycode(ks::AURORA_KEYSYM_Alt_L) == KeyCode::Alt);
    AURORA_TEST_CHECK(aurora::detail::keysym_to_keycode(ks::AURORA_KEYSYM_Alt_R) == KeyCode::Alt);
    AURORA_TEST_CHECK(aurora::detail::keysym_to_keycode(ks::AURORA_KEYSYM_Super_L) == KeyCode::Meta);
    AURORA_TEST_CHECK(aurora::detail::keysym_to_keycode(ks::AURORA_KEYSYM_Super_R) == KeyCode::Meta);

    // 主键盘标点行：键码逐位映射到对应 KeyCode。
    AURORA_TEST_CHECK(aurora::detail::keysym_to_keycode(ks::AURORA_KEYSYM_minus) == KeyCode::Minus);
    AURORA_TEST_CHECK(aurora::detail::keysym_to_keycode(ks::AURORA_KEYSYM_equal) == KeyCode::Equal);
    AURORA_TEST_CHECK(aurora::detail::keysym_to_keycode(ks::AURORA_KEYSYM_bracket_left) == KeyCode::LeftBracket);
    AURORA_TEST_CHECK(aurora::detail::keysym_to_keycode(ks::AURORA_KEYSYM_bracket_right) == KeyCode::RightBracket);
    AURORA_TEST_CHECK(aurora::detail::keysym_to_keycode(ks::AURORA_KEYSYM_backslash) == KeyCode::Backslash);
    AURORA_TEST_CHECK(aurora::detail::keysym_to_keycode(ks::AURORA_KEYSYM_semicolon) == KeyCode::Semicolon);
    AURORA_TEST_CHECK(aurora::detail::keysym_to_keycode(ks::AURORA_KEYSYM_apostrophe) == KeyCode::Quote);
    AURORA_TEST_CHECK(aurora::detail::keysym_to_keycode(ks::AURORA_KEYSYM_comma) == KeyCode::Comma);
    AURORA_TEST_CHECK(aurora::detail::keysym_to_keycode(ks::AURORA_KEYSYM_period) == KeyCode::Period);
    AURORA_TEST_CHECK(aurora::detail::keysym_to_keycode(ks::AURORA_KEYSYM_slash) == KeyCode::Slash);
    AURORA_TEST_CHECK(aurora::detail::keysym_to_keycode(ks::AURORA_KEYSYM_grave) == KeyCode::Backquote);
}

// 反向表（`keycode_to_keysym`）与正向表必须互逆：正向服务事件翻译，反向服务「把组合键交给
// 一条独立通道去认键」（OS 级全局热键的 `XKeysymToKeycode` 入参）。两份表漂移的症状是
// 「组合注册成功但永远不触发」，在真机上极难归因，故对全枚举跑往返。
AURORA_TEST_CASE(reverse_table_round_trips_through_the_forward_table) {
    // 枚举里 0..123 是现有全部取值区间（`Insert = 123` 是当前最大码位）。逐值扫，
    // 凡反向表给出非 0 的都必须能被正向表原样还原——这条不依赖手写清单，新增键位自动纳入。
    int mapped = 0;
    for (int raw = 0; raw <= static_cast<int>(KeyCode::Insert); ++raw) {
        const auto key = static_cast<KeyCode>(raw);
        const unsigned long sym = aurora::detail::keycode_to_keysym(key);
        if (sym == 0UL) {
            continue;
        }
        ++mapped;
        AURORA_TEST_CHECK(aurora::detail::keysym_to_keycode(sym) == key);
    }
    // 可映射的码位数量下限：A-Z(26) + D0-D9(10) + F1-F12(12) + 编辑/导航/标点(26) + KP_* 段(23)
    // = 97（修饰键与 `Unknown` 不计）。断言下限而非精确值：新增键位时用例不因「多了一个」而红，
    // 但少一个（漏写反向分支）必定红。
    AURORA_TEST_CHECK(mapped >= 97);
}

// 反向表**刻意**留给 0 的五类：`Unknown` 与四个修饰键（它们只作修饰位，不能当被注册的主键，
// 与 Win32 / macOS 两条后端的口径一致）。这条锁住「不把修饰键当主键」这个决定。
AURORA_TEST_CASE(reverse_table_leaves_unknown_and_modifiers_unmapped) {
    AURORA_TEST_CHECK_EQ(aurora::detail::keycode_to_keysym(KeyCode::Unknown), 0UL);
    AURORA_TEST_CHECK_EQ(aurora::detail::keycode_to_keysym(KeyCode::Shift), 0UL);
    AURORA_TEST_CHECK_EQ(aurora::detail::keycode_to_keysym(KeyCode::Control), 0UL);
    AURORA_TEST_CHECK_EQ(aurora::detail::keycode_to_keysym(KeyCode::Alt), 0UL);
    AURORA_TEST_CHECK_EQ(aurora::detail::keycode_to_keysym(KeyCode::Meta), 0UL);

    // 有代表性的非 0 返回值：字母取小写 keysym（与正向表的两区间同解），
    // 回车取主键盘 Return（`KP_Enter` 并入 `Enter` 的既有决定），小键盘各占独立码点。
    AURORA_TEST_CHECK_EQ(aurora::detail::keycode_to_keysym(KeyCode::A), ks::AURORA_KEYSYM_a);
    AURORA_TEST_CHECK_EQ(aurora::detail::keycode_to_keysym(KeyCode::Z), ks::AURORA_KEYSYM_z);
    AURORA_TEST_CHECK_EQ(aurora::detail::keycode_to_keysym(KeyCode::Enter), ks::AURORA_KEYSYM_Return);
    AURORA_TEST_CHECK_EQ(aurora::detail::keycode_to_keysym(KeyCode::Insert), ks::AURORA_KEYSYM_Insert);
    AURORA_TEST_CHECK_EQ(aurora::detail::keycode_to_keysym(KeyCode::KeypadInsert), ks::AURORA_KEYSYM_KP_Insert);
    AURORA_TEST_CHECK_EQ(aurora::detail::keycode_to_keysym(KeyCode::Keypad0), ks::AURORA_KEYSYM_KP_0);
    AURORA_TEST_CHECK_EQ(aurora::detail::keycode_to_keysym(KeyCode::PageUp), ks::AURORA_KEYSYM_Prior);
}

}  // namespace aurora::test_cases::utest_keysym_map
