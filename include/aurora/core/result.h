#pragma once

#include <cstdint>
#include <memory>
#include <source_location>
#include <stdexcept>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <variant>

#include "aurora/core/aurora_assert.h"
#include "aurora/core/error_codes.h"

namespace aurora {

class Diagnostics;

/// @brief 表驱动 Error 的可选覆写字段（调用点上下文）。
///
/// 以具名指定初始化方式传入，避免多个字符串参数按位置猜测语义：
/// - `hint`：覆盖表内默认修复提示（也是调用点特化建议的唯一通道）；
/// - `where`：覆盖调用点 `文件:行` 位置（如配置文件路径）。
struct ErrorOverrides {
    std::string hint;  ///< 覆盖表内默认 hint；空串沿用表值
    std::string where;  ///< 覆盖调用点位置；空串使用 source_location
};

/// @brief 结构化错误（需求 SPEC.QUALITY.CORE.STRUCTURED-ERROR.001：机器可解析错误）。
///
/// 载荷只保留动态消息与身份元数据，其余信息按需派生，避免每条错误都携带多份字符串：
/// - `message`：人类可读描述（由表模板 + params 渲染，或调用方覆盖）；
/// - `code_enum` / `severity`：错误身份与严重级（表驱动填充，可被诊断覆写）；
/// - `code()`：冻结对外 slug（如 "nav-depth-exceeded"，表内常量，无码为空）；
/// - `domain()` / `kind()` / `retryable()`：按 `code_enum` 从 errors.toml 生成表派生；
/// - `hint()`：修复提示（调用点覆写优先，否则取表内默认 hint）；
/// - `where()`：发生位置（调用点 `文件:行` 或显式覆写，按需格式化）。
///
/// 所有元数据由 codespec/errors.toml 经生成器产出，经 make_error / make_error_raw 自动填充，无需手填。
/// 常见错误不分配额外 Detail；仅当存在 hint/where 覆写或未知 slug 时才按需分配。
/// @note Thread: thread-safe
/// @note Side-effects: none
struct Error {
    std::string message;  ///< 人类可读描述（由表模板 + params 渲染，或调用方覆盖）

  private:
    struct Detail;

    const char *location_file_ = nullptr;  ///< 调用点文件名（静态字面量指针，不复制字符串）
    std::unique_ptr<Detail> detail_;  ///< 可选覆写详情（hint / where / 未知 slug）
    std::string_view static_hint_;  ///< 静态存储期候选提示（不触发 Detail 堆分配；移动后源清空）
    std::uint32_t location_line_ = 0;  ///< 调用点行号

  public:
    /// @brief 编译期枚举码（errors.toml 生成表的索引；默认 GeneralUnknown）。
    ErrorCode code_enum = ErrorCode::GeneralUnknown;
    /// @brief 严重级：表驱动错误默认取表值，诊断记录默认 Warning，可按需覆写。
    ErrorSeverity severity = ErrorSeverity::Error;

  private:
    bool has_code_ = false;  ///< 是否关联表内错误码（区分默认无码 Error 与 GeneralUnknown 条目）

  public:
    /// @brief 默认构造：无码、空消息、中性元数据（GeneralUnknown 行）。
    Error();

    /// @brief 拷贝构造：复制消息与元数据，并按需克隆覆写详情。
    /// @param other 被拷贝的错误。
    Error(const Error &other);
    /// @brief 移动构造：转移消息与覆写详情，被移走对象回到中性状态。
    /// @param other 被移动的错误。
    Error(Error &&other) noexcept;
    /// @brief 拷贝赋值：复制消息与元数据，并按需克隆覆写详情。
    /// @param other 被拷贝的错误。
    /// @return 自身引用。
    auto operator=(const Error &other) -> Error &;
    /// @brief 移动赋值：转移消息与覆写详情，被移走对象回到中性状态。
    /// @param other 被移动的错误。
    /// @return 自身引用。
    auto operator=(Error &&other) noexcept -> Error &;
    /// @brief 析构：释放可能存在的覆写详情。
    ~Error();

    /// @brief 冻结对外 slug（errors.toml 表内常量）。
    /// @return 表内 slug 的视图；无码错误为空；未知 slug 返回调用方原文。
    [[nodiscard]] auto code() const -> std::string_view;
    /// @brief 子系统归属（按 `code_enum` 从表派生）。
    /// @return `ErrorDomain` 枚举值；无码时为 `General`。
    [[nodiscard]] auto domain() const -> ErrorDomain;
    /// @brief 故障性质（按 `code_enum` 从表派生）。
    /// @return `ErrorKind` 枚举值；无码时为 `Internal`。
    [[nodiscard]] auto kind() const -> ErrorKind;
    /// @brief 是否可重试（按 `code_enum` 从表派生）。
    /// @return 表内 retryable 标志；无码时为 false。
    [[nodiscard]] auto retryable() const -> bool;
    /// @brief 修复提示（优先级：Detail 覆写 hint → 静态候选 static_hint_ → 表内默认 hint → 空）。
    /// @return hint 文本视图；无码且未覆写时为空；移动后的源对象为空。
    [[nodiscard]] auto hint() const -> std::string_view;
    /// @brief 发生位置（显式覆写优先，否则由调用点 `文件:行` 按需格式化）。
    /// @return `文件名:行号` 文本；未记录调用点且无覆写时为空。
    [[nodiscard]] auto where() const -> std::string;

    /// @brief 序列化为单行 JSON：code/message/code_enum/severity/domain/kind/retryable 恒输出，
    /// where/hint 非空才输出。
    /// @return JSON 对象一行文本（字符串字段做完整 RFC 8259 转义：引号、反斜杠与全部控制字符；
    /// 转义实现与 json::dump 共用，不经三方 JSON 库）。
    [[nodiscard]] auto to_json() const -> std::string;

  private:
    [[nodiscard]] auto ensure_detail() -> Detail &;
    void set_hint_override(std::string hint);
    void set_where_override(std::string where);
    void set_code_override(std::string code);

    friend class Diagnostics;
    friend auto make_error(ErrorCode code, const ErrorParams &params, std::string hint, std::source_location loc)
        -> Error;
    friend auto make_error_raw(ErrorCode code, std::string message, ErrorOverrides overrides, std::source_location loc)
        -> Error;
    friend auto make_error_static_hint(ErrorCode code, std::string_view static_hint, std::source_location loc) -> Error;
};

/// @brief 构造错误（模板路径主入口）：用 errors.toml 的 message 模板渲染 message。
/// @param code 编译期枚举码
/// @param params message 模板的 {placeholder} 键值表
/// @param hint 可选，覆盖表中的默认 hint
/// @param loc 调用点位置（默认参数自动取调用点，按需格式化为 `where`）
/// @return 表驱动填充的 Error（message 为模板渲染结果）。
[[nodiscard]] auto make_error(ErrorCode code, const ErrorParams &params = {}, std::string hint = {},
                              std::source_location loc = std::source_location::current()) -> Error;

/// @brief 构造错误（自定义消息路径）：调用方给出最终 message，其余元数据仍来自表。
///
/// 与模板路径分离为独立函数名，避免 `make_error(code, message, params)` 静默丢弃 params，
/// 以及 `{}` 在 ErrorParams / std::string 之间的重载歧义。
/// @param code 编译期枚举码（表索引）。
/// @param message 最终人类可读描述（不走模板渲染）。
/// @param overrides 可选覆写字段（hint / where），按字段名指定。
/// @param loc 调用点位置（默认参数自动取调用点；`overrides.where` 为空时使用它）。
/// @return 表驱动填充、message 与可选字段按调用方覆写的 Error。
[[nodiscard]] auto make_error_raw(ErrorCode code, std::string message, ErrorOverrides overrides = {},
                                  std::source_location loc = std::source_location::current()) -> Error;

/// @brief 构造错误（静态候选提示路径）：使用表内无占位符 message 模板，并直接挂接静态存储期 hint 视图。
/// @param code 编译期枚举码。
/// @param static_hint 候选修复提示视图；调用方必须保证其字符序列具有静态存储期（或生命周期不短于该
///        Error 的全部拷贝），推荐只传字符串字面量或 enum_hint_view<E>()。
/// @param loc 调用点位置（默认参数自动取调用点）。
/// @return 表驱动填充的 Error；detail_ 保持空指针、零 Detail 堆分配、零字符串堆分配。
[[nodiscard]] auto make_error_static_hint(ErrorCode code, std::string_view static_hint,
                                          std::source_location loc = std::source_location::current()) -> Error;

/// @brief 携带完整结构化 Error 的异常：`Result::unwrap()` 失败时抛出。
///
/// 继承 `std::runtime_error` 以兼容既有 `catch (const std::runtime_error&)` 用法；
/// `what()` 保持为 `Error::message`，结构化载荷经 `error()` 取回。
/// @note Thread: thread-safe
/// @note Side-effects: none
class ErrorException final : public std::runtime_error {
  public:
    /// @brief 以结构化错误构造异常：message 复制为 what()，Error 本体 move 保存。
    /// @param error 失败载荷。
    explicit ErrorException(Error error) : std::runtime_error(error.message), error_(std::move(error)) {}
    /// @brief 取回完整结构化错误。
    /// @return 被保存的 Error const 引用。
    [[nodiscard]] auto error() const noexcept -> const Error & { return error_; }

  private:
    Error error_;
};

/// @brief 结果类型：成功持 T，失败持结构化 Error（需求 SPEC.QUALITY.CORE.STRUCTURED-ERROR.001：统一失败路径）。
/// @tparam T 成功时的值类型。
/// @note 类级 [[nodiscard]]：返回 Result 的函数弃值会在编译期告警。
/// @note Thread: thread-safe
/// @note Side-effects: none
template <typename T>
class [[nodiscard]] Result {
  public:
    /// @brief 成功态构造：variant 持有成功值（隐式转换，行内豁免有意为之）。
    /// @param value 成功时的值（move 进 variant）。
    Result(T value) : data_(std::move(value)) {}  // NOLINT：成功值隐式构造
    /// @brief 失败态构造：variant 持有结构化 Error（隐式转换，行内豁免有意为之）。
    /// @param err 错误对象（move 进 variant）。
    Result(Error err) : data_(std::move(err)) {}  // NOLINT：错误隐式构造

    /// @brief 是否处于成功态。
    /// @return variant 当前持有 T（成功）时为 true。
    [[nodiscard]] auto ok() const -> bool { return std::holds_alternative<T>(data_); }

    /// @brief 布尔语境：成功为 true（供 `if (result)` 使用）。
    /// @return 同 ok()：variant 当前持有 T 时为 true。
    explicit operator bool() const { return ok(); }

    /// @brief 解包成功值（常量视图）。
    /// @return 成功值的 const 引用；失败态调用抛 std::bad_variant_access。
    [[nodiscard]] auto value() const -> const T & { return std::get<T>(data_); }
    /// @brief 解包成功值（可变视图）。
    /// @return 成功值的可变引用；失败态调用抛 std::bad_variant_access。
    [[nodiscard]] auto value() -> T & { return std::get<T>(data_); }
    /// @brief 取出错误载荷。
    /// @return 结构化 Error 的 const 引用；成功态调用抛 std::bad_variant_access。
    [[nodiscard]] auto error() const -> const Error & { return std::get<Error>(data_); }

    /// @brief 解包（左值/常量视图）：成功返回值，失败抛 ErrorException（仅用于不可恢复场景）。
    /// @return 成功值的拷贝（T 按值返回）；失败时异常携带完整 Error，what() 为 error().message。
    [[nodiscard]] auto unwrap() const & -> T {
        if (!ok()) {
            throw ErrorException(error());
        }
        return value();
    }

    /// @brief 解包（右值视图）：成功 move 出值（支持 move-only T），失败抛 ErrorException。
    /// @return 成功值的 move 结果；失败时异常携带完整 Error，what() 为 error().message。
    [[nodiscard]] auto unwrap() && -> T {
        if (!ok()) {
            throw ErrorException(std::move(std::get<Error>(data_)));
        }
        return std::move(std::get<T>(data_));
    }

    /// @brief 取值或回退（左值/常量视图）：成功返回值的拷贝，失败返回 fallback。
    /// @param fallback 失败时的回退值（move 入返回值）。
    /// @return 成功值的拷贝，或 fallback。
    /// NOLINTNEXTLINE(performance-unnecessary-value-param): 以值接收 fallback，失败分支可 move 返回
    [[nodiscard]] auto value_or(T fallback) const & { return ok() ? value() : std::move(fallback); }

    /// @brief 取值或回退（右值视图）：成功 move 出值，失败返回 fallback。
    /// @param fallback 失败时的回退值（move 入返回值）。
    /// @return 成功值的 move 结果，或 fallback。
    [[nodiscard]] auto value_or(T fallback) && { return ok() ? std::move(value()) : std::move(fallback); }

    /// @brief 解引用成功值（常量视图，等价 value()）。
    /// @return 成功值的 const 引用；失败态调用抛 std::bad_variant_access。
    [[nodiscard]] auto operator*() const & -> const T & { return value(); }
    /// @brief 解引用成功值（可变左值视图，等价 value()）。
    /// @return 成功值的可变引用；失败态调用抛 std::bad_variant_access。
    [[nodiscard]] auto operator*() & -> T & { return value(); }
    /// @brief 解引用成功值（右值视图，move 出成功值）。
    /// @return 成功值的右值引用；失败态调用抛 std::bad_variant_access。
    [[nodiscard]] auto operator*() && -> T && { return std::move(value()); }
    /// @brief 成员访问（常量视图）：返回成功值指针。
    /// @return 成功值 const 指针；失败态调用抛 std::bad_variant_access。
    [[nodiscard]] auto operator->() const -> const T * { return &value(); }
    /// @brief 成员访问（可变视图）：返回成功值指针。
    /// @return 成功值指针；失败态调用抛 std::bad_variant_access。
    [[nodiscard]] auto operator->() -> T * { return &value(); }

  private:
    std::variant<T, Error> data_;
};

/// @brief `Result<void>` 特化：仅表示成功/失败，无成功值（用于 `flush`/`reload` 等
/// 只关心“是否出错”的接口，统一失败路径，对齐需求 SPEC.QUALITY.CORE.STRUCTURED-ERROR.001）。
/// @note `std::variant<void, ...>` 非法（void 非对象类型），故用 `bool` 标记成功态。
/// @note 类级 [[nodiscard]]：返回 Result 的函数弃值会在编译期告警。
/// @note Thread: thread-safe
/// @note Side-effects: none
template <>
class [[nodiscard]] Result<void> {
  public:
    /// @brief 默认构造即成功态（ok_ 置真，err_ 保持默认值）。
    Result() : ok_(true) {}  // 成功
    /// @brief 失败态构造：持有结构化 Error（隐式转换，行内豁免有意为之；ok_ 维持默认 false）。
    /// @param err 错误对象（move 保存）。
    Result(Error err) : err_(std::move(err)) {}  // NOLINT：错误隐式构造

    /// @brief 是否处于成功态。
    /// @return 成功标记 ok_ 的布尔值。
    [[nodiscard]] auto ok() const -> bool { return ok_; }
    /// @brief 布尔语境：成功为 true（供 `if (result)` 使用）。
    /// @return 同 ok()。
    explicit operator bool() const { return ok_; }
    /// @brief 取出错误载荷（仅失败态可调用）。
    /// @return 保存的 Error const 引用；成功态调用属契约违例：debug 断言，Release 返回默认构造 Error。
    [[nodiscard]] auto error() const -> const Error & {
        AURORA_ASSERT(!ok_, "Result<void>::error() called on a successful result");
        return err_;
    }

  private:
    bool ok_ = false;
    Error err_;
};

}  // namespace aurora