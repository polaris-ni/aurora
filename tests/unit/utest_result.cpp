/// 测试类型: unit
/// 目标单元: include/aurora/core/result.h
/// 测试说明: Result<T>/Result<void> 的构造与不变量、值取回与 unwrap / value_or / 解引用、ErrorException、
/// 错误路径，以及 make_error / make_error_raw / ErrorOverrides 的表驱动元数据与模板渲染、
/// Error 紧凑布局与派生访问器、拷贝/移动语义、to_json 形态与完整转义往返

#include <memory>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <utility>

#include "aurora/core/json.h"
#include "aurora/core/result.h"
#include "framework/aurora_test.h"

namespace aurora::test_cases::utest_result {

namespace m = aurora::testing::matchers;

AURORA_TEST_CASE(result_value_state_and_bool_conversion) {
    Result<int> r{42};
    AURORA_TEST_CHECK_TRUE(r.ok());
    AURORA_TEST_CHECK(r);  // explicit operator bool：成功为 true
    AURORA_TEST_CHECK_EQ(r.value(), 42);

    // 非 const value() 可写回。
    r.value() = 43;
    AURORA_TEST_CHECK_EQ(r.value(), 43);

    // const 访问返回只读引用。
    const Result<int> &view = r;
    AURORA_TEST_CHECK_EQ(view.value(), 43);
}

AURORA_TEST_CASE(result_error_state_and_access) {
    Error err = make_error(ErrorCode::GeneralInvalidArgument);
    err.message = "bad input";
    const Result<int> r{err};
    AURORA_TEST_CHECK_FALSE(r.ok());
    AURORA_TEST_CHECK_FALSE(static_cast<bool>(r));
    AURORA_TEST_CHECK_STREQ(r.error().message, "bad input");
    AURORA_TEST_CHECK(r.error().code_enum == ErrorCode::GeneralInvalidArgument);
}

AURORA_TEST_CASE(result_unwrap_value_or_throws_runtime_error) {
    // 成功路径：解包返回值。
    AURORA_TEST_CHECK_EQ(Result<int>{7}.unwrap(), 7);

    // 失败路径：抛 ErrorException（派生自 std::runtime_error），消息为 Error::message。
    const auto make_bad = []() {
        return Result<int>{
            make_error_raw(ErrorCode::GeneralInvalidArgument, "unwrap boom", {.hint = "fix it", .where = "unit"})};
    };
    Result<int> bad = make_bad();
    AURORA_TEST_CHECK_THROW(static_cast<void>(bad.unwrap()), std::runtime_error);

    bool threw = false;
    try {
        (void)bad.unwrap();
    } catch (const ErrorException &e) {
        threw = true;
        AURORA_TEST_CHECK_STREQ(e.what(), bad.error().message);
        AURORA_TEST_CHECK(e.error().code_enum == ErrorCode::GeneralInvalidArgument);
        AURORA_TEST_CHECK_STREQ(e.error().hint(), "fix it");
        AURORA_TEST_CHECK_STREQ(e.error().where(), "unit");
    }
    AURORA_TEST_CHECK_TRUE(threw);

    // 右值重载：失败时 move Error 进异常。
    Result<int> movable_bad = make_bad();
    bool rvalue_threw = false;
    try {
        (void)std::move(movable_bad).unwrap();
    } catch (const ErrorException &e) {
        rvalue_threw = true;
        AURORA_TEST_CHECK_STREQ(e.error().hint(), "fix it");
        AURORA_TEST_CHECK_STREQ(e.error().where(), "unit");
    }
    AURORA_TEST_CHECK_TRUE(rvalue_threw);
}

AURORA_TEST_CASE(result_unwrap_moves_move_only_value) {
    auto r = Result<std::unique_ptr<int>>{std::make_unique<int>(9)};
    std::unique_ptr<int> value = std::move(r).unwrap();
    AURORA_TEST_CHECK_TRUE(value != nullptr);
    AURORA_TEST_CHECK_EQ(*value, 9);
}

AURORA_TEST_CASE(result_value_or_and_deref_operators) {
    const Result<int> good{5};
    const Result<int> bad{make_error_raw(ErrorCode::GeneralInvalidArgument, "bad")};
    AURORA_TEST_CHECK_EQ(good.value_or(0), 5);
    AURORA_TEST_CHECK_EQ(bad.value_or(0), 0);
    AURORA_TEST_CHECK_EQ(*good, 5);

    auto text = Result<std::string>{"hello"};
    AURORA_TEST_CHECK_STREQ(text->c_str(), "hello");
    AURORA_TEST_CHECK_STREQ((*text).c_str(), "hello");

    auto moved = Result<std::string>{"moved"};
    std::string out = *std::move(moved);
    AURORA_TEST_CHECK_STREQ(out.c_str(), "moved");

    auto rv = Result<std::unique_ptr<int>>{std::make_unique<int>(3)};
    auto got = std::move(rv).value_or(nullptr);
    AURORA_TEST_CHECK_TRUE(got != nullptr && *got == 3);

    Result<std::unique_ptr<int>> rv_bad{make_error_raw(ErrorCode::GeneralInvalidArgument, "no value")};
    auto fallback = std::move(rv_bad).value_or(std::make_unique<int>(4));
    AURORA_TEST_CHECK_TRUE(fallback != nullptr && *fallback == 4);
}

AURORA_TEST_CASE(result_void_success_and_error_paths) {
    // Result<void> 成功态：默认构造即成功，无 value() 可取。
    const Result<void> ok{};
    AURORA_TEST_CHECK_TRUE(ok.ok());
    AURORA_TEST_CHECK(ok);

    // 失败态：从 Error 隐式构造（统一失败路径）。
    const auto fail = []() -> Result<void> {
        return make_error(ErrorCode::IOParseFailed, ErrorParams{{"detail", "bad json"}});
    };
    const Result<void> bad = fail();
    AURORA_TEST_CHECK_FALSE(bad.ok());
    AURORA_TEST_CHECK(bad.error().code_enum == ErrorCode::IOParseFailed);
    AURORA_TEST_CHECK_THAT(bad.error().message, m::has_substr("bad json"));
}

AURORA_TEST_CASE(error_compact_layout_keeps_common_payload_small) {
    // 瘦身后的载荷应保持紧凑：常见错误只存 message + 调用点 + 元数据，不携带多份动态字符串。
    static_assert(sizeof(Error) - sizeof(std::string) <= 40,
                  "Error fixed payload should stay <= 40 bytes beyond message");
}

AURORA_TEST_CASE(make_error_renders_template_and_fills_table_metadata) {
    // 主入口：用 errors.toml 的 message 模板渲染 {placeholder}，元数据全量来自表。
    const auto e = make_error(ErrorCode::NavDepthExceeded, ErrorParams{{"max", "8"}});
    AURORA_TEST_CHECK_STREQ(e.message, "Navigation stack depth exceeded the limit (default 8)");
    AURORA_TEST_CHECK_STREQ(e.code(), "nav-depth-exceeded");
    AURORA_TEST_CHECK(e.code_enum == ErrorCode::NavDepthExceeded);
    AURORA_TEST_CHECK(e.severity == ErrorSeverity::Error);
    AURORA_TEST_CHECK(e.domain() == ErrorDomain::Navigation);
    AURORA_TEST_CHECK(e.kind() == ErrorKind::Exhausted);
    AURORA_TEST_CHECK_FALSE(e.retryable());
    AURORA_TEST_CHECK_STREQ(e.hint(), aurora::hint_of(ErrorCode::NavDepthExceeded));

    // 空花括号无歧义：落到模板路径的空 params。
    const auto empty = make_error(ErrorCode::GeneralUnknown, {});
    AURORA_TEST_CHECK_STREQ(empty.message, "An unknown error occurred");
    AURORA_TEST_CHECK_STREQ(empty.code(), "general-unknown");
}

AURORA_TEST_CASE(make_error_hint_override_and_raw_path) {
    // hint 覆盖：非空 hint 优先于表内默认 hint。
    const auto overridden =
        make_error(ErrorCode::WidgetInvalidProp, ErrorParams{{"prop", "color"}}, std::string{"custom hint"});
    AURORA_TEST_CHECK_STREQ(overridden.message, "Invalid property value: 'color'");
    AURORA_TEST_CHECK_STREQ(overridden.hint(), "custom hint");

    // 自定义 message 路径：覆盖模板，其余元数据仍来自表。
    const auto custom = make_error_raw(ErrorCode::JsonParseError, std::string{"my own message"});
    AURORA_TEST_CHECK_STREQ(custom.message, "my own message");
    AURORA_TEST_CHECK_STREQ(custom.hint(), aurora::hint_of(ErrorCode::JsonParseError));
    AURORA_TEST_CHECK_STREQ(custom.code(), "json-parse-error");
}

AURORA_TEST_CASE(make_error_raw_overrides_sets_named_fields) {
    // hint/where 由调用方按字段名提供，slug/severity/domain/kind 仍来自表。
    const auto e = make_error_raw(ErrorCode::IOFileNotFound, std::string{"cfg.json missing"},
                                  {.hint = "use a readable path", .where = "preferences.cpp:42"});
    AURORA_TEST_CHECK_STREQ(e.message, "cfg.json missing");
    AURORA_TEST_CHECK_STREQ(e.hint(), "use a readable path");
    AURORA_TEST_CHECK_STREQ(e.where(), "preferences.cpp:42");
    AURORA_TEST_CHECK_STREQ(e.code(), "io-file-not-found");
    AURORA_TEST_CHECK(e.severity == ErrorSeverity::Error);
    // 两轴正交的可观测样本：`ErrorDomain::Io` 答「文件与字节流子系统」，`ErrorKind::NotFound` 答「名字合法但
    // 注册表里没有这一项」。注意 `io` 这枚拼写在两轴里都有（域=泛文件系统，性质=底层原语调用失败），
    // 但各占一个 JSON 键、各自成表，靠枚举类型而不是字符串区分，所以拼写撞车不影响判定。
    AURORA_TEST_CHECK(e.domain() == ErrorDomain::Io);
    AURORA_TEST_CHECK(e.kind() == ErrorKind::NotFound);

    // hint 留空时回退表内默认 hint。
    const auto defaults = make_error_raw(ErrorCode::IOFileNotFound, std::string{"cfg.json missing"});
    AURORA_TEST_CHECK_STREQ(defaults.hint(), aurora::hint_of(ErrorCode::IOFileNotFound));
}

AURORA_TEST_CASE(error_constructors_capture_call_site_location_in_where) {
    // 模板路径与自定义消息路径均通过 std::source_location 默认参数记录调用点 文件:行（仅文件名）。
    const auto templated = make_error(ErrorCode::GeneralInvalidArgument, ErrorParams{{"detail", "bad"}});
    const std::string templated_where = templated.where();
    AURORA_TEST_CHECK_THAT(templated_where, m::has_substr("utest_result.cpp:"));
    const auto raw = make_error_raw(ErrorCode::GeneralInvalidArgument, std::string{"raw message"});
    const std::string raw_where = raw.where();
    AURORA_TEST_CHECK_THAT(raw_where, m::has_substr("utest_result.cpp:"));
    // ErrorOverrides.where 显式给出时优先（如配置文件路径），不被调用点覆盖。
    const auto custom =
        make_error_raw(ErrorCode::IOFileNotFound, std::string{"missing"}, {.where = "preferences.cpp:42"});
    AURORA_TEST_CHECK_STREQ(custom.where(), "preferences.cpp:42");
}

AURORA_TEST_CASE(error_copy_and_move_preserve_overrides) {
    const auto source = make_error_raw(ErrorCode::RuntimeAsyncTimeout, std::string{"timeout message"},
                                       {.hint = "retry with backoff", .where = "worker.cpp:9"});
    AURORA_TEST_CHECK_STREQ(source.code(), "async-timeout");
    AURORA_TEST_CHECK_TRUE(source.retryable());

    Error copied(source);
    AURORA_TEST_CHECK_STREQ(copied.message, "timeout message");
    AURORA_TEST_CHECK_STREQ(copied.code(), "async-timeout");
    AURORA_TEST_CHECK_STREQ(copied.hint(), "retry with backoff");
    AURORA_TEST_CHECK_STREQ(copied.where(), "worker.cpp:9");
    AURORA_TEST_CHECK(copied.severity == ErrorSeverity::Error);
    AURORA_TEST_CHECK_TRUE(copied.retryable());

    Error moved(std::move(copied));
    AURORA_TEST_CHECK_STREQ(moved.message, "timeout message");
    AURORA_TEST_CHECK_STREQ(moved.hint(), "retry with backoff");
    AURORA_TEST_CHECK_STREQ(moved.where(), "worker.cpp:9");
    AURORA_TEST_CHECK_STREQ(moved.code(), "async-timeout");
    // 被移走对象按契约重置为中性状态，读取它是本用例的断言目标，并非误用。
    // NOLINTBEGIN(bugprone-use-after-move,clang-analyzer-cplusplus.Move)
    AURORA_TEST_CHECK_TRUE(copied.message.empty());
    AURORA_TEST_CHECK_TRUE(copied.code().empty());
    AURORA_TEST_CHECK_TRUE(copied.hint().empty());
    AURORA_TEST_CHECK_TRUE(copied.where().empty());
    AURORA_TEST_CHECK(copied.code_enum == ErrorCode::GeneralUnknown);
    AURORA_TEST_CHECK(copied.severity == ErrorSeverity::Error);

    Error assigned;
    assigned = source;
    AURORA_TEST_CHECK_STREQ(assigned.hint(), "retry with backoff");
    AURORA_TEST_CHECK_STREQ(assigned.where(), "worker.cpp:9");
    Error move_assigned;
    move_assigned = std::move(assigned);
    AURORA_TEST_CHECK_STREQ(move_assigned.code(), "async-timeout");
    AURORA_TEST_CHECK_STREQ(move_assigned.where(), "worker.cpp:9");
    AURORA_TEST_CHECK_TRUE(assigned.message.empty());
    AURORA_TEST_CHECK_TRUE(assigned.where().empty());
    // NOLINTEND(bugprone-use-after-move,clang-analyzer-cplusplus.Move)
}

AURORA_TEST_CASE(error_default_construction_uses_neutral_metadata) {
    const Error d{};
    AURORA_TEST_CHECK(d.code().empty());
    AURORA_TEST_CHECK(d.message.empty());
    AURORA_TEST_CHECK(d.code_enum == ErrorCode::GeneralUnknown);
    AURORA_TEST_CHECK(d.severity == ErrorSeverity::Error);
    // 缺省组合恒等于零值哨兵那一行的表元数据：默认构造不引入第三种 (domain, kind) 组合。
    AURORA_TEST_CHECK(d.domain() == ErrorDomain::General);
    AURORA_TEST_CHECK(d.kind() == ErrorKind::Internal);
    AURORA_TEST_CHECK(d.domain() == aurora::domain(ErrorCode::GeneralUnknown));
    AURORA_TEST_CHECK(d.kind() == aurora::kind(ErrorCode::GeneralUnknown));
    AURORA_TEST_CHECK_FALSE(d.retryable());
    AURORA_TEST_CHECK(d.hint().empty());
    AURORA_TEST_CHECK(d.where().empty());
}

AURORA_TEST_CASE(error_to_json_shape_and_escaping) {
    const auto e = make_error_raw(ErrorCode::IOFileNotFound, std::string{R"(missing "cfg.json)"},
                                  {.hint = "check path", .where = "a\\b"});
    const auto json = e.to_json();
    AURORA_TEST_CHECK_THAT(json, m::has_substr(R"("code":"io-file-not-found")"));
    AURORA_TEST_CHECK_THAT(json, m::has_substr(R"("message":"missing \"cfg.json")"));  // 引号被转义
    AURORA_TEST_CHECK_THAT(json, m::has_substr(R"("hint":"check path")"));
    AURORA_TEST_CHECK_THAT(json, m::has_substr(R"("where":"a\\b")"));  // 反斜杠被转义
    AURORA_TEST_CHECK_THAT(json, m::has_substr(R"("code_enum":"IOFileNotFound")"));
    AURORA_TEST_CHECK_THAT(json, m::has_substr(R"("severity":"error")"));
    AURORA_TEST_CHECK_THAT(json, m::has_substr(R"("domain":"io")"));
    AURORA_TEST_CHECK_THAT(json, m::has_substr(R"("kind":"not-found")"));
    AURORA_TEST_CHECK_THAT(json, m::has_substr(R"("retryable":false)"));
    // 旧的单一 category 键与已删除的 suggestion/docs 字段不再输出。
    AURORA_TEST_CHECK_THAT(json, m::negated(m::has_substr(R"("category")")));
    AURORA_TEST_CHECK_THAT(json, m::negated(m::has_substr(R"("suggestion")")));
    AURORA_TEST_CHECK_THAT(json, m::negated(m::has_substr(R"("docs")")));
}

AURORA_TEST_CASE(error_to_json_escapes_control_chars_and_roundtrips) {
    const std::string raw_message = "line1\nline2\r\t\b\f\x01 \"quoted\" \\slash";
    const auto e = make_error_raw(ErrorCode::GeneralInvalidArgument, raw_message);
    const auto json = e.to_json();
    AURORA_TEST_CHECK_THAT(json, m::has_substr(R"(\n)"));
    AURORA_TEST_CHECK_THAT(json, m::has_substr(R"(\r)"));
    AURORA_TEST_CHECK_THAT(json, m::has_substr(R"(\t)"));
    AURORA_TEST_CHECK_THAT(json, m::has_substr(R"(\b)"));
    AURORA_TEST_CHECK_THAT(json, m::has_substr(R"(\f)"));
    AURORA_TEST_CHECK_THAT(json, m::has_substr(R"(\u0001)"));

    // 生成物必须能被仓内 JSON 解析器读回，且字符串值逐字节还原。
    const auto parsed = json::parse(json);
    AURORA_TEST_CHECK_TRUE(parsed.ok());
    AURORA_TEST_CHECK_EQ(parsed.value().as_or<std::string>("message", std::string{}), raw_message);
}

}  // namespace aurora::test_cases::utest_result