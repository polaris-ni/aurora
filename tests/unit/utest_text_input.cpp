/// 测试类型: unit
/// 目标单元: include/aurora/widget/text_input.h
/// 测试说明: 覆盖 TextInput——Props 构造与链式 setter、只读/限长/禁用状态、布局尺寸与字号关系、
/// 经公开文本输入入口验证 on_changed 回调与截断/吞输入行为、IME 组合输入（preedit 显示 /
/// 上屏落字 / 限长 / 失焦取消 / 参与测量）、Shift+方向键扩选的字符数与退格删选区、
/// Home/End 跳端点与扩选（含经派发器送达焦点控件）、序列化往返与默认键省略、
/// Ctrl+X 在剪贴板写入失败时不删选区且留诊断、`value` 可写来源行的双向绑定（键入写穿当前源 /
/// 换源 / 反序列化写穿）、八枚色行与线宽的主题令牌回落及撤表态恢复随主题、`font_size` 派生档
/// 随作用域字阶（表态脱离 / 撤表态回随 / 非正读数的兜底）

#include <algorithm>
#include <memory>
#include <string>
#include <utility>

#include "aurora/app/clipboard.h"
#include "aurora/core/diagnostics.h"
#include "aurora/core/directionality.h"
#include "aurora/core/log.h"
#include "aurora/core/platform.h"
#include "aurora/environment/environment.h"
#include "aurora/event/dispatcher.h"
#include "aurora/layout/layout_engine.h"
#include "aurora/render/font_engine.h"
#include "aurora/render/painter.h"
#include "aurora/state/state.h"
#include "aurora/theming/theme.h"
#include "aurora/theming/theme_scope.h"
#include "aurora/widget/text_input.h"
#include "framework/aurora_test.h"
#include "framework/clipboard_memory_backend.h"
#include "framework/json_access.h"

namespace aurora::test_cases::utest_text_input {
namespace clipboard_memory = aurora::testing::clipboard_memory;
using aurora::testing::require_child;
using aurora::testing::require_child_at;
using aurora::testing::require_field;

using aurora::testing::require_value;

namespace {

auto bounded(float w, float h) -> Constraints {
    return Constraints{.min = Size{.width = 0.0F, .height = 0.0F}, .max = Size{.width = w, .height = h}};
}

/// 造一个注入了指定主题的构建上下文（根级环境，无父指针）。
/// 返回 holder + ctx：`ctx.env` 指向 holder 内的 Environment，二者须在同作用域内使用
/// （调用方持有 holder 即保证环境存活；BuildContext 本就只供当帧读取）。
auto themed_ctx(const Theme &t) -> std::pair<std::shared_ptr<Environment>, BuildContext> {
    auto env = std::make_shared<Environment>();
    env->set_local(t);
    BuildContext ctx;
    ctx.env = env.get();
    return {std::move(env), ctx};
}

/// @brief 本平台事件侧的主修饰键位：macOS 上是 Command（按物理真值折成 `Meta`），其余是 Ctrl。
/// @return 该平台的按住位。
[[nodiscard]] constexpr auto platform_primary_bit() -> ModifierKey {
#ifdef AURORA_PLATFORM_MACOS
    return ModifierKey::Meta;
#else
    return ModifierKey::Control;
#endif
}

}  // namespace

/// 探针：把只在库内消费的表态位提到可读位置（`present` 不升公共面）。
class TextInputProbe final : public TextInput {
  public:
    using TextInput::layout_font_family_;
    using TextInput::present;
};

AURORA_TEST_CASE(enter_key_reaches_submit_callback_via_dispatcher) {
    auto field = std::make_shared<TextInput>();
    field->set_value("hello");
    int submits = 0;
    std::string submitted;
    field->set_on_submit([&submits, &submitted](const std::string &v) -> void {
        ++submits;
        submitted = v;
    });

    FocusManager fm;
    fm.set_root(field.get());

    // 未聚焦：Enter 不消费，也不触发提交。
    KeyEvent enter_unfocused;
    enter_unfocused.key = static_cast<int>(KeyCode::Enter);
    enter_unfocused.action = KeyAction::Down;
    AURORA_TEST_CHECK_FALSE(EventDispatcher::dispatch(*field, enter_unfocused, fm));
    AURORA_TEST_CHECK_EQ(submits, 0);

    // Tab 聚焦（根即唯一候选）。
    KeyEvent tab;
    tab.key = static_cast<int>(KeyCode::Tab);
    tab.action = KeyAction::Down;
    AURORA_TEST_CHECK_TRUE(EventDispatcher::dispatch(*field, tab, fm));
    AURORA_TEST_CHECK_TRUE(fm.focused() == field.get());

    // 聚焦后 Enter：经键盘入口触发 on_submit 并消费（而非被激活语义吞掉）。
    KeyEvent enter;
    enter.key = static_cast<int>(KeyCode::Enter);
    enter.action = KeyAction::Down;
    AURORA_TEST_CHECK_TRUE(EventDispatcher::dispatch(*field, enter, fm));
    AURORA_TEST_CHECK_EQ(submits, 1);
    AURORA_TEST_CHECK_EQ(submitted, std::string{"hello"});
}

AURORA_TEST_CASE(props_constructor_sets_initial_state) {
    const TextInputProps props = TextInputProps().set_value("init").set_placeholder("ph").set_font_size(16.0F);
    TextInput const ti{props};
    AURORA_TEST_CHECK_EQ(ti.value(), std::string{"init"});

    Json out = Json::object();
    ti.serialize_props(out);
    AURORA_TEST_CHECK_EQ(require_field<std::string>(out, "value"), "init");
    AURORA_TEST_CHECK_EQ(require_field<std::string>(out, "placeholder"), "ph");
    AURORA_TEST_CHECK_NEAR(require_field<float>(out, "font_size"), 16.0F, 1e-4F);
}

AURORA_TEST_CASE(chained_setters_update_serialized_props) {
    TextInput ti;
    ti.set_value("v").set_placeholder("p").set_font_size(20.0F);
    AURORA_TEST_CHECK_EQ(ti.value(), std::string{"v"});

    Json out = Json::object();
    ti.serialize_props(out);
    AURORA_TEST_CHECK_EQ(require_field<std::string>(out, "value"), "v");
    AURORA_TEST_CHECK_EQ(require_field<std::string>(out, "placeholder"), "p");
    AURORA_TEST_CHECK_NEAR(require_field<float>(out, "font_size"), 20.0F, 1e-4F);

    // 再次 setter 覆盖旧值。
    ti.set_value("w");
    AURORA_TEST_CHECK_EQ(ti.value(), std::string{"w"});
}

AURORA_TEST_CASE(read_only_flag_state_and_serialization) {
    TextInput ti;
    AURORA_TEST_CHECK_FALSE(ti.read_only());
    ti.set_read_only(true);
    AURORA_TEST_CHECK_TRUE(ti.read_only());

    Json out = Json::object();
    ti.serialize_props(out);
    AURORA_TEST_CHECK_TRUE(out.contains("read_only"));
    AURORA_TEST_CHECK_EQ(require_field<bool>(out, "read_only"), true);

    // 默认只读=false 时不落盘（键省略语义）。
    Json defaults = Json::object();
    TextInput const def;
    def.serialize_props(defaults);
    AURORA_TEST_CHECK_FALSE(defaults.contains("read_only"));
}

AURORA_TEST_CASE(layout_uses_finite_width_and_pads_height) {
    // 有限约束宽度直接采用；未表态盒高 = 主题 control_height（进程级 light 档 30dp），文本框内垂直居中。
    TextInput ti;
    LayoutEngine::layout(ti, bounded(300.0F, 200.0F));
    AURORA_TEST_CHECK_NEAR(ti.size().width, 300.0F, 1e-4F);
    AURORA_TEST_CHECK_NEAR(ti.size().height, 30.0F, 1e-4F);

    // 字号不再驱动盒高（高度跟随令牌）：两档字号同高；显式表态压过令牌。
    TextInput small_input;
    small_input.set_font_size(10.0F);
    LayoutEngine::layout(small_input, bounded(300.0F, 300.0F));
    TextInput big;
    big.set_font_size(30.0F);
    LayoutEngine::layout(big, bounded(300.0F, 300.0F));
    AURORA_TEST_CHECK_NEAR(small_input.size().height, big.size().height, 1e-4F);
    TextInput tall;
    tall.set_font_size(30.0F);
    tall.set_box_height(48.0F);
    LayoutEngine::layout(tall, bounded(300.0F, 300.0F));
    AURORA_TEST_CHECK_NEAR(tall.size().height, 48.0F, 1e-4F);
}

AURORA_TEST_CASE(text_input_entry_fires_on_changed) {
    // 经公开文本输入入口（on_text_input）直接驱动：焦点经公开通知入口 on_focus_change
    // 置位，不经 FocusManager/事件派发器，纯状态验证。
    TextInput ti;
    int fired = 0;
    std::string last;
    ti.set_on_changed([&fired, &last](const std::string &v) -> void {
        ++fired;
        last = v;
    });
    ti.on_focus_change(true);

    TextInputEvent first;
    first.text = "ab";
    ti.on_text_input(first);
    AURORA_TEST_CHECK_TRUE(first.is_handled);
    AURORA_TEST_CHECK_EQ(ti.value(), std::string{"ab"});
    AURORA_TEST_CHECK_EQ(fired, 1);
    AURORA_TEST_CHECK_EQ(last, std::string{"ab"});

    TextInputEvent second;
    second.text = "cd";
    ti.on_text_input(second);
    AURORA_TEST_CHECK_EQ(ti.value(), std::string{"abcd"});
    AURORA_TEST_CHECK_EQ(fired, 2);
    AURORA_TEST_CHECK_EQ(last, std::string{"abcd"});
}

AURORA_TEST_CASE(max_length_truncates_and_swallows_overflow) {
    // max_length 按码点计数：超额部分截断；无额度时吞输入且不触发回调。
    TextInput ti;
    ti.set_max_length(3);
    ti.on_focus_change(true);
    int fired = 0;
    ti.set_on_changed([&fired](const std::string &) -> void { ++fired; });

    TextInputEvent overflowed;
    overflowed.text = "abcd";
    ti.on_text_input(overflowed);
    AURORA_TEST_CHECK_TRUE(overflowed.is_handled);
    AURORA_TEST_CHECK_EQ(ti.value(), std::string{"abc"});
    AURORA_TEST_CHECK_EQ(fired, 1);

    TextInputEvent no_room;
    no_room.text = "x";
    ti.on_text_input(no_room);
    AURORA_TEST_CHECK_TRUE(no_room.is_handled);
    AURORA_TEST_CHECK_EQ(ti.value(), std::string{"abc"});
    AURORA_TEST_CHECK_EQ(fired, 1);  // 无额度：值与回调均不变
}

AURORA_TEST_CASE(read_only_and_disabled_swallow_text_input) {
    // 只读：吞输入并消费事件，不落字、不回调。
    TextInput ro;
    ro.set_read_only(true);
    ro.on_focus_change(true);
    int ro_fired = 0;
    ro.set_on_changed([&ro_fired](const std::string &) -> void { ++ro_fired; });
    TextInputEvent ro_event;
    ro_event.text = "x";
    ro.on_text_input(ro_event);
    AURORA_TEST_CHECK_TRUE(ro_event.is_handled);
    AURORA_TEST_CHECK_EQ(ro.value(), std::string{});
    AURORA_TEST_CHECK_EQ(ro_fired, 0);

    // 禁用：入口直接返回，连事件都不消费。
    TextInput disabled;
    disabled.set_enabled(false);
    disabled.on_focus_change(true);
    TextInputEvent disabled_event;
    disabled_event.text = "x";
    disabled.on_text_input(disabled_event);
    AURORA_TEST_CHECK_FALSE(disabled_event.is_handled);
    AURORA_TEST_CHECK_EQ(disabled.value(), std::string{});
}

AURORA_TEST_CASE(composition_shows_preedit_without_touching_value) {
    // 拼音输入的完整三段序列：preedit → 候选替换 → 上屏。
    // 关键不变量：preedit 期间 value() 保持干净（golden 可复现），仅上屏时落字。
    TextInput ti;
    ti.on_focus_change(true);

    TextCompositionEvent typing;
    typing.preedit = "nihao";
    typing.cursor_index = 5;
    ti.on_text_composition(typing);
    AURORA_TEST_CHECK_TRUE(typing.is_handled);
    AURORA_TEST_CHECK_TRUE(ti.is_composing());
    AURORA_TEST_CHECK_EQ(ti.preedit(), std::string{"nihao"});
    AURORA_TEST_CHECK_EQ(ti.value(), std::string{""});  // 未上屏，值不变
    AURORA_TEST_CHECK_EQ(ti.composition_cursor(), static_cast<std::size_t>(5));
    AURORA_TEST_CHECK_EQ(ti.accessibility_value(), std::string{"nihao"});  // 读屏需播报组合态

    TextCompositionEvent candidate;
    candidate.preedit = "你好";  // CJK-LITERAL: cjk-fixture - IME preedit must be Han to exercise the path
    candidate.cursor_index = 2;
    ti.on_text_composition(candidate);
    AURORA_TEST_CHECK_EQ(ti.preedit(), std::string{"你好"});  // CJK-LITERAL: cjk-fixture - same Han preedit read back
    AURORA_TEST_CHECK_EQ(ti.value(), std::string{""});

    TextCompositionEvent commit;
    commit.committed = "你好";  // CJK-LITERAL: cjk-fixture - IME commit text must be Han
    ti.on_text_composition(commit);
    AURORA_TEST_CHECK_FALSE(ti.is_composing());
    AURORA_TEST_CHECK_EQ(ti.preedit(), std::string{""});
    AURORA_TEST_CHECK_EQ(ti.value(), std::string{"你好"});  // CJK-LITERAL: cjk-fixture - Han commit stored as value
    // CJK-LITERAL: cjk-fixture - the screen reader announces the Han commit verbatim
    AURORA_TEST_CHECK_EQ(ti.accessibility_value(), std::string{"你好"});
}

AURORA_TEST_CASE(composition_commit_respects_max_length_read_only_and_disabled) {
    // 上屏文本走与普通输入同一条 `insert_at_caret`，故限长语义自动一致。
    TextInput limited;
    limited.set_max_length(2);
    limited.on_focus_change(true);
    TextCompositionEvent over;
    over.committed = "abcdef";
    limited.on_text_composition(over);
    AURORA_TEST_CHECK_EQ(limited.value(), std::string{"ab"});

    // 只读：吞事件、不上屏、不显示 preedit
    TextInput ro;
    ro.set_value("keep").set_read_only(true);
    ro.on_focus_change(true);
    TextCompositionEvent blocked;
    blocked.preedit = "ni";
    blocked.committed = "x";
    ro.on_text_composition(blocked);
    AURORA_TEST_CHECK_TRUE(blocked.is_handled);
    AURORA_TEST_CHECK_FALSE(ro.is_composing());
    AURORA_TEST_CHECK_EQ(ro.value(), std::string{"keep"});

    // 禁用：与 TextInputEvent 一致，连事件都不消费
    TextInput disabled;
    disabled.set_enabled(false);
    disabled.on_focus_change(true);
    TextCompositionEvent ignored;
    ignored.preedit = "ni";
    disabled.on_text_composition(ignored);
    AURORA_TEST_CHECK_FALSE(ignored.is_handled);
    AURORA_TEST_CHECK_FALSE(disabled.is_composing());
}

AURORA_TEST_CASE(blur_cancels_pending_composition) {
    // 失焦即取消未上屏的组合（平台 IME 惯例），且取消不落字。
    TextInput ti;
    ti.on_focus_change(true);
    TextCompositionEvent composing;
    composing.preedit = "zhong";
    composing.sel_start = 0;
    composing.sel_end = 5;
    ti.on_text_composition(composing);
    AURORA_TEST_CHECK_TRUE(ti.is_composing());

    ti.on_focus_change(false);
    AURORA_TEST_CHECK_FALSE(ti.is_composing());
    AURORA_TEST_CHECK_EQ(ti.preedit(), std::string{""});
    AURORA_TEST_CHECK_EQ(ti.value(), std::string{""});
}

AURORA_TEST_CASE(preedit_participates_in_layout_measurement) {
    // preedit 参与宽度测量：组合中的中文应把输入框撑开（否则文字被裁切）。
    // 注意用无界约束测内在宽度——有界约束下 on_layout 恒取 c.max.width，观察不到内容差异。
    const Constraints loose{};  // max = 无限
    TextInput base;
    base.set_value("ab");
    LayoutEngine::layout(base, loose);

    TextInput composing;
    composing.set_value("ab");
    composing.on_focus_change(true);
    TextCompositionEvent e;
    // CJK-LITERAL: cjk-fixture - a Han preedit is what widens the field while composing
    e.preedit = "你好吗";
    composing.on_text_composition(e);
    LayoutEngine::layout(composing, loose);

    AURORA_TEST_CHECK_TRUE(composing.size().width > base.size().width);
    AURORA_TEST_CHECK_NEAR(composing.size().height, base.size().height, 1e-4F);  // 单行：高度不变
}

AURORA_TEST_CASE(serialize_deserialize_roundtrip_and_defaults) {
    TextInput src;
    src.set_value("user")
        .set_placeholder("type here")
        .set_font_size(18.0F)
        .set_background(Color(10, 20, 30, 40))
        .set_max_length(5)
        .set_read_only(true)
        .set_obscure_text(true)
        .set_focused_border_color(Color(1, 2, 3, 4));

    Json props = Json::object();
    src.serialize_props(props);
    AURORA_TEST_CHECK_EQ(require_field<std::string>(props, "value"), "user");
    AURORA_TEST_CHECK_EQ(require_field<int>(props, "max_length"), 5);
    AURORA_TEST_CHECK_EQ(require_field<bool>(props, "read_only"), true);
    AURORA_TEST_CHECK_EQ(require_field<bool>(props, "obscure_text"), true);
    AURORA_TEST_CHECK_EQ(require_child_at(*require_child(props, "background"), 0)->as_or<int>(-1), 10);
    AURORA_TEST_CHECK_EQ(require_child_at(*require_child(props, "focused_border_color"), 2)->as_or<int>(-1), 3);

    TextInput dst;
    dst.deserialize_props(props);
    AURORA_TEST_CHECK_EQ(dst.value(), std::string{"user"});
    AURORA_TEST_CHECK_TRUE(dst.read_only());
    Json back = Json::object();
    dst.serialize_props(back);
    AURORA_TEST_CHECK_EQ(require_field<std::string>(back, "placeholder"), "type here");
    AURORA_TEST_CHECK_NEAR(require_field<float>(back, "font_size"), 18.0F, 1e-4F);
    AURORA_TEST_CHECK_EQ(require_child_at(*require_child(back, "background"), 3)->as_or<int>(-1), 40);
    AURORA_TEST_CHECK_EQ(require_child_at(*require_child(back, "focused_border_color"), 0)->as_or<int>(-1), 1);

    // 写面不夹取：负线宽按原值存下并落盘，绘制侧的 `bw > 0` 门自然把它按「不描边」处理。
    TextInput negative;
    negative.set_border_width(-5.0F);
    Json negative_props = Json::object();
    negative.serialize_props(negative_props);
    AURORA_TEST_CHECK_NEAR(require_field<float>(negative_props, "border_width"), -5.0F, 1e-4F);

    // 读面受约束：同一份 JSON 反序列化时 `border_width >= 0` 判据不过 ⇒ 撤表态，生效值退回主题回落档。
    TextInputProbe rejected;
    rejected.deserialize_props(negative_props);
    AURORA_TEST_CHECK_FALSE(rejected.present(TextInput::border_width_row()));
    Json rejected_props = Json::object();
    rejected.serialize_props(rejected_props);
    AURORA_TEST_CHECK_FALSE(rejected_props.contains("border_width"));

    // 默认值省略语义：未设置的键不落盘。
    Json defaults = Json::object();
    TextInput const def;
    def.serialize_props(defaults);
    AURORA_TEST_CHECK_FALSE(defaults.contains("focused_border_color"));  // 保留「跟随主题」语义
    AURORA_TEST_CHECK_FALSE(defaults.contains("max_length"));
    AURORA_TEST_CHECK_FALSE(defaults.contains("obscure_text"));
}

AURORA_TEST_CASE(cursor_shape_hook_defaults_to_ibeam) {
    // TextInput 悬停默认 IBeam（控件级虚钩子）；修饰链显式声明在派发器解析时优先，此处只验钩子值。
    TextInput const ti;
    AURORA_TEST_CHECK(ti.cursor_shape() == std::optional{CursorShape::IBeam});
}

AURORA_TEST_CASE(rtl_arrow_keys_invert_logical_direction) {
    // RTL 输入框方向键按视觉语义反转——ArrowRight = 逻辑后退。
    // 末尾输入 "ab"（caret=2）后按 ArrowRight：RTL 下 caret 退到 1，再输入 X → "aXb"；
    // LTR 对照组：ArrowRight 在末尾 no-op（clamp），X 追加 → "abX"。
    const Environment env =
        Environment{}.with<Directionality>(Directionality{.direction = TextDirection::RTL, .host_set = true});
    BuildContext ctx;
    ctx.env = &env;

    TextInput rtl;
    rtl.on_focus_change(true);
    TextInputEvent seed;
    seed.text = "ab";
    rtl.on_text_input(seed);
    rtl.mount(ctx);
    rtl.layout(bounded(300.0F, 60.0F), ctx);  // 布局期缓存生效方向 = RTL

    KeyEvent right;
    right.key = static_cast<int>(KeyCode::ArrowRight);
    rtl.on_key_event(right);
    TextInputEvent ins;
    ins.text = "X";
    rtl.on_text_input(ins);
    AURORA_TEST_CHECK_EQ(rtl.value(), std::string{"aXb"});

    TextInput ltr;
    ltr.on_focus_change(true);
    ltr.on_text_input(seed);
    BuildContext const plain;
    ltr.mount(plain);
    ltr.layout(bounded(300.0F, 60.0F), plain);
    ltr.on_key_event(right);
    ltr.on_text_input(ins);
    AURORA_TEST_CHECK_EQ(ltr.value(), std::string{"abX"});
}

// Shift+方向键扩选：每次恰纳入一个字符，退格一次删掉整段选区。
// caret 是插入点而非字符下标，左扩锚点取 caret 前一个字符；曾因把 caret 本身当下标而当锚点，
// 使「文本中部」的一次 Shift+← 高亮并删除两个字符（末尾态因下标越界被 clamp 掩盖，看不出问题）。
AURORA_TEST_CASE(shift_arrow_selects_exactly_one_char_per_press) {
    auto focused_field = [](const std::string &seed) -> TextInput {
        TextInput ti;
        ti.on_focus_change(true);
        TextInputEvent e;
        e.text = seed;
        ti.on_text_input(e);
        ti.mount(BuildContext{});
        ti.layout(bounded(300.0F, 60.0F), BuildContext{});
        return ti;
    };
    auto press = [](KeyCode code, ModifierKey mods) -> KeyEvent {
        KeyEvent k;
        k.key = static_cast<int>(code);
        k.action = KeyAction::Down;
        k.modifiers = mods;
        return k;
    };

    // 末尾态：一次 Shift+← 选中最后一个字符（与修复前一致，守回归）。
    TextInput tail = focused_field("abc");
    KeyEvent one = press(KeyCode::ArrowLeft, ModifierKey::Shift);
    tail.on_key_event(one);
    AURORA_TEST_CHECK_EQ(tail.selected_text(), std::string{"c"});
    KeyEvent two = press(KeyCode::ArrowLeft, ModifierKey::Shift);
    tail.on_key_event(two);
    AURORA_TEST_CHECK_EQ(tail.selected_text(), std::string{"bc"});

    // 文本中部（caret=3，右邻 'd'）：一次 Shift+← 只应选中 'c'。
    TextInput mid = focused_field("abcd");
    KeyEvent left_mid = press(KeyCode::ArrowLeft, ModifierKey::None);
    mid.on_key_event(left_mid);  // 先退到插入点 3（非选区态）
    AURORA_TEST_CHECK_FALSE(mid.has_selection());
    KeyEvent l1 = press(KeyCode::ArrowLeft, ModifierKey::Shift);
    mid.on_key_event(l1);
    AURORA_TEST_CHECK_TRUE(mid.has_selection());
    AURORA_TEST_CHECK_EQ(mid.selected_text(), std::string{"c"});
    KeyEvent l2 = press(KeyCode::ArrowLeft, ModifierKey::Shift);
    mid.on_key_event(l2);
    AURORA_TEST_CHECK_EQ(mid.selected_text(), std::string{"bc"});

    // 退格一次删掉整段选区，光标停在删除位置。
    KeyEvent back = press(KeyCode::Backspace, ModifierKey::None);
    mid.on_key_event(back);
    AURORA_TEST_CHECK_EQ(mid.value(), std::string{"ad"});
    AURORA_TEST_CHECK_FALSE(mid.has_selection());
    TextInputEvent ins;
    ins.text = "X";
    mid.on_text_input(ins);
    AURORA_TEST_CHECK_EQ(mid.value(), std::string{"aXd"});  // caret=1

    // 右扩同样一次一个字符。
    TextInput right = focused_field("abcd");
    KeyEvent rl = press(KeyCode::ArrowLeft, ModifierKey::None);
    right.on_key_event(rl);  // caret=3
    KeyEvent r1 = press(KeyCode::ArrowRight, ModifierKey::Shift);
    right.on_key_event(r1);
    AURORA_TEST_CHECK_EQ(right.selected_text(), std::string{"d"});
}

// Home/End 在单行框上即「文本两端」（无行首/行尾之别）：非 Shift 跳光标并清选区，
// Shift 走与方向键同款的含头含尾扩选；光标本就在端点时扩选为空，不留 1 字符假选区。
// 曾经的缺陷：`on_key_event` 无 Home/End 分支 → 按键被丢弃成 no-op（TC-WIDGET-012 记录残项）。
AURORA_TEST_CASE(home_end_move_caret_and_extend_selection) {
    auto focused_field = [](const std::string &seed) -> TextInput {
        TextInput ti;
        ti.on_focus_change(true);
        TextInputEvent e;
        e.text = seed;
        ti.on_text_input(e);
        return ti;
    };
    auto press = [](KeyCode code, ModifierKey mods) -> KeyEvent {
        KeyEvent k;
        k.key = static_cast<int>(code);
        k.action = KeyAction::Down;
        k.modifiers = mods;
        return k;
    };
    auto type = [](TextInput &ti, const std::string &s) -> void {
        TextInputEvent e;
        e.text = s;
        ti.on_text_input(e);
    };

    // 非 Shift：只挪光标、清选区——落点用「插入字符的位置」反证。
    TextInput jump = focused_field("abc");  // 种子输入后 caret=3
    KeyEvent home = press(KeyCode::Home, ModifierKey::None);
    jump.on_key_event(home);
    AURORA_TEST_CHECK_FALSE(jump.has_selection());
    type(jump, "X");
    AURORA_TEST_CHECK_EQ(jump.value(), std::string{"Xabc"});  // caret=0
    KeyEvent end = press(KeyCode::End, ModifierKey::None);
    jump.on_key_event(end);
    type(jump, "!");
    AURORA_TEST_CHECK_EQ(jump.value(), std::string{"Xabc!"});  // caret=n

    // 文本中部：Shift+Home 纳入光标左侧全部（caret=2 → 字符 0..1）。
    TextInput head = focused_field("abcd");
    KeyEvent left = press(KeyCode::ArrowLeft, ModifierKey::None);
    head.on_key_event(left);
    head.on_key_event(left);  // caret=2
    KeyEvent sh_home = press(KeyCode::Home, ModifierKey::Shift);
    head.on_key_event(sh_home);
    AURORA_TEST_CHECK_TRUE(head.has_selection());
    AURORA_TEST_CHECK_EQ(head.selected_text(), std::string{"ab"});
    // 退格一次删掉整段扩选，光标停在 0
    KeyEvent back = press(KeyCode::Backspace, ModifierKey::None);
    head.on_key_event(back);
    AURORA_TEST_CHECK_EQ(head.value(), std::string{"cd"});
    AURORA_TEST_CHECK_FALSE(head.has_selection());
    type(head, "Z");
    AURORA_TEST_CHECK_EQ(head.value(), std::string{"Zcd"});  // caret=0

    // Shift+End 纳入光标右侧全部（caret=1 → 字符 1..3）。
    TextInput tail = focused_field("abcd");
    tail.on_key_event(home);  // caret=0
    KeyEvent right1 = press(KeyCode::ArrowRight, ModifierKey::None);
    tail.on_key_event(right1);  // caret=1
    KeyEvent sh_end = press(KeyCode::End, ModifierKey::Shift);
    tail.on_key_event(sh_end);
    AURORA_TEST_CHECK_EQ(tail.selected_text(), std::string{"bcd"});

    // 已在端点：扩选范围为空，不得伪造 1 字符选区。
    TextInput at_head = focused_field("abc");
    at_head.on_key_event(home);
    at_head.on_key_event(sh_home);
    AURORA_TEST_CHECK_FALSE(at_head.has_selection());
    TextInput at_tail = focused_field("abc");  // 种子输入后 caret 已在尾
    at_tail.on_key_event(sh_end);
    AURORA_TEST_CHECK_FALSE(at_tail.has_selection());

    // 空文本：两个端点重合，任何 Shift 组合都不越界取下标。
    TextInput empty;
    empty.on_focus_change(true);
    empty.on_key_event(sh_home);
    AURORA_TEST_CHECK_FALSE(empty.has_selection());
    empty.on_key_event(sh_end);
    AURORA_TEST_CHECK_FALSE(empty.has_selection());

    // UTF-8 安全：按码点计数整段选中/删除。
    TextInput utf = focused_field("中文测试");  // CJK-LITERAL: cjk-fixture - multibyte text for code-point counts
    utf.on_key_event(home);
    utf.on_key_event(sh_end);
    AURORA_TEST_CHECK_EQ(utf.selected_text(), std::string{"中文测试"});  // CJK-LITERAL: cjk-fixture - same Han text
    utf.on_key_event(back);
    AURORA_TEST_CHECK_FALSE(utf.has_selection());
    AURORA_TEST_CHECK_EQ(utf.value(), std::string{});
}

// Home/End 须经事件派发器交到焦点控件：既不能被全局快捷键（Tab/方向键/激活键）吞掉，
// 也不得触发焦点导航——否则「光标不动」的表象与真实缺陷同源（TC-WIDGET-012 残项）。
AURORA_TEST_CASE(home_end_reach_focused_widget_via_dispatcher) {
    auto field = std::make_shared<TextInput>();
    field->set_value("hello");
    FocusManager fm;
    fm.set_root(field.get());

    KeyEvent tab;
    tab.key = static_cast<int>(KeyCode::Tab);
    tab.action = KeyAction::Down;
    AURORA_TEST_CHECK_TRUE(EventDispatcher::dispatch(*field, tab, fm));
    AURORA_TEST_CHECK_TRUE(fm.focused() == field.get());

    KeyEvent end;
    end.key = static_cast<int>(KeyCode::End);
    end.action = KeyAction::Down;
    AURORA_TEST_CHECK_TRUE(EventDispatcher::dispatch(*field, end, fm));
    AURORA_TEST_CHECK_TRUE(fm.focused() == field.get());  // 焦点未被端点键挪走

    TextInputEvent ins;
    ins.text = "!";
    field->on_text_input(ins);
    AURORA_TEST_CHECK_EQ(field->value(), std::string{"hello!"});

    KeyEvent home;
    home.key = static_cast<int>(KeyCode::Home);
    home.action = KeyAction::Down;
    AURORA_TEST_CHECK_TRUE(EventDispatcher::dispatch(*field, home, fm));

    TextInputEvent pre;
    pre.text = "»";
    field->on_text_input(pre);
    AURORA_TEST_CHECK_EQ(field->value(), std::string{"»hello!"});
}

AURORA_TEST_CASE(rtl_caret_paints_at_right_edge) {
    // RTL 下逻辑 caret 0 镜像到文本右缘（caret_x = 文本全宽）——
    // 唯一光标色像素扫描：RTL 光标 x 显著大于 LTR（LTR caret 0 在左内边距处）。
    const Color magenta{255, 0, 255, 255};
    // caret 以 magenta 纯色绘制；AA/合成及不同编译器/优化级别（-O1/-O2）、不同平台字体
    // hinting 会使实际像素与精确 (255,0,255) 产生 1~数 LSB 偏差，故用宽松「类 magenta」判定
    // 而非精确相等，对齐项目既有像素测试的结构性检测约定（见 itest_font_pixel_snap）。
    auto paint_caret_min_x = [](TextInput &ti, const BuildContext &ctx) -> float {
        auto magenta_like = [](const Color &c) -> bool { return c.a > 180 && c.r > 180 && c.b > 180 && c.g < 80; };
        const Rect bounds{.origin = Point{.x = 0.0F, .y = 0.0F},
                          .size = Size{.width = ti.size().width, .height = ti.size().height}};
        Painter p;
        p.begin(static_cast<int>(ti.size().width), static_cast<int>(ti.size().height));
        ti.paint(p, bounds, ctx);
        float min_x = -1.0F;
        for (int x = 0; x < static_cast<int>(ti.size().width); ++x) {
            for (int y = 0; y < static_cast<int>(ti.size().height); ++y) {
                if (magenta_like(p.get_pixel(x, y))) {
                    min_x = (min_x < 0.0F) ? static_cast<float>(x) : std::min(min_x, static_cast<float>(x));
                }
            }
        }
        return min_x;
    };

    TextInput ltr;
    ltr.set_value("ab").set_cursor_color(magenta);
    ltr.on_focus_change(true);
    BuildContext const plain;
    ltr.mount(plain);
    ltr.layout(bounded(200.0F, 60.0F), plain);
    const float ltr_x = paint_caret_min_x(ltr, plain);

    TextInput rtl;
    rtl.set_value("ab").set_cursor_color(magenta).set_direction(TextDirection::RTL);
    rtl.on_focus_change(true);
    BuildContext const plain2;
    rtl.mount(plain2);
    rtl.layout(bounded(200.0F, 60.0F), plain2);
    const float rtl_x = paint_caret_min_x(rtl, plain2);

    // 两个方向的光标都必须确实被绘制出来。
    AURORA_TEST_REQUIRE_TRUE(ltr_x >= 0.0F);
    AURORA_TEST_REQUIRE_TRUE(rtl_x >= 0.0F);

    // 结构性断言（对齐项目跨平台稳健约定）：控件宽 200，以中线 x=100 分界。
    // LTR 逻辑首字符 caret 落在左半区；RTL 镜像到文本右缘 → 落点在右半区。
    // 用「右缘相对左缘」的相对关系而非绝对像素，吸收字体度量/优化级别导致的若干 px 抖动。
    AURORA_TEST_CHECK_TRUE(ltr_x < 100.0F);
    AURORA_TEST_CHECK_TRUE(rtl_x > 100.0F);
    AURORA_TEST_CHECK_TRUE(rtl_x > ltr_x + 40.0F);
}

AURORA_TEST_CASE(narrow_box_clips_content_and_scrolls_caret_into_view) {
    // 窄盒 + 长文本：内容（正文/光标）裁进自身盒（盒外零墨迹）、光标恒在盒内，
    // End / Home 各一次即把水平视口带回文本两端（真机走查缺口的结构化回归）。
    const Color magenta{255, 0, 255, 255};
    const std::string long_text = "abcdefghijklmnopqrstuvwxyz0123456789";
    auto magenta_like = [](const Color &c) -> bool { return c.a > 180 && c.r > 180 && c.b > 180 && c.g < 80; };
    auto press_key = [](KeyCode code) -> KeyEvent {
        KeyEvent k;
        k.key = static_cast<int>(code);
        k.action = KeyAction::Down;
        return k;
    };

    TextInput ti;
    ti.set_value(long_text).set_cursor_color(magenta).set_padding(
        EdgeInsets{.left = 4.0F, .top = 4.0F, .right = 4.0F, .bottom = 4.0F});
    ti.on_focus_change(true);
    BuildContext ctx;
    ti.mount(ctx);
    ti.layout(bounded(80.0F, 40.0F), ctx);
    const float box_w = ti.size().width;
    AURORA_TEST_REQUIRE_TRUE(render::FontEngine::measure_width(long_text, Font{.size_pt = 14.0F}) > box_w * 2.0F);

    // 绘制到比控件更宽的画布：若内容未裁进盒，溢出墨迹会落在 [box_w, surface_w) 内。
    auto paint_and_scan = [&]() -> std::pair<float, float> {
        const float box_h = ti.size().height;
        const int surface_w = static_cast<int>(box_w) + 40;
        Painter p;
        p.begin(surface_w, static_cast<int>(box_h));
        const Rect bounds{.origin = Point{.x = 0.0F, .y = 0.0F}, .size = Size{.width = box_w, .height = box_h}};
        ti.paint(p, bounds, ctx);
        float min_x = -1.0F;
        float max_x = -1.0F;
        bool outside_ink = false;
        for (int x = 0; x < surface_w; ++x) {
            for (int y = 0; y < static_cast<int>(box_h); ++y) {
                const Color c = p.get_pixel(x, y);
                if (x >= static_cast<int>(box_w) + 1 && c.a != 0) {
                    outside_ink = true;  // 盒外任何墨迹都不允许
                }
                if (magenta_like(c)) {
                    min_x = (min_x < 0.0F) ? static_cast<float>(x) : std::min(min_x, static_cast<float>(x));
                    max_x = std::max(max_x, static_cast<float>(x));
                }
            }
        }
        AURORA_TEST_CHECK_FALSE(outside_ink);
        return {min_x, max_x};
    };

    // End：视口推到文本尾，光标贴在右内边距内侧且仍在盒内。
    KeyEvent end_key = press_key(KeyCode::End);
    ti.on_key_event(end_key);
    const auto [tail_min, tail_max] = paint_and_scan();
    AURORA_TEST_REQUIRE_TRUE(tail_min >= 0.0F);
    AURORA_TEST_CHECK_TRUE(tail_max < box_w);
    AURORA_TEST_CHECK_TRUE(tail_max > box_w - 24.0F);

    // Home：视口回卷到文本头，光标回到左内边距。
    KeyEvent home_key = press_key(KeyCode::Home);
    ti.on_key_event(home_key);
    const auto [head_min, head_max] = paint_and_scan();
    AURORA_TEST_REQUIRE_TRUE(head_min >= 0.0F);
    AURORA_TEST_CHECK_TRUE(head_max < 10.0F);
}

AURORA_TEST_CASE(narrow_box_pointer_hit_maps_through_horizontal_viewport) {
    // 视口已滚到文本尾后，点右缘必须落在「当前可见文本空间」而不是未扣视口的旧坐标：
    // 命中偏移错位时，同一次点击会落到视口外很远的前文位置（表象是「点右缘插字插到中间」）。
    const std::string long_text = "abcdefghijklmnopqrstuvwxyz0123456789";
    TextInput ti;
    ti.set_value(long_text).set_padding(EdgeInsets{.left = 4.0F, .top = 4.0F, .right = 4.0F, .bottom = 4.0F});
    ti.on_focus_change(true);
    BuildContext const ctx;
    ti.mount(ctx);
    ti.layout(bounded(80.0F, 40.0F), ctx);

    KeyEvent end;
    end.key = static_cast<int>(KeyCode::End);
    end.action = KeyAction::Down;
    ti.on_key_event(end);

    MouseEvent click;
    click.local_position = Point{.x = ti.size().width - 6.0F, .y = 10.0F};
    click.action = MouseAction::Press;
    ti.on_pointer_event(click);

    TextInputEvent ins;
    ins.text = "!";
    ti.on_text_input(ins);
    AURORA_TEST_CHECK_EQ(ti.value(), long_text + "!");
}

AURORA_TEST_CASE(direction_prop_serialization_roundtrip) {
    // 显式方向落盘；未设置不输出（保留「继承环境」语义）。
    TextInput rtl;
    rtl.set_direction(TextDirection::RTL);
    Json props = Json::object();
    rtl.serialize_props(props);
    AURORA_TEST_CHECK_EQ(require_field<std::string>(props, "direction"), "RTL");

    TextInputProbe dst;
    dst.deserialize_props(props);
    AURORA_TEST_CHECK_TRUE(dst.present(TextInput::direction_row()));  // 表态位：继承语义看它，不看取值
    AURORA_TEST_CHECK_TRUE(dst.direction() == TextDirection::RTL);

    Json defaults = Json::object();
    TextInput const def;
    def.serialize_props(defaults);
    AURORA_TEST_CHECK_FALSE(defaults.contains("direction"));  // 未设置不落盘
}

// ============================================================================
// 尾巴：TextInput 对 bidi 格式控制符的输入侧支持
// ----------------------------------------------------------------------------
// UBA 解析侧早已支持控制符（uba_levels 走 X1–X9 / uba_visual_order 走 L2），本组锁定
// 「输入侧」：控制符原样落字、参与逻辑 caret（不剥离）、序列化往返保留原始字节、且插入后
// 可见文本宽度不变。渲染侧的零宽零墨迹保证由 utest_bidi 的
// bidi_format_control_zero_width_and_ink_font_independent 覆盖。
// ============================================================================
AURORA_TEST_CASE(bidi_control_chars_preserved_verbatim_in_value) {
    // 输入 "a" + RLI + "b" + PDI + "c"（分三次 on_text_input）：控制符必须逐字节原样存下，
    // value 含 U+2067 / U+2069，且 UTF-8 字节长度 == 1+3+1+3+1 = 9。跨多次输入也保持。
    TextInput ti;
    ti.on_focus_change(true);
    TextInputEvent e1;
    e1.text = "a";
    ti.on_text_input(e1);
    TextInputEvent e2;
    e2.text = std::string{"\u2067"} + "b" + "\u2069";  // RLI … PDI 包 b
    ti.on_text_input(e2);
    TextInputEvent e3;
    e3.text = "c";
    ti.on_text_input(e3);

    AURORA_TEST_CHECK(ti.value().find("\u2067") != std::string::npos);  // 含 RLI
    AURORA_TEST_CHECK(ti.value().find("\u2069") != std::string::npos);  // 含 PDI
    AURORA_TEST_CHECK_EQ(ti.value(), std::string{"a"} + "\u2067" + "b" + "\u2069" + "c");
    AURORA_TEST_CHECK_EQ(ti.value().size(), static_cast<std::size_t>(9));  // a/RLI/b/PDI/c 的 UTF-8 字节数
}

AURORA_TEST_CASE(bidi_control_chars_roundtrip_serialization) {
    // 含控制符的 value 经 serialize_props / deserialize_props 往返后字节不变。
    // 注意：direction 仅承载 RTL/LTR，与控制符正交；此处只验「值串不被改写」。
    TextInput ti;
    ti.set_value(std::string{"a"} + "\u202B" + "bc" + "\u202C");  // RLE … PDF 包 bc

    const std::string before = ti.value();
    Json props = Json::object();
    ti.serialize_props(props);
    TextInput dst;
    dst.deserialize_props(props);
    AURORA_TEST_CHECK_EQ(dst.value(), before);  // 往返保留控制符字节
}

AURORA_TEST_CASE(bidi_control_chars_do_not_shift_visible_width) {
    // 在可见字母间穿插控制符后，可见文本（"abc"）的宽度必须不变——控制符零宽不可见。
    // 用默认捆绑字体（TextInput 实际所用），不依赖外部 TTF，故不 SKIP。
    // 此处用 LRM（类 L、零宽、不改变层级）穿插，避免相邻字母被翻成 RTL 影响视觉序对照；
    // 各控制符「零宽零墨迹」的更强保证由 utest_bidi 的
    // bidi_format_control_zero_width_and_ink_font_independent 覆盖。
    using aurora::render::FontEngine;
    const Font f{.size_pt = 24.0F};
    const std::string plain = "abc";
    const std::string with_ctrl = std::string{"a"} + "\u200E" + "b" + "\u200E" + "c";

    const float w_plain = FontEngine::measure_width(plain, f);
    const float w_ctrl = FontEngine::measure_width(with_ctrl, f);
    AURORA_TEST_REQUIRE(w_plain > 0.0F);
    AURORA_TEST_CHECK_NEAR(w_plain, w_ctrl, 0.01F);  // 控制符不增加可见宽度

    // 可见字母在两种串中的逻辑下标映射：plain[i] ↔ with_ctrl[i + 其前控制符数]
    //   a: 0↔0   b: 1↔2   c: 2↔4   末尾: 3↔5（控制符零宽，不挤占相邻可见字符位置）。
    const std::pair<std::size_t, std::size_t> pairs[] = {{0U, 0U}, {1U, 2U}, {2U, 4U}, {3U, 5U}};
    for (const auto &[pi, ci] : pairs) {
        AURORA_TEST_CHECK_NEAR(FontEngine::caret_x(plain, pi, f), FontEngine::caret_x(with_ctrl, ci, f), 0.01F);
    }
}

AURORA_TEST_CASE(cut_keeps_text_when_clipboard_write_fails) {
#ifdef AURORA_PLATFORM_WINDOWS
    // 回归：Ctrl+X 的「删选区」必须以「复制成功」为前提。剪切 = 复制 + 删除，复制没成却照删，
    // 用户既没把内容交出去又丢了原文，是净损失；改签名前这条路径静默返回，无从设防。
    // 这里用「非法 UTF-8 在 EmptyClipboard 之前就被 MB_ERR_INVALID_CHARS 拒掉」做确定性失败入路，
    // 故本用例全程不会改动真实系统剪贴板的内容（也不必装 memory 后端——装了反而永不失败）。
    (void)clipboard_memory::remove();

    const std::string junk{"keep\xF0\x28\x8C\x28me"};
    auto field = std::make_shared<TextInput>();
    field->set_value(junk);

    FocusManager fm;
    fm.set_root(field.get());
    KeyEvent tab;
    tab.action = KeyAction::Down;
    tab.key = static_cast<int>(KeyCode::Tab);
    AURORA_TEST_REQUIRE_TRUE(EventDispatcher::dispatch(*field, tab, fm));

    (void)Diagnostics::take();  // 排空他人在途诊断，下面的断言只看本用例产出

    KeyEvent select_all;
    select_all.action = KeyAction::Down;
    select_all.key = static_cast<int>(KeyCode::A);
    select_all.modifiers = ModifierKey::Control;
    AURORA_TEST_REQUIRE_TRUE(EventDispatcher::dispatch(*field, select_all, fm));
    AURORA_TEST_REQUIRE_MSG(field->has_selection(), "selection established (sanity)");

    KeyEvent cut;
    cut.action = KeyAction::Down;
    cut.key = static_cast<int>(KeyCode::X);
    cut.modifiers = ModifierKey::Control;
    AURORA_TEST_REQUIRE_TRUE(EventDispatcher::dispatch(*field, cut, fm));

    AURORA_TEST_CHECK_EQ(field->value(), junk);  // 原文一字未丢
    AURORA_TEST_CHECK(field->has_selection());  // 选区留在原地等用户重试

    const auto diags = Diagnostics::take();
    const bool traced = std::ranges::any_of(diags, [](const Diagnostic &d) {
        return d.code() == "clipboard-write-failed" && d.where() == "TextInput::on_key_event";
    });
    AURORA_TEST_CHECK_MSG(traced, "failed cut surfaced as a machine-readable diagnostic");
#else
    AURORA_TEST_SKIP(
        "the deterministic clipboard-write failure (invalid UTF-8 rejected before OpenClipboard) is Windows-specific; "
        "xsel/xclip/pbcopy accept arbitrary bytes, so this path cannot fail deterministically elsewhere");
#endif
}

AURORA_TEST_CASE(accessibility_selection_and_replace_hooks) {
    // 读屏钩子族：码点 ⇄ 字节换算（多字节文本走两条独立路径）。
    TextInput ti;
    ti.on_focus_change(true);
    TextInputEvent seed;
    seed.text = "héllo";  // é 占 2 字节：h(0) é(1..2) l(3) l(4) o(5)
    ti.on_text_input(seed);
    AURORA_TEST_CHECK_EQ(std::string{ti.accessibility_text()}, std::string{"héllo"});

    // 无选区：两端重合于光标（字节位置）。
    const auto no_sel = aurora::testing::require_value(ti.accessibility_selection());
    AURORA_TEST_CHECK_EQ(no_sel.start, no_sel.end);

    // 读屏设置选区（码点区间 [1,4)）→ 字节半开区间 [1,4)。
    ti.accessibility_set_selection(1, 4);
    const auto sel = aurora::testing::require_value(ti.accessibility_selection());
    AURORA_TEST_CHECK_EQ(sel.start, 1U);
    AURORA_TEST_CHECK_EQ(sel.end, 4U);
    AURORA_TEST_CHECK_EQ(ti.selected_text(), std::string{"él"});

    // 单点选区（start==end）：退化为光标位置，两端重合。
    ti.accessibility_set_selection(2, 2);
    const auto caret_sel = aurora::testing::require_value(ti.accessibility_selection());
    AURORA_TEST_CHECK_EQ(caret_sel.start, caret_sel.end);
    AURORA_TEST_CHECK_FALSE(ti.has_selection());

    // 越界钳制：字节索引截断到文本长度。
    ti.accessibility_set_selection(0, 9999);
    AURORA_TEST_CHECK_TRUE(ti.has_selection());

    // 读屏替换文本：[1,3) 字节区间（即 é）→ "X"。
    ti.accessibility_replace_text(1, 3, "X");
    AURORA_TEST_CHECK_EQ(ti.value(), std::string{"hXllo"});

    // 只读 / 禁用：替换不生效。
    TextInput ro;
    ro.set_value("keep").set_read_only(true);
    ro.accessibility_replace_text(0, 4, "nope");
    AURORA_TEST_CHECK_EQ(ro.value(), std::string{"keep"});
    TextInput dis;
    dis.set_value("keep").set_enabled(false);
    dis.accessibility_replace_text(0, 4, "nope");
    AURORA_TEST_CHECK_EQ(dis.value(), std::string{"keep"});
}

AURORA_TEST_CASE(select_all_backspace_and_forward_delete_keys) {
    auto press = [](KeyCode code, ModifierKey mods) -> KeyEvent {
        KeyEvent k;
        k.key = static_cast<int>(code);
        k.action = KeyAction::Down;
        k.modifiers = mods;
        return k;
    };

    // Ctrl+A 全选 → Backspace 删除整个选区。
    TextInput ti;
    ti.on_focus_change(true);
    TextInputEvent seed;
    seed.text = "abcd";
    ti.on_text_input(seed);
    auto ctrl_a = press(KeyCode::A, ModifierKey::Control);
    ti.on_key_event(ctrl_a);
    AURORA_TEST_CHECK_TRUE(ti.has_selection());
    AURORA_TEST_CHECK_EQ(ti.selected_text(), std::string{"abcd"});
    auto bksp = press(KeyCode::Backspace, ModifierKey::None);
    ti.on_key_event(bksp);
    AURORA_TEST_CHECK_EQ(ti.value(), std::string{""});

    // 无选区 Backspace：删除光标前一个字符（delete_before_caret 的 UTF-8 尾字节回退）。
    TextInput utf8_field;
    utf8_field.on_focus_change(true);
    TextInputEvent cjk;
    cjk.text = "a你b";  // CJK-LITERAL: cjk-fixture - multi-byte UTF-8 caret deletion fixture
    utf8_field.on_text_input(cjk);
    auto b1 = press(KeyCode::Backspace, ModifierKey::None);
    utf8_field.on_key_event(b1);
    AURORA_TEST_CHECK_EQ(utf8_field.value(), std::string{"a你"});  // CJK-LITERAL: cjk-fixture - 末字符整码点删除
    // 光标在开头：Backspace no-op。
    auto al1 = press(KeyCode::ArrowLeft, ModifierKey::None);
    utf8_field.on_key_event(al1);
    auto al2 = press(KeyCode::ArrowLeft, ModifierKey::None);
    utf8_field.on_key_event(al2);
    auto b2 = press(KeyCode::Backspace, ModifierKey::None);
    utf8_field.on_key_event(b2);
    AURORA_TEST_CHECK_EQ(utf8_field.value(), std::string{"a你"});  // CJK-LITERAL: cjk-fixture - 光标在开头退格无变化

    // 前向 Delete 键：单行框仅支持退格，Delete 未被消费、文本保持不变。
    TextInput fwd;
    fwd.on_focus_change(true);
    TextInputEvent xyz;
    xyz.text = "xyz";
    fwd.on_text_input(xyz);
    auto home_k = press(KeyCode::Home, ModifierKey::None);
    fwd.on_key_event(home_k);
    AURORA_TEST_CHECK_TRUE(home_k.is_handled);
    auto del_k = press(KeyCode::Delete, ModifierKey::None);
    fwd.on_key_event(del_k);
    AURORA_TEST_CHECK_FALSE(del_k.is_handled);
    AURORA_TEST_CHECK_EQ(fwd.value(), std::string{"xyz"});
}

AURORA_TEST_CASE(pointer_press_drag_release_selection) {
    TextInput ti;
    ti.on_focus_change(true);
    TextInputEvent seed;
    seed.text = "abcdef";
    ti.on_text_input(seed);
    ti.mount(BuildContext{});
    ti.layout(bounded(300.0F, 60.0F), BuildContext{});

    // 按下定位光标 + 拖拽扩选 + 抬起结束。
    MouseEvent press_e;
    press_e.action = MouseAction::Press;
    press_e.local_position = Point{.x = 10.0F, .y = 30.0F};
    ti.on_pointer_event(press_e);
    AURORA_TEST_CHECK_TRUE(press_e.is_handled);

    MouseEvent drag;
    drag.action = MouseAction::Move;
    drag.local_position = Point{.x = 60.0F, .y = 30.0F};
    ti.on_pointer_event(drag);
    AURORA_TEST_CHECK_TRUE(drag.is_handled);
    AURORA_TEST_CHECK_TRUE(ti.has_selection());  // 拖拽形成选区（含头含尾）

    MouseEvent up;
    up.action = MouseAction::Release;
    up.local_position = Point{.x = 60.0F, .y = 30.0F};
    ti.on_pointer_event(up);
    AURORA_TEST_CHECK_TRUE(up.is_handled);

    // 禁用态：指针交互直接放行（不消费、不选中）。
    TextInput disabled;
    disabled.set_enabled(false);
    disabled.mount(BuildContext{});
    disabled.layout(bounded(300.0F, 60.0F), BuildContext{});
    MouseEvent ignored;
    ignored.action = MouseAction::Press;
    ignored.local_position = Point{.x = 10.0F, .y = 30.0F};
    disabled.on_pointer_event(ignored);
    AURORA_TEST_CHECK_FALSE(ignored.is_handled);
}

AURORA_TEST_CASE(paint_obscured_selection_preedit_and_border) {
    // 掩码态：逐码点圆点绘制。
    TextInput pw;
    pw.on_focus_change(true);
    pw.set_obscure_text(true);
    pw.set_border_width(2.0F);
    TextInputEvent seed;
    seed.text = "secret";
    pw.on_text_input(seed);
    pw.mount(BuildContext{});
    pw.layout(bounded(300.0F, 60.0F), BuildContext{});
    {
        Painter p;
        p.begin(300, 60);
        pw.paint(p, Rect{.origin = Point{.x = 0.0F, .y = 0.0F}, .size = pw.size()}, BuildContext{});
    }

    // 全选高亮绘制（掩码串与实绘同源）。
    KeyEvent select_all;
    select_all.key = static_cast<int>(KeyCode::A);
    select_all.action = KeyAction::Down;
    select_all.modifiers = ModifierKey::Control;
    pw.on_key_event(select_all);
    {
        Painter p;
        p.begin(300, 60);
        pw.paint(p, Rect{.origin = Point{.x = 0.0F, .y = 0.0F}, .size = pw.size()}, BuildContext{});
    }

    // 组合态：preedit 下划线/选区高亮绘制 + 选区端点倒置退化 + 组合光标盒。
    TextInput comp;
    comp.on_focus_change(true);
    comp.mount(BuildContext{});
    comp.layout(bounded(300.0F, 60.0F), BuildContext{});
    TextCompositionEvent pre;
    pre.preedit = "zhong";
    pre.cursor_index = 5;
    pre.sel_start = 5;
    pre.sel_end = 1;  // 端点倒置 → 退化为单点选区
    comp.on_text_composition(pre);
    AURORA_TEST_CHECK_TRUE(comp.is_composing());
    {
        Painter p;
        p.begin(300, 60);
        comp.paint(p, Rect{.origin = Point{.x = 0.0F, .y = 0.0F}, .size = comp.size()}, BuildContext{});
    }
    const Rect cb = comp.composition_caret_bounds();
    AURORA_TEST_CHECK_GT(cb.size.height, 0.0F);
}

// ---- `value` 可写来源行：库内第一枚双向绑定 ----

AURORA_TEST_CASE(typed_edits_write_through_the_bound_value_source) {
    State<std::string> const model{std::string{}};
    TextInput field{TextInputProps().set_value(model)};
    int rounds = 0;
    std::string seen;
    const auto sub = model.subscribe([&rounds, &seen](const std::string &v) -> void {
        ++rounds;
        seen = v;
    });
    AURORA_TEST_CHECK_EQ(rounds, 1);  // 订阅即交付首值
    AURORA_TEST_CHECK_TRUE(seen.empty());

    field.on_focus_change(true);
    TextInputEvent typed;
    typed.text = "abc";
    field.on_text_input(typed);
    AURORA_TEST_CHECK_EQ(field.value(), std::string{"abc"});
    AURORA_TEST_CHECK_EQ(model.get(), std::string{"abc"});  // 键入落进当前来源的现值（不换源、不重绑）
    AURORA_TEST_CHECK_EQ(seen, std::string{"abc"});  // 同一只句柄上的外部订阅照常收到这一轮
    AURORA_TEST_CHECK_EQ(rounds, 2);

    // 反方向：外部写同一只句柄 ⇒ 控件读到新值（二者共用同一来源，不是各自的副本）。
    model.set(std::string{"xyz"});
    AURORA_TEST_CHECK_EQ(field.value(), std::string{"xyz"});
    AURORA_TEST_CHECK_EQ(rounds, 3);

    // 同值写短路：必填可写来源行按 `==` 去重 ⇒ 既不标脏也不发轮次（字面量与串两条通道同口径）。
    field.set_value("xyz");
    AURORA_TEST_CHECK_EQ(rounds, 3);
    field.set_value(std::string{"xyz"});
    AURORA_TEST_CHECK_EQ(rounds, 3);
}

AURORA_TEST_CASE(set_value_handle_is_the_only_way_to_swap_the_value_source) {
    State<std::string> const first{std::string{}};
    State<std::string> const second{std::string{}};
    TextInput field{TextInputProps().set_value(first)};
    field.on_focus_change(true);

    field.set_value(second);  // 换源：句柄重载是唯一通道，值写件永远落在当前源上
    AURORA_TEST_CHECK_TRUE(field.value().empty());

    TextInputEvent typed;
    typed.text = "k";
    field.on_text_input(typed);
    AURORA_TEST_CHECK_EQ(second.get(), std::string{"k"});  // 编辑落进换入的那只来源
    AURORA_TEST_CHECK_TRUE(first.get().empty());  // 旧源不再被写

    first.set(std::string{"gone"});
    AURORA_TEST_CHECK_EQ(field.value(), std::string{"k"});  // 旧源的后续变化也不再驱动控件
}

AURORA_TEST_CASE(deserialize_writes_through_the_bound_value_source) {
    TextInput src;
    src.set_value("from_json");
    Json props = Json::object();
    src.serialize_props(props);
    AURORA_TEST_CHECK_TRUE(props.contains("value"));  // 必填行恒落盘（与「等于回落就省略」的可空行不同）

    State<std::string> const model{std::string{"old"}};
    int rounds = 0;
    const auto sub = model.subscribe([&rounds](const std::string &) -> void { ++rounds; });
    AURORA_TEST_CHECK_EQ(rounds, 1);

    TextInput field{TextInputProps().set_value(model)};
    field.deserialize_props(props);
    AURORA_TEST_CHECK_EQ(field.value(), std::string{"from_json"});
    AURORA_TEST_CHECK_EQ(model.get(), std::string{"from_json"});  // 写穿当前源，绑定与订阅都没断
    AURORA_TEST_CHECK_EQ(rounds, 2);
}

// ---- 回落三档：主题令牌随肤而动，显式表态才脱离主题 ----

AURORA_TEST_CASE(color_and_border_rows_fall_back_to_theme_tokens_when_unset) {
    const BuildContext bare;  // 无注入：inherit_theme 回落 light（与 OS 未表态同口径）
    TextInput const ti;
    AURORA_TEST_CHECK_TRUE(ti.cursor_color(bare) == Theme::light().roles.on_surface);
    AURORA_TEST_CHECK_TRUE(ti.text_color(bare) == Theme::light().roles.on_surface);
    AURORA_TEST_CHECK_TRUE(ti.placeholder_color(bare) == Theme::light().roles.on_surface_variant);
    AURORA_TEST_CHECK_TRUE(ti.background(bare) == Theme::light().roles.surface_container);
    AURORA_TEST_CHECK_TRUE(ti.focused_background(bare) == Theme::light().roles.surface_bright);
    AURORA_TEST_CHECK_TRUE(ti.border_color(bare) == Theme::light().roles.outline);
    AURORA_TEST_CHECK_TRUE(ti.focused_border_color(bare) == Theme::light().roles.primary);
    AURORA_TEST_CHECK_NEAR(ti.border_width(bare), Theme::light().controls.border_thickness, 1e-4F);
    // 派生档：主色的 alpha=90 半透明高亮（与迁移前那枚字面量同透明度档、同「随主色」语义）。
    AURORA_TEST_CHECK_TRUE(ti.selection_color(bare) == Theme::light().roles.primary.with_alpha(90));

    const auto [env, dark] = themed_ctx(Theme::dark());
    AURORA_TEST_CHECK_TRUE(ti.cursor_color(dark) == Theme::dark().roles.on_surface);
    AURORA_TEST_CHECK_TRUE(ti.text_color(dark) == Theme::dark().roles.on_surface);
    AURORA_TEST_CHECK_TRUE(ti.placeholder_color(dark) == Theme::dark().roles.on_surface_variant);
    AURORA_TEST_CHECK_TRUE(ti.background(dark) == Theme::dark().roles.surface_container);
    AURORA_TEST_CHECK_TRUE(ti.focused_background(dark) == Theme::dark().roles.surface_bright);
    AURORA_TEST_CHECK_TRUE(ti.border_color(dark) == Theme::dark().roles.outline);
    AURORA_TEST_CHECK_TRUE(ti.focused_border_color(dark) == Theme::dark().roles.primary);
    AURORA_TEST_CHECK_TRUE(ti.selection_color(dark) == Theme::dark().roles.primary.with_alpha(90));
}

AURORA_TEST_CASE(explicit_declaration_stops_theme_follow_and_clear_restores_it) {
    const auto [env, dark] = themed_ctx(Theme::dark());
    TextInputProbe ti;
    ti.set_text_color(Color{0xE0, 0x1B, 0x24}).set_border_width(3.0F);
    AURORA_TEST_CHECK_TRUE(ti.text_color(dark) == Color{0xE0, 0x1B, 0x24});  // 表态即脱离主题
    AURORA_TEST_CHECK_NEAR(ti.border_width(dark), 3.0F, 1e-4F);

    Json props = Json::object();
    ti.serialize_props(props);
    AURORA_TEST_CHECK_TRUE(props.contains("text_color"));  // 显式值落盘，重建时不再退回主题
    AURORA_TEST_CHECK_TRUE(props.contains("border_width"));

    ti.clear(TextInput::text_color_row());
    ti.clear(TextInput::border_width_row());
    AURORA_TEST_CHECK_FALSE(ti.present(TextInput::text_color_row()));  // 撤的是表态位
    AURORA_TEST_CHECK_TRUE(ti.text_color(dark) == Theme::dark().roles.on_surface);
    AURORA_TEST_CHECK_NEAR(ti.border_width(dark), Theme::dark().controls.border_thickness, 1e-4F);

    // 未表态 ⇒ 生效值随作用域换肤：同一控件在两档主题下解出各自的令牌。
    const auto [env_l, light] = themed_ctx(Theme::light());
    AURORA_TEST_CHECK_TRUE(ti.text_color(light) == Theme::light().roles.on_surface);
}

// `font_size` 是派生档而非常量基线：未表态随作用域主题的字阶正文档，表态后不再跟随，撤表态即回随
// 主题；主题把正文档写成非正数时不退化成零高度可编辑区。
AURORA_TEST_CASE(font_size_follows_type_scale_when_unset) {
    Theme tuned;
    tuned.type_scale.body_medium.size_pt = 22.5F;
    const auto [env, ctx] = themed_ctx(tuned);
    (void)env;

    // ① 表行回落点（公共读件在 Props 上）：无作用域取进程级 light 档，注入后跟字阶。
    AURORA_TEST_CHECK_NEAR(TextInputProps{}.font_size(BuildContext{}), 14.0F, 1e-4F);
    AURORA_TEST_CHECK_NEAR(TextInputProps{}.font_size(ctx), 22.5F, 1e-4F);

    // ② 表态即脱离主题；撤表态（`clear` 是公共面上唯一的撤法）回到随主题。
    TextInputProps stated;
    stated.set_font_size(11.0F);
    AURORA_TEST_CHECK_NEAR(stated.font_size(ctx), 11.0F, 1e-4F);
    stated.clear(TextInputProps::font_size_row());
    AURORA_TEST_CHECK_NEAR(stated.font_size(ctx), 22.5F, 1e-4F);

    // ③ 回落点确实进了度量路径：字号只驱动**宽度**（无约束宽度取文本度量），盒高改随
    //    `controls.control_height` 令牌（随动断言见 `box_height_follows_theme_token`）——两实例各排
    //    一次，同实例连排会命中布局缓存、整段跳过 `on_layout`。
    TextInput tuned_box;
    tuned_box.set_value("MMMMMMMM");
    TextInput bare_box;
    bare_box.set_value("MMMMMMMM");
    LayoutEngine::layout(tuned_box, bounded(300.0F, 300.0F), ctx);
    LayoutEngine::layout(bare_box, bounded(300.0F, 300.0F));
    AURORA_TEST_CHECK_NEAR(tuned_box.size().height, bare_box.size().height, 1e-4F);
    Constraints unbounded{.min = Size{.width = 0.0F, .height = 0.0F},
                          .max = Size{.width = Size::infinity().width, .height = 300.0F}};
    LayoutEngine::layout(tuned_box, unbounded, ctx);
    LayoutEngine::layout(bare_box, unbounded);
    AURORA_TEST_CHECK_GT(tuned_box.size().width, bare_box.size().width);

    // ④ 主题被写成 0pt：兜底取 `TypeScale{}` 的声明值，不退化成零高度文本。
    Theme degenerate;
    degenerate.type_scale.body_medium.size_pt = 0.0F;
    const auto [env_d, ctx_d] = themed_ctx(degenerate);
    (void)env_d;
    AURORA_TEST_CHECK_NEAR(TextInputProps{}.font_size(ctx_d), 14.0F, 1e-4F);
}

// 主修饰键（macOS 的 ⌘ / 其余平台的 Ctrl）驱动同一条编辑判定。本条钉「本平台那枚位」真能全选与
// 复制，并把「另一枚物理位」的判定档按平台分别证到：macOS 上物理 Ctrl 与 ⌘ 同解，非 macOS 上 Meta
// 是独立的一位、不认领编辑键。剪贴板走进程内 memory 后端，故全程不碰真实系统剪贴板。
AURORA_TEST_CASE(primary_modifier_drives_select_all_and_copy) {
    AURORA_TEST_REQUIRE_TRUE(clipboard_memory::install());
    auto press = [](KeyCode code, ModifierKey mods) -> KeyEvent {
        KeyEvent k;
        k.key = static_cast<int>(code);
        k.action = KeyAction::Down;
        k.modifiers = mods;
        return k;
    };

    TextInput ti;
    ti.on_focus_change(true);
    TextInputEvent seed;
    seed.text = "abcd";
    ti.on_text_input(seed);

    // 全选：主修饰键 + A。
    KeyEvent all = press(KeyCode::A, platform_primary_bit());
    ti.on_key_event(all);
    AURORA_TEST_CHECK_TRUE(all.is_handled);
    AURORA_TEST_CHECK_TRUE(ti.has_selection());
    AURORA_TEST_CHECK_EQ(ti.selected_text(), std::string{"abcd"});

    // 复制：同一枚主修饰键 + C 把选区交给剪贴板（读回逐字比对）。
    KeyEvent copy = press(KeyCode::C, platform_primary_bit());
    ti.on_key_event(copy);
    AURORA_TEST_CHECK_TRUE(copy.is_handled);
    AURORA_TEST_CHECK_EQ(Clipboard::get_text().value(), std::string{"abcd"});

    // 另一枚物理位的判定档（新控件，免得上一条的选区把「没反应」伪装成「有反应」）。
    TextInput other;
    other.on_focus_change(true);
    TextInputEvent other_seed;
    other_seed.text = "abcd";
    other.on_text_input(other_seed);
#ifdef AURORA_PLATFORM_MACOS
    KeyEvent ctrl_all = press(KeyCode::A, ModifierKey::Control);
    other.on_key_event(ctrl_all);
    AURORA_TEST_CHECK_TRUE(ctrl_all.is_handled);
    AURORA_TEST_CHECK_TRUE(other.has_selection());
#else
    KeyEvent meta_all = press(KeyCode::A, ModifierKey::Meta);
    other.on_key_event(meta_all);
    AURORA_TEST_CHECK_FALSE(meta_all.is_handled);
    AURORA_TEST_CHECK_FALSE(other.has_selection());
#endif

    (void)clipboard_memory::remove();
}

// ---- 撤销 / 重做 ----

AURORA_TEST_CASE(typing_run_merges_into_one_undo_step) {
    // 逐字符键入并入同一条撤销：一次 Ctrl+Z 应退掉整串输入，而不是退一个字符。
    TextInput ti;
    ti.on_focus_change(true);
    for (const char *ch : {"a", "b", "c"}) {
        TextInputEvent e;
        e.text = ch;
        ti.on_text_input(e);
    }
    AURORA_TEST_CHECK_EQ(ti.value(), std::string{"abc"});
    AURORA_TEST_CHECK_EQ(ti.undo_stack().count(), std::size_t{1});

    KeyEvent undo_key;
    undo_key.key = static_cast<int>(KeyCode::Z);
    undo_key.modifiers = platform_primary_bit();
    undo_key.action = KeyAction::Down;
    ti.on_key_event(undo_key);
    AURORA_TEST_CHECK_TRUE(undo_key.is_handled);
    AURORA_TEST_CHECK_EQ(ti.value(), std::string{});
    AURORA_TEST_CHECK_FALSE(ti.undo_stack().can_undo());

    KeyEvent redo_key;
    redo_key.key = static_cast<int>(KeyCode::Y);
    redo_key.modifiers = platform_primary_bit();
    redo_key.action = KeyAction::Down;
    ti.on_key_event(redo_key);
    AURORA_TEST_CHECK_TRUE(redo_key.is_handled);
    AURORA_TEST_CHECK_EQ(ti.value(), std::string{"abc"});
}

AURORA_TEST_CASE(multi_char_insert_is_its_own_undo_step) {
    // 一次多字符插入（粘贴 / IME 上屏）自成一条，不与后续键入合并。
    TextInput ti;
    ti.on_focus_change(true);
    TextInputEvent paste;
    paste.text = "ab";
    ti.on_text_input(paste);
    TextInputEvent typed;
    typed.text = "c";
    ti.on_text_input(typed);
    AURORA_TEST_CHECK_EQ(ti.value(), std::string{"abc"});
    AURORA_TEST_CHECK_EQ(ti.undo_stack().count(), std::size_t{2});

    KeyEvent undo_key;
    undo_key.key = static_cast<int>(KeyCode::Z);
    undo_key.modifiers = platform_primary_bit();
    ti.on_key_event(undo_key);
    AURORA_TEST_CHECK_EQ(ti.value(), std::string{"ab"});  // 只退掉键入那一条
}

AURORA_TEST_CASE(caret_move_breaks_the_typing_run) {
    // 方向键把光标移走后，下一笔输入另起一条（否则一次撤销会连带退掉移动前后两段输入）。
    TextInput ti;
    ti.on_focus_change(true);
    TextInputEvent ab;
    ab.text = "ab";  // 一次多字符插入 = 一条
    ti.on_text_input(ab);
    AURORA_TEST_CHECK_EQ(ti.undo_stack().count(), std::size_t{1});

    KeyEvent left;
    left.key = static_cast<int>(KeyCode::ArrowLeft);
    left.action = KeyAction::Down;
    ti.on_key_event(left);

    TextInputEvent typed;
    typed.text = "c";
    ti.on_text_input(typed);
    AURORA_TEST_CHECK_EQ(ti.value(), std::string{"acb"});
    AURORA_TEST_CHECK_EQ(ti.undo_stack().count(), std::size_t{2});
}

AURORA_TEST_CASE(backspace_has_its_own_undo_step) {
    TextInput ti;
    ti.on_focus_change(true);
    TextInputEvent ab;
    ab.text = "ab";
    ti.on_text_input(ab);

    KeyEvent bs;
    bs.key = static_cast<int>(KeyCode::Backspace);
    bs.action = KeyAction::Down;
    ti.on_key_event(bs);
    AURORA_TEST_CHECK_EQ(ti.value(), std::string{"a"});

    KeyEvent undo_key;
    undo_key.key = static_cast<int>(KeyCode::Z);
    undo_key.modifiers = platform_primary_bit();
    ti.on_key_event(undo_key);
    AURORA_TEST_CHECK_EQ(ti.value(), std::string{"ab"});  // 撤销退格
}

AURORA_TEST_CASE(external_undo_stack_replaces_the_builtin_one) {
    UndoStack ext;
    TextInput ti;
    ti.set_undo_stack(&ext);
    ti.on_focus_change(true);
    TextInputEvent e;
    e.text = "x";
    ti.on_text_input(e);

    AURORA_TEST_CHECK_EQ(ext.count(), std::size_t{1});  // 用宿主的栈，不再写内置栈
    AURORA_TEST_CHECK_EQ(ti.undo_stack().count(), std::size_t{1});
}

AURORA_TEST_CASE(undo_redo_do_not_record_new_undo_steps) {
    // 撤销/重做自身不得再入栈（否则栈会自我嵌套、历史无限增长）。
    TextInput ti;
    ti.on_focus_change(true);
    TextInputEvent e;
    e.text = "ab";
    ti.on_text_input(e);
    const std::size_t depth = ti.undo_stack().count();

    KeyEvent undo_key;
    undo_key.key = static_cast<int>(KeyCode::Z);
    undo_key.modifiers = platform_primary_bit();
    ti.on_key_event(undo_key);
    KeyEvent redo_key;
    redo_key.key = static_cast<int>(KeyCode::Z);
    redo_key.modifiers = platform_primary_bit() | ModifierKey::Shift;
    ti.on_key_event(redo_key);

    AURORA_TEST_CHECK_EQ(ti.undo_stack().count(), depth);
    AURORA_TEST_CHECK_EQ(ti.value(), std::string{"ab"});
}

AURORA_TEST_CASE(text_input_placeholder_accepts_localized_string) {
    // 回归 AI-017：占位符行直持词条源——字面档读回原文本；词条档读回 Id（显示文本走解析口径）。
    TextInputProps props;
    props.set_placeholder(LocalizedString{"Search files"});
    AURORA_TEST_CHECK_EQ(props.placeholder().text, std::string{"Search files"});
    AURORA_TEST_CHECK_FALSE(props.placeholder().localize);

    // 词条档：行内存的是词条 Id 而非解析结果，解析延迟到布局期（refresh_placeholder）。
    MessageCatalog &catalog = default_catalog();
    AURORA_TEST_REQUIRE(catalog.register_vocabulary(2403U, std::vector<std::string>{"utest.input.ph"}).ok());
    AURORA_TEST_REQUIRE(catalog.add(Locale{.language = "en"}, "utest.input.ph", "Type here").ok());
    const MessageId id = catalog.find_by_name("utest.input.ph");
    AURORA_TEST_REQUIRE_MSG(id != AURORA_INVALID_MESSAGE_ID, "registered vocabulary name resolves to an Id");
    props.set_placeholder(LocalizedString::tr(id));
    AURORA_TEST_CHECK_TRUE(props.placeholder().localize);
    AURORA_TEST_CHECK_EQ(props.placeholder().id, id);
    // 序列化：词条档落 $msg 完整形态，字面档落纯串（旧 JSON 宽容回填不变）。序列化面在控件上。
    TextInput msg_input;
    msg_input.set_placeholder(LocalizedString::tr(id));
    Json stated = Json::object();
    msg_input.serialize_props(stated);
    AURORA_TEST_CHECK_TRUE(stated.at("placeholder")->find("$msg") != nullptr);
    TextInput literal;
    literal.set_placeholder("Search files");
    Json plain = Json::object();
    literal.serialize_props(plain);
    AURORA_TEST_CHECK_EQ(require_field<std::string>(plain, "placeholder"), std::string{"Search files"});
}

AURORA_TEST_CASE(box_height_follows_theme_token) {
    Theme tuned;
    tuned.controls.control_height = 44.0F;
    const auto [env, ctx] = themed_ctx(tuned);
    (void)env;

    // ① 改令牌即随动：默认档 30dp（见 layout_uses_finite_width_and_pads_height），44dp 档实测同值。
    TextInput bare;
    LayoutEngine::layout(bare, bounded(300.0F, 200.0F));
    TextInput themed;
    LayoutEngine::layout(themed, bounded(300.0F, 200.0F), ctx);
    AURORA_TEST_CHECK_NEAR(themed.size().height, 44.0F, 1e-4F);
    AURORA_TEST_CHECK_NEAR(bare.size().height, 30.0F, 1e-4F);

    // ② 显式表态压过主题：两档作用域都读显式值。
    TextInput explicit_box;
    explicit_box.set_box_height(26.0F);
    LayoutEngine::layout(explicit_box, bounded(300.0F, 200.0F), ctx);
    AURORA_TEST_CHECK_NEAR(explicit_box.size().height, 26.0F, 1e-4F);

    // ③ 只写意图：表态过才落键（prop_row 序列化面），未表态行不产生键。
    Json stated = Json::object();
    explicit_box.serialize_props(stated);
    AURORA_TEST_CHECK_NEAR(require_field<float>(stated, "box_height"), 26.0F, 1e-4F);
    Json bare_props = Json::object();
    TextInput{}.serialize_props(bare_props);
    AURORA_TEST_CHECK_FALSE(bare_props.contains("box_height"));

    // 变异自证：布局若仍按「字号度量 + 内边距」定高（漏读 box_height 行），① 的 44dp 断言即转红。
}

AURORA_TEST_CASE(layout_font_family_caches_theme_for_ctxless_paths) {
    // 命中/事件/IME 路径拿不到 BuildContext，依赖布局期缓存的族名与绘制同源。
    const auto [env_win, win] = themed_ctx(Theme::from_style(ThemeStyle::Windows, ColorScheme::Light));
    (void)env_win;
    TextInputProbe win_field;
    LayoutEngine::layout(win_field, bounded(300.0F, 300.0F), win);
    AURORA_TEST_CHECK_EQ(win_field.layout_font_family_, std::string{"Segoe UI Variable Text"});

    TextInputProbe bare_field;
    LayoutEngine::layout(bare_field, bounded(300.0F, 300.0F));
    AURORA_TEST_CHECK_EQ(bare_field.layout_font_family_, std::string{"sans-serif"});
}

}  // namespace aurora::test_cases::utest_text_input
