# CHG-188 统一枚举字符串契约：定义处登记与成员名唯一线格式

| 字段 | 值 |
|------|-----|
| 变更编号 | CHG-188 |
| 提出日期 | 2026-12-30 |
| 当前状态 | 已归档 |
| 关联需求 | SPEC.API.STRONG-TYPES.001 |
| 影响面 | core 枚举与 Result/Diagnostics/Json 公共契约（新增 `enum_traits.h`、`Error` 静态 hint 视图与新错误码、`Diagnostics::degraded` 上下文参数、`json::Type` 改名 `aurora::JsonType`）；全库 167 个 `enum class` 的精确归属（154 个公开枚举登记 + 13 个非公开枚举显式豁免）及 `KeyCode` 23 个小键盘成员标识符由 `KP_*` 改名为 `Keypad*`（数值与快捷键字符串不变）；widget 属性编解码桥与 22 个枚举 `PropCodec`、18 对（36 个）公开枚举 JSON 转换函数删除、6 处手写枚举序列化（共 7 个序列化键）与第 7 处手写描述行收口、`PropDescriptor` 与 `build_component_schema` 的 `enum_cpp`/`flags` 稀疏键；工具链 `known_enums`（52 策展键）、LSP、`codegen` 的 `ns_prefix` 与枚举生成、测试打印与 `validate_enum_string` 清理；规格文档、生成物与测试同步。不做向后兼容垫片。 |

## 动机

当前 aurora 的枚举字符串化散落在多套互不相同的机制里，同一枚举值在不同通路上得到不同字符串，属性自描述、schema 校验、代码生成、测试打印之间已经产生可复现的矛盾：

- **多套映射并存且口径互相矛盾**：`props_io.h` 的 13 对枚举 JSON 函数，`button.h`、`divider.h`、`web_view.h`、`chart_common.h` 的另外 5 对，props 体系里的 17 个 `PropCodec` 函数指针桥接特化（`props.h` 13 个、`button.h` 2 个、`divider.h` 1 个、`web_view.h` 1 个）（它们不仅桥接函数指针，还在每个特化内手抄了 `enum_names()` 列表，且都没有 `validate`，全部落入宽容 `from_json` 回退分支），工具侧手抄的 52 键 `known_enums` 值表，以及 `codegen.h` 的忽略大小写与按键名猜类型各自维护一份映射。`known_enums` 把成员名当值手抄（如 `FontWeight` 写 `"Thin"`…`"Black"`），运行时属性序列化却把字重写为 `"400"`/`"700"`。经逐键比对，`known_enums` 的 `KeyCode` 手抄列表只有 78 项，漏掉了真实的 23 个 `KP_*` 小键盘键与 `Insert`（真实 `KeyCode` 为 102 个成员）；其余 50 个真枚举键的手抄值列表与真实声明序一致，`ColorPalette` 则根本不是枚举。
- **序列化值与 `props[].enum` 词表对不上**：`FontWeight` 序列化成 `"400"`/`"700"` 而 `enum` 是 `"Normal"`/`"Bold"` 等成员名；`Drawer.side` 的 `serialize_props` 写 `"left"`/`"right"`（反序列化把非 `"right"` 一律落 `Left`），而它在 `src/aurora/widget/drawer.cpp` 的 `describe_static` 描述行已经写了 `.default_value = "Left"` 与 `.enum_values = {"Left", "Right"}`；`Divider.orientation` 默认写小写 `"horizontal"`；`Splitter.orientation` 写 `"horizontal"`/`"vertical"` 而描述符无 `enum`；`Stack.alignment`/`Stack.fit` 序列化为裸整数并在反序列化按整数读。
- **键名冲突与读写缺口**：`Widget` 基类把 `OverflowStrategy` 序列化到 `"overflow"`，而 `Text` 继承的 `TextProps` 把 `TextOverflow` 也命名为 `"overflow"`，`Text::serialize_props` 在基类写入后覆盖 `"overflow"` 键，`Widget::deserialize_props` 又按 `OverflowStrategy` 读同一键；基类 `"overflow"` 在 `layout_prop_type` 里被标成 `"string"` 且无 `enum`/`enum_cpp`，而 `Text` 的文本溢出 `enum` 来自其描述符表。`ToastHost.position` 只有 `serialize_props` 覆写、没有对应的 `deserialize_props` 覆写，只写不读；`RichTextEdit.direction` 反序列化对非 `"RTL"` 字符串静默回落 `LTR`，非字符串 JSON 直接跳过。
- **手写枚举行描述符字段不全**：`Drawer.side` 缺 `enum_cpp` 且序列化值与描述行不一致；`Splitter.orientation`、`ToastHost.position`、`Stack.alignment`、`Stack.fit`、`Dismissible.axis` 的描述行 `type`/`default_value` 现状已写扁平名与显示串，但缺 `enum_values`（schema `enum`）与 `enum_cpp`；`RichTextEdit.direction` 的 `.default_value` 写成了带转义引号的 `"\"auto\""` 且缺 `enum_values`/`enum_cpp`。
- **失败通路与诊断底座缺口**：统一 `from_string` 返回 `Result<E>` 时缺少专属错误码；`Error` 的自定义 hint 只能经 `set_hint_override(std::string)` 写入 `Error::Detail`（触发 `unique_ptr<Detail>` 堆分配与字符串拷贝），无法零堆分配携带「合法成员名清单」候选提示；`Diagnostics::degraded(const Error&)` 不支持附带属性键等 `where` 上下文。
- **命名门禁冲突与工具链瑕疵**：`check_naming_conventions.py` 按 `PASCAL_RE`（`[A-Z][A-Za-z0-9]*`）与 `CONST_RE`（`AURORA_[A-Z0-9_]+`）校验 `aurora_api.json` 的 `enums[].values`；全库 154 个公开枚举全部成员中不符合规则**恰好只有 `KeyCode` 的 23 个 `KP_*` 标识符**，一旦把 `KeyCode` 补全为 102 项并刷新 `aurora_api.json` 就会触发 23 项命名门禁违规。另有：`known_enums` 混入非枚举常量色板 `"ColorPalette"` 与包装类别名键 `"Curve"`（真实枚举是 `aurora::CurveKind`）；`aurora::json::Type` 嵌在 `json` 命名空间，与扁平 schema 键 `"JsonType"` 名不对齐；LSP `au::` 补全直接把扁平键拼成 `au::<name>`，对子命名空间枚举（如 `webview::WebViewMode`）生成不存在的限定名；`tests/framework/value_print.h` 把枚举底层值当 `known_enums` 数组下标索引，`FontWeight::Bold`（底层值 700）退回 `"FontWeight(700)"`；`validate_enum_string` 是库内零生产调用的第二校验器。
- **历史裁决与正式规格冲突**：已归档的历史提案曾规定枚举序列化保留小写线格式（如 `"left"`、`"horizontal"`）与部分特例，与成员名唯一契约冲突；现行正式规格 `03-layout-render.md`、`04-widget.md`、`08-tooling.md` 等仍描述逐枚举 `*_to_json`/`json_to_*` 函数与忽略大小写 codegen 回退，必须同步改写为新契约。

目标：在枚举定义处一次性登记映射，全库只有一对泛型 `to_string` / `from_string`；普通枚举字符串恒等于 C++ 成员名，`JSON 字符串值 == to_string == props[].enum`（`props[].default` 存在且为原生默认值时同样属于成员名集合或合法成员名数组）；`from_string` 失败统一返回带零堆分配静态候选提示的 `Result<E>`；`PropCodec`、schema、`codegen`、LSP、测试打印全部由登记元数据投影。alpha 预览阶段按库契约直接替换，不保留 `[[deprecated]]` 别名、旧函数薄封装或兼容解析分支，完整迁移对照写入仓库根 `CHANGELOG.md`。

## 变更内容

### 唯一线格式与概念分层

- **普通单值枚举线串唯一**：字符串等于其 C++ 枚举成员名（精确大小写）。例如 `FontWeight` 用 `"Thin"`…`"Normal"`…`"Bold"`…`"Black"`（枚举底层值仍为 100…900，线串用成员名）；`TextAlign` 用 `"Left"`/`"Center"`/`"Right"` 等成员名；`TextDirection` 成员就是 `"LTR"`/`"RTL"` 两档（`"auto"` 只是未表态方向的 `default_expr` 显示串，不是枚举成员）。`from_string` 只做精确大小写匹配，不折叠大小写、不自动去首尾空白、不解析整数，拒收 `"700"`、`"left"`、`"bold"`、`"horizontal"`、`"auto"` 等一切非成员名输入。
- **概念体系（全部用成员函数 `is_flags()`，不用同名变量常量）**：在 `namespace aurora` 定义 4 个概念（约束表达式以 `requires { EnumTraits<E>::is_flags(); }` 探测，未特化枚举只使约束不满足而不产生硬实例化错误，已实测 `clang++`/`g++`）：
  - `HasEnumTraits<E>`：`std::is_enum_v<E> && requires { EnumTraits<E>::is_flags(); }`；
  - `StringifiableEnum<E>`：`HasEnumTraits<E> && !EnumTraits<E>::is_flags()`；
  - `FlagsEnum<E>`：`HasEnumTraits<E> && EnumTraits<E>::is_flags()`；
  - `StringifiableOrFlagsEnum<E>`：`StringifiableEnum<E> || FlagsEnum<E>`。
  普通未登记 `enum class`、整型、`bool` 均不满足上述枚举概念。
- **`EnumTraits<E>` 元数据接口**：主模板仅前置声明（未特化时不可用于约束之外的操作）；宏或生成器产生的每个显式特化 `template <> struct EnumTraits<T> : detail::EnumTraitsModel<...> {}` 通过继承获得以下公有静态接口与类型别名：
  - `using Entry = EnumEntry<E>;`，其中 `EnumEntry<E>` 含 `std::string_view name;` 与 `E value;`（并定义默认 `operator==`）；
  - `static constexpr auto entries() noexcept -> const std::array<Entry, N> &`：返回指向类级 `inline static constexpr` 表的引用（声明序，元素数 `N` 为该枚举成员数）；
  - `static constexpr auto is_flags() noexcept -> bool`：普通枚举 `false`、flags 枚举 `true`；
  - `static constexpr auto cpp_qualifier() noexcept -> std::string_view`：相对 `aurora` 的 C++ 限定路径（如 `"FontWeight"`、`"webview::WebViewMode"`、`"net::NoProxy::Rule::Kind"`）；
  - `static constexpr auto short_name() noexcept -> std::string_view`：`cpp_qualifier()` 剥去最后一个 `"::"` 及其前缀的扁平类型短名（供 `PropDescriptor.type` / `props[].type` 与 `value_print` 使用）。
  **C++20 实现约束（已实测确认）**：`std::string_view` 含非静态指针成员，不能放进 `std::array` 后作 `const std::array<std::string_view, N>` 结构型 NTTP（双编译器均判 `not a structural type`）；因此内部 `detail::EnumTraitsModel` 用 `FixedString<N>`（公有 `char text[N]` 字符数组的结构体）接收 `#TYPE` 与 `#__VA_ARGS__` 两个字符串字面量 NTTP，用 `auto Values`（实参为 `std::to_array<TYPE>({__VA_ARGS__})` 产生的 `std::array<E, N>`，`std::array` 本身是合法结构型类型）接收枚举值 NTTP，在 `consteval` 辅助函数中切分 `#__VA_ARGS__` 并按最后一个 `"::"` 剥前缀得到成员短名数组；`constexpr` 函数体内不写 `static constexpr` 局部变量（C++23 才允许，`-pedantic-errors` 下报错），成员表一律放在 `EnumTraitsModel` 的类级 `inline static constexpr` 静态成员上。`detail::EnumTraitsModel` 内含 `static_assert(Values.size() == kCount, "EnumTraits name and value count mismatch");`，宏实参被内嵌逗号撑开导致名字段数与值数不等时立即在编译期报出明确错误（已实测）。
- **命名空间与调用约定**：`EnumTraits` 主模板与特化、4 个概念、`to_string`/`from_string` 全放在 `namespace aurora`。由于 C++ ADL 只检索枚举直接所属的最内层命名空间（对 `aurora::asset::AssetKind` 只查 `aurora::asset` 而非外层 `aurora`），跨命名空间枚举统一写限定调用 `aurora::to_string(v)` 与 `aurora::from_string<E>(s)`，模板内部调用也一律写 `aurora::to_string` / `aurora::from_string` 限定名，不依赖 ADL。**库内标识符、宏首参与 `codegen` 默认产物都不以 `au::` 作为前置依赖**（使用者可自由给 `au` 取别名）；`codegen` 默认 `ns_prefix = "aurora"`，使用者显式传 `ns_prefix = "au"` 时由调用方自己负责 `au` 别名有效性。

### 登记宏与头文件落点

- **新公共头 `enum_traits.h`**（完整路径见下方新增文件清单）：仅包含 `<array>`、`<cstddef>`、`<string>`、`<string_view>`、`<type_traits>`、`<vector>` 与 `"aurora/core/result.h"`，严禁包含 `Json` 或 `widget/` 头（满足 `check_core_layer_boundary`）。同步加入伞头 `include/aurora/aurora.h` 与 `tools/check/umbrella_manifest.txt`。
- **两个登记宏**：`AURORA_ENUM_STRINGIFY(TYPE, ...)`（普通枚举）与 `AURORA_ENUM_STRINGIFY_FLAGS(TYPE, ...)`（flags 枚举），宏体不加分号、不打开也不闭合任何命名空间：

  ```cpp
  #define AURORA_ENUM_STRINGIFY(TYPE, ...) \
      template <> struct EnumTraits<TYPE> \
          : detail::EnumTraitsModel<TYPE, false, #TYPE, std::to_array<TYPE>({__VA_ARGS__}), #__VA_ARGS__> {}

  #define AURORA_ENUM_STRINGIFY_FLAGS(TYPE, ...) \
      template <> struct EnumTraits<TYPE> \
          : detail::EnumTraitsModel<TYPE, true, #TYPE, std::to_array<TYPE>({__VA_ARGS__}), #__VA_ARGS__> {}
  ```

  所有成员函数与注释都放在宏外的 `detail::EnumTraitsModel` 基类里，宏本身只展开继承基类的空体特化 `struct`（最简且整洁）。成员名字符串来自 `#__VA_ARGS__` 字符串化后 `consteval` 切分（取每项最后一个 `"::"` 后的子串），枚举值来自同一组 `__VA_ARGS__` 的 `std::to_array<TYPE>({__VA_ARGS__})`——名字与值天然同源同序，数量一致性由 `static_assert` 在编译期兜底。天然支持显式数值枚举与非连续位掩码。
- **统一调用位置与参数格式**（下列调用形态已实测通过 `check_doc_comments.py` 与 `clang-format`）：
  - 宏调用一律位于 **`namespace aurora` 内**：
    - `aurora` 直属枚举：紧跟枚举定义 `};` 之后、仍在当前 `namespace aurora` 块内直接写 `AURORA_ENUM_STRINGIFY(...);`；
    - 子命名空间枚举（如 `aurora::webview::WebViewMode`、`aurora::asset::AssetKind`）与类内公开嵌套枚举（如 `aurora::SvgShape::Kind`）：枚举定义本身不移动、不改嵌套层级，在其所在命名空间块闭合后开启 `namespace aurora { ... }` 写宏调用（同头多个此类枚举可合并在同一个 `namespace aurora` 块中，紧跟在最后那个枚举定义所在块之后，且**先于**本头任何引用它的 `PropCodec` 特化或 `to_string` 使用点）。
  - 宏首参写**相对 `aurora` 的完整限定路径**（即 `cpp_qualifier()` 的值），例如 `FontWeight`、`asset::AssetKind`、`webview::WebViewMode`、`net::NoProxy::Rule::Kind`、`SvgShape::Kind`；后续 `...` 逐项写 `<首参>::<成员名>`（声明序、包含 0 值成员在内的全部成员，如 `FontWeight::Thin`、`webview::WebViewMode::Snapshot`、`SvgShape::Kind::Rect`（已核实 `WebViewMode` 成员为 `Interactive`/`Snapshot`，`SvgShape::Kind` 成员为 `Rect`/`Ellipse`/`Line`/`Polygon`））。调用末尾写分号。
  - 各声明公开枚举的头文件顶部新增 `#include "aurora/core/enum_traits.h"`（core 基础头，包含它不构成循环依赖），确保包含任一枚举头的文件都能直接使用 `aurora::to_string` / `aurora::from_string` 与 `EnumTraits<E>`（例如 `stack.h` 等未包含 `props.h` 的头也能直接用 `EnumTraits` 派生描述符词表）。
- **实例化顺序纪律（已实测）**：非模板类的 `inline` 成员函数体内若直接引用稍后定义的 `PropCodec<E>` 特化，`clang++` 与 `g++` 均报 `explicit specialization after instantiation`（即使 `PropCodec` 主模板已前置定义）。因此定下硬规则：
  1. 每个 `EnumTraits<E>` 特化定义在枚举声明所在头文件内，先于本头一切 `to_string`/`from_string`/`PropCodec` 使用点；
  2. 手写控件的类内 `inline` `serialize_props`/`deserialize_props` **直接调用 `aurora::to_string` / `aurora::from_string` 与 `Diagnostics::degraded`**（或调用下文在 `widget.h` 定义的 `detail::read_enum_prop` 模板读助手），**不在类内 `inline` 函数中调用 `PropCodec<E>`**，从而彻底避免控件头之间的包含顺序与实例化时机耦合。

`enum_traits.h` 完整实现骨架如下（提案编写阶段已在隔离目录放入含 `ErrorCode`/`Result`/`make_error_static_hint` 声明与计数桩的替代 `result.h`，对该骨架连同测试调用头一起执行仓库 `.clang-format`（`ColumnLimit: 120`）格式化并通过 `clang-format --dry-run --Werror` 幂等检查、`python tools/check/check_doc_comments.py` 零 finding、以及 `clang++` 与 `g++` 的 `-std=c++20 -pedantic-errors -Wall -Wextra -Werror` 编译与运行断言，含真实 102 成员 `KeyCode` 改名后模拟宏登记的逐成员往返测试全部通过）：

```cpp
#pragma once

#include <array>
#include <cstddef>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

#include "aurora/core/result.h"

namespace aurora {

/// @brief Single enum member name and value pair.
/// @tparam E Scoped enumeration type.
template <typename E>
struct EnumEntry {
    std::string_view name;  ///< Exact C++ member identifier spelling.
    E value;  ///< Declared enumerator value.
    bool operator==(const EnumEntry &) const = default;
};

/// @brief Enum string traits primary template (specialized via registration macros).
/// @tparam E Scoped enumeration type.
template <typename E>
struct EnumTraits;

namespace detail {

/// @brief Structural string literal wrapper usable as a C++20 non-type template parameter.
/// @tparam N Character array length including trailing null terminator.
template <std::size_t N>
struct FixedString {
    char text[N]{};  ///< Null-terminated string contents.
    constexpr FixedString() = default;
    consteval FixedString(const char (&s)[N]) {
        for (std::size_t i = 0; i < N; ++i) {
            text[i] = s[i];
        }
    }
    constexpr bool operator==(const FixedString &) const = default;
    /// @brief View of the string contents without the trailing null character.
    /// @return String view over text.
    [[nodiscard]] constexpr auto view() const noexcept -> std::string_view { return std::string_view{text, N - 1}; }
};

/// @brief Count non-empty comma-separated tokens in a stringized list.
/// @param list Stringized macro argument list.
/// @return Token count after ignoring whitespace around commas.
[[nodiscard]] consteval auto count_tokens(std::string_view list) noexcept -> std::size_t {
    std::size_t n = 0;
    bool active = false;
    for (const char c : list) {
        if (c == ',') {
            if (active) {
                ++n;
                active = false;
            }
        } else if (c != ' ' && c != '\t' && c != '\n' && c != '\r') {
            active = true;
        }
    }
    if (active) {
        ++n;
    }
    return n;
}

/// @brief Extract unqualified member names from a stringized list into a fixed array.
/// @tparam N Token count.
/// @param list Stringized list of member names (each optionally prefixed with Scope::).
/// @return Array of trimmed unqualified identifiers.
template <std::size_t N>
[[nodiscard]] consteval auto parse_names(std::string_view list) -> std::array<std::string_view, N> {
    std::array<std::string_view, N> out{};
    std::size_t idx = 0;
    std::size_t start = 0;
    auto push_token = [&](std::size_t end) consteval -> void {
        while (start < end &&
               (list[start] == ' ' || list[start] == '\t' || list[start] == '\n' || list[start] == '\r')) {
            ++start;
        }
        while (end > start &&
               (list[end - 1] == ' ' || list[end - 1] == '\t' || list[end - 1] == '\n' || list[end - 1] == '\r')) {
            --end;
        }
        std::string_view tok = list.substr(start, end - start);
        if (const auto sep = tok.rfind("::"); sep != std::string_view::npos) {
            tok.remove_prefix(sep + 2);
        }
        if (idx < N) {
            out[idx++] = tok;
        }
    };
    for (std::size_t i = 0; i < list.size(); ++i) {
        if (list[i] == ',') {
            push_token(i);
            start = i + 1;
        }
    }
    push_token(list.size());
    return out;
}

/// @brief Reusable constexpr implementation backing each specialized EnumTraits.
/// @tparam E Scoped enumeration type.
/// @tparam IsFlags True for bitwise flag enums, false for single-value enums.
/// @tparam Qual Relative-to-aurora C++ qualifier literal (e.g. "FontWeight").
/// @tparam Values std::array of enumerator values in declaration order.
/// @tparam Raw Stringized raw argument list holding names in matching order.
template <typename E, bool IsFlags, FixedString Qual, auto Values, FixedString Raw>
struct EnumTraitsModel {
    using Entry = EnumEntry<E>;

    /// @brief Number of declared members in the registration list.
    static constexpr std::size_t kCount = detail::count_tokens(Raw.view());

    /// @brief Unqualified member names in declaration order.
    inline static constexpr auto kNames = detail::parse_names<kCount>(Raw.view());

    static_assert(Values.size() == kCount, "EnumTraits name and value count mismatch");

    /// @brief Entry table pairing member names with enumerator values.
    inline static constexpr std::array<Entry, kCount> kTable = [] {
        std::array<Entry, kCount> arr{};
        for (std::size_t i = 0; i < kCount; ++i) {
            arr[i] = Entry{kNames[i], Values[i]};
        }
        return arr;
    }();

    /// @brief Ordered table of all declared members (name and value).
    /// @return Reference to static constexpr entry table.
    [[nodiscard]] static constexpr auto entries() noexcept -> const std::array<Entry, kCount> & { return kTable; }

    /// @brief Whether this enum is a bitwise flag combination enum.
    /// @return True for flags enums, false otherwise.
    [[nodiscard]] static constexpr auto is_flags() noexcept -> bool { return IsFlags; }

    /// @brief Enum type qualifier path relative to namespace aurora.
    /// @return Stringized first macro argument (e.g. "webview::WebViewMode").
    [[nodiscard]] static constexpr auto cpp_qualifier() noexcept -> std::string_view { return Qual.view(); }

    /// @brief Flat enum short name used for props[].type (last segment of cpp_qualifier).
    /// @return Unqualified type name view.
    [[nodiscard]] static constexpr auto short_name() noexcept -> std::string_view {
        constexpr std::string_view q = Qual.view();
        const auto sep = q.rfind("::");
        return sep == std::string_view::npos ? q : q.substr(sep + 2);
    }
};

/// @brief Storage size (including trailing NUL) of the candidate-list hint for enum E.
/// @tparam E Registered enum type.
/// @return Total characters reserved in the static hint buffer.
template <typename E>
[[nodiscard]] consteval auto hint_storage_size() noexcept -> std::size_t {
    const auto &tbl = EnumTraits<E>::entries();
    std::size_t n = std::string_view{"Expected one of: "}.size() + 1;
    for (std::size_t i = 0; i < tbl.size(); ++i) {
        n += tbl[i].name.size() + (i == 0 ? 0 : 2);
    }
    return n;
}

/// @brief Build the static candidate-list hint literal for enum E.
/// @tparam E Registered enum type.
/// @tparam M Storage size in characters including trailing NUL.
template <typename E, std::size_t M>
[[nodiscard]] consteval auto make_hint_literal() noexcept -> FixedString<M> {
    FixedString<M> out{};
    constexpr std::string_view prefix = "Expected one of: ";
    const auto &tbl = EnumTraits<E>::entries();
    std::size_t pos = 0;
    for (const char ch : prefix) {
        out.text[pos++] = ch;
    }
    for (std::size_t i = 0; i < tbl.size(); ++i) {
        if (i != 0) {
            out.text[pos++] = ',';
            out.text[pos++] = ' ';
        }
        for (const char ch : tbl[i].name) {
            out.text[pos++] = ch;
        }
    }
    out.text[pos] = '\0';
    return out;
}

/// @brief Compile-time candidate hint literal for enum E (static storage duration).
/// @tparam E Registered enum type.
template <typename E>
inline constexpr auto kEnumHint = make_hint_literal<E, hint_storage_size<E>()>();

/// @brief Return the static candidate-list hint view for enum E.
/// @tparam E Registered enum type.
/// @return String view over static storage hint text (never dangles).
template <typename E>
[[nodiscard]] constexpr auto enum_hint_view() noexcept -> std::string_view {
    return kEnumHint<E>.view();
}

/// @brief Return all declared member short names for PropCodec / schema projection.
/// @tparam E Registered enum type.
/// @return Vector of member short names in declaration order.
template <typename E>
[[nodiscard]] auto enum_names_list() -> std::vector<std::string_view> {
    std::vector<std::string_view> out;
    out.reserve(EnumTraits<E>::entries().size());
    for (const auto &entry : EnumTraits<E>::entries()) {
        out.push_back(entry.name);
    }
    return out;
}

/// @brief Return all declared member short names as owning strings for PropDescriptor::enum_values.
/// @tparam E Registered enum type.
/// @return Vector of owning member name strings in declaration order.
template <typename E>
[[nodiscard]] auto enum_name_strings() -> std::vector<std::string> {
    std::vector<std::string> out;
    out.reserve(EnumTraits<E>::entries().size());
    for (const auto &entry : EnumTraits<E>::entries()) {
        out.emplace_back(entry.name);
    }
    return out;
}

/// @brief Trim ASCII spaces and tabs from both ends of a string view.
/// @param s Input string view.
/// @return Trimmed view into s.
[[nodiscard]] constexpr auto trim_space_tab(std::string_view s) noexcept -> std::string_view {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t')) {
        s.remove_prefix(1);
    }
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t')) {
        s.remove_suffix(1);
    }
    return s;
}

}  // namespace detail

/// @brief Concept for scoped enum types with a completed EnumTraits specialization.
/// @tparam E Candidate enumeration type.
template <typename E>
concept HasEnumTraits = std::is_enum_v<E> && requires { EnumTraits<E>::is_flags(); };

/// @brief Concept for registered single-value enums.
/// @tparam E Candidate enumeration type.
template <typename E>
concept StringifiableEnum = HasEnumTraits<E> && !EnumTraits<E>::is_flags();

/// @brief Concept for registered bitwise flags enums.
/// @tparam E Candidate enumeration type.
template <typename E>
concept FlagsEnum = HasEnumTraits<E> && EnumTraits<E>::is_flags();

/// @brief Concept for any registered enum handled by from_string.
/// @tparam E Candidate enumeration type.
template <typename E>
concept StringifiableOrFlagsEnum = StringifiableEnum<E> || FlagsEnum<E>;

/// @brief Convert a registered single-value enum to its exact C++ member name.
/// @tparam E Registered single-value enum type.
/// @param v Enumerator value.
/// @return Member name view, or empty string_view if v is not a declared enumerator.
template <StringifiableEnum E>
[[nodiscard]] constexpr auto to_string(E v) noexcept -> std::string_view {
    for (const auto &entry : EnumTraits<E>::entries()) {
        if (entry.value == v) {
            return entry.name;
        }
    }
    return {};
}

/// @brief Convert a registered flags enum to "None" or "A | B" member names.
/// @tparam E Registered flags enum type.
/// @param v Bitwise flag value.
/// @return Joined names, or empty std::string if v has unknown dirty bits.
template <FlagsEnum E>
[[nodiscard]] inline auto to_string(E v) -> std::string {
    using U = std::underlying_type_t<E>;
    const U bits = static_cast<U>(v);
    if (bits == 0) {
        for (const auto &entry : EnumTraits<E>::entries()) {
            if (static_cast<U>(entry.value) == 0) {
                return std::string{entry.name};
            }
        }
        return {};
    }
    U mask = 0;
    for (const auto &entry : EnumTraits<E>::entries()) {
        const U m = static_cast<U>(entry.value);
        if (m != 0) {
            mask |= m;
        }
    }
    if ((bits & ~mask) != 0) {
        return {};
    }
    std::string out;
    for (const auto &entry : EnumTraits<E>::entries()) {
        const U m = static_cast<U>(entry.value);
        if (m != 0 && (bits & m) == m) {
            if (!out.empty()) {
                out += " | ";
            }
            out.append(entry.name.data(), entry.name.size());
        }
    }
    return out;
}

/// @brief Parse a single-value or flags enum string using exact member names.
/// @tparam E Registered enum type (StringifiableOrFlagsEnum).
/// @param s Candidate string.
/// @return Parsed enum value, or GeneralInvalidEnumValue with static candidate hint.
template <StringifiableOrFlagsEnum E>
[[nodiscard]] inline auto from_string(std::string_view s) -> Result<E> {
    using U = std::underlying_type_t<E>;
    auto fail = []() -> Result<E> {
        return make_error_static_hint(ErrorCode::GeneralInvalidEnumValue, detail::enum_hint_view<E>());
    };
    if constexpr (StringifiableEnum<E>) {
        for (const auto &entry : EnumTraits<E>::entries()) {
            if (entry.name == s) {
                return entry.value;
            }
        }
        return fail();
    } else {
        if (s.empty()) {
            return fail();
        }
        U acc = 0;
        std::size_t pos = 0;
        for (;;) {
            const std::size_t bar = s.find('|', pos);
            const std::size_t end = (bar == std::string_view::npos) ? s.size() : bar;
            const std::string_view seg = detail::trim_space_tab(s.substr(pos, end - pos));
            if (seg.empty()) {
                return fail();
            }
            const EnumEntry<E> *hit = nullptr;
            for (const auto &entry : EnumTraits<E>::entries()) {
                if (entry.name == seg) {
                    hit = &entry;
                    break;
                }
            }
            if (hit == nullptr) {
                return fail();
            }
            const U m = static_cast<U>(hit->value);
            if (m == 0) {
                if (pos != 0 || bar != std::string_view::npos) {
                    return fail();
                }
                return hit->value;
            }
            acc |= m;
            if (bar == std::string_view::npos) {
                break;
            }
            pos = bar + 1;
        }
        return static_cast<E>(acc);
    }
}

/// @brief Register member names and values of a single-value enum beside its declaration.
/// @param TYPE Enum type path relative to namespace aurora.
/// @param ... Enumerators in declaration order (e.g. FontWeight::Thin).
#define AURORA_ENUM_STRINGIFY(TYPE, ...) \
    template <>                          \
    struct EnumTraits<TYPE>              \
        : detail::EnumTraitsModel<TYPE, false, #TYPE, std::to_array<TYPE>({__VA_ARGS__}), #__VA_ARGS__> {}

/// @brief Register member names and values of a flags enum beside its declaration.
/// @param TYPE Flags enum type path relative to namespace aurora.
/// @param ... Flag enumerators in declaration order.
#define AURORA_ENUM_STRINGIFY_FLAGS(TYPE, ...) \
    template <>                                \
    struct EnumTraits<TYPE>                    \
        : detail::EnumTraitsModel<TYPE, true, #TYPE, std::to_array<TYPE>({__VA_ARGS__}), #__VA_ARGS__> {}

}  // namespace aurora
```

补充说明：`enum_hint_view<E>()` 返回的 `std::string_view` 指向变量模板 `kEnumHint<E>`（`inline constexpr` 变量模板，具有静态存储期且由 `consteval` 函数初始化，无运行期动态初始化、无堆分配）；其文本精确为 `"Expected one of: " + 全部成员短名以 ", " 连接`（如 `FontWeight` 精确为 `"Expected one of: Thin, ExtraLight, Light, Normal, Medium, SemiBold, Bold, ExtraBold, Black"`，已核对 `FontWeight` 声明序恰为 `Thin, ExtraLight, Light, Normal, Medium, SemiBold, Bold, ExtraBold, Black`）。`enum_names_list<E>()`（`std::vector<std::string_view>`）供 `detail::EnumPropCodec<E>::enum_names()` 返回；`enum_name_strings<E>()`（`std::vector<std::string>`）供手写 `PropDescriptor.enum_values` 直接填充使用。

### 全量登记范围与特例

- **精确总账（对当前 `include/aurora` 做字符级词法、命名空间与访问区解析核实）**：全库共 **167 个 `enum class`** = **163 个手写枚举 + 4 个已生成的错误码枚举**（位于 `include/aurora/core/error_codes.gen.h`）。按外部可命名性精确划分为：
  - **154 个公开可外部命名枚举（全部登记 `EnumTraits`）** = **150 个手写公开枚举**（声明在 **90 个手写公共头**中）+ **4 个生成公开枚举**（`ErrorCode`、`ErrorDomain`、`ErrorKind`、`ErrorSeverity`）；
  - **13 个非公开枚举（不登记，写入脚本显式豁免清单并逐一枚举理由）**：7 个访问受限的嵌套枚举 + 6 个位于 `detail` 命名空间段的枚举。
- **4 个生成枚举**：由 `cmake/aurora_gen_error_codes.cmake` 在 configure 阶段生成 `include/aurora/core/enum_traits.gen.h`，其中**直接发射** 4 份 `EnumTraits` 显式特化（继承 `detail::EnumTraitsModel<...>`，参数用 `FixedString` 字面量与 `std::to_array` 枚举值列表，不调用可变参宏以避开 MSVC 传统预处理器实参上限）；`enum_traits.gen.h` 顶部含 `#include "aurora/core/enum_traits.h"` 与 `#include "aurora/core/error_codes.h"`，4 个错误枚举定义仍在 `error_codes.gen.h`。`is_flags()` 全为 `false`，`cpp_qualifier()` 分别为 `"ErrorCode"`、`"ErrorDomain"`、`"ErrorKind"`、`"ErrorSeverity"`；成员名取各错误码表 `ident` 名称列（与成员短名完全一致）。
- **13 个豁免枚举精确清单**（同时内建进 `check_enum_traits_sync.py`，以「枚举相对 `aurora` 的完整路径 + 所在头」为键比对，多豁免一个或少豁免一个都报错，绝不写开放式动态白名单）：

  | 相对 `aurora` 的完整路径（`cpp_qualifier` 口径） | 所在头文件 | 豁免理由 |
  |---|---|---|
  | `SpringSimulation::Regime` | `include/aurora/animation/spring.h` | 位于 `private` 成员区，外部不可命名 |
  | `TimelineSpec::Kind` | `include/aurora/animation/timeline.h` | 位于 `private` 成员区，外部不可命名 |
  | `AudioParam::EventKind` | `include/aurora/media/audio.h` | 位于 `private` 成员区，外部不可命名 |
  | `AudioContext::GraphCommand::Kind` | `include/aurora/media/audio.h` | 外层 `GraphCommand` 位于 `AudioContext` 的 `private` 区，外部不可命名（`Kind` 自身虽在 `GraphCommand` 的 `public` 区也不可及） |
  | `Modifier::TransformOpKind` | `include/aurora/modifier/modifier.h` | 位于 `private` 成员区，外部不可命名 |
  | `net::http::MultipartWriter::Stage` | `include/aurora/net/http_multipart.h` | 位于 `private` 成员区，外部不可命名 |
  | `ReorderableList::DragState` | `include/aurora/widget/reorderable_list.h` | 位于 `private` 成员区，外部不可命名 |
  | `detail::SimdLevel` | `include/aurora/render/detail/painter_simd.h` | 位于 `aurora::detail` 命名空间内部实现细节 |
  | `detail::ContrastTier` | `include/aurora/theming/detail/contrast_audit.h` | 位于 `aurora::detail` 命名空间内部实现细节 |
  | `detail::ScrollbarAxis` | `include/aurora/widget/detail/scrollbar.h` | 位于 `aurora::detail` 命名空间内部实现细节 |
  | `detail::ScrollbarPointerAction` | `include/aurora/widget/detail/scrollbar.h` | 位于 `aurora::detail` 命名空间内部实现细节 |
  | `detail::SourceNode::NodeRole` | `include/aurora/state/detail/reactor.h` | 外层 `SourceNode` 位于 `aurora::detail` 命名空间内部 |
  | `render::detail::LineBreakClass` | `include/aurora/render/line_break.h` | 位于 `aurora::render::detail` 命名空间内部实现细节 |

  脚本在 `include/` 与 `src/` 范围内核实这 13 个路径确实零 `EnumTraits` 特化（不在 `namespace aurora` 给它们特化 `EnumTraits`），且其余扫描到的每个公开 `enum class` 都有且仅有一处 `AURORA_ENUM_STRINGIFY`/`AURORA_ENUM_STRINGIFY_FLAGS` 宏登记或生成模板特化标记，成员序列完全一致。

- **15 个公开类内嵌套枚举精确清单**（宏首参/`cpp_qualifier()` 为下表完整相对 `aurora` 路径，`short_name()` 为最后一段）：
  1. `SvgShape::Kind`（`short_name()` = `"Kind"`）
  2. `icon::IconData::Kind`（`short_name()` = `"Kind"`）
  3. `image::ImageSource::Kind`（`short_name()` = `"Kind"`）
  4. `ModifierNode::Kind`（`short_name()` = `"Kind"`）
  5. `ModifierNode::PaintKind`（`short_name()` = `"PaintKind"`）
  6. `GradientBackground::Type`（`short_name()` = `"Type"`）
  7. `TransformNode::Operation`（`short_name()` = `"Operation"`）
  8. `HeroRegistry::CaptureMode`（`short_name()` = `"CaptureMode"`）
  9. `net::NoProxy::Rule::Kind`（二级类内嵌套，`short_name()` = `"Kind"`）
  10. `ScrollBenchHarness::Result::SettleReason`（二级类内嵌套，`short_name()` = `"SettleReason"`）
  11. `render::GlyphAtlas::Mode`（`short_name()` = `"Mode"`）
  12. `rhi::WgpuRhiOptions::Backend`（`short_name()` = `"Backend"`）
  13. `rhi::WgpuRhiOptions::LinuxHost`（`short_name()` = `"LinuxHost"`）
  14. `storage::StorageChange::Operation`（`short_name()` = `"Operation"`）
  15. `GlfwSurface::RenderMode`（`short_name()` = `"RenderMode"`）

- **条件编译守卫**：154 个公开枚举中位于 `#if` 条件编译块内的恰好只有 `rhi::WgpuRhiOptions::Backend` 和 `rhi::WgpuRhiOptions::LinuxHost` 两个（包在 `#ifdef AURORA_BACKEND_GPU_WGPU` 内）。它们的 `AURORA_ENUM_STRINGIFY` 宏调用**写在同一个 `#ifdef AURORA_BACKEND_GPU_WGPU` 条件块内**（紧跟各自枚举定义所在作用域闭合后的 `namespace aurora` 中）：纯 Python 静态门禁不运行 C 预处理器，可同时看到枚举与宏登记从而照常闭合；C++ 编译时未启用 wgpu 则枚举与特化同时缺席。单测中针对这两个类型的用例用同名 `#ifdef AURORA_BACKEND_GPU_WGPU` 保护。
- **唯一性与重名口径（精确区分三个键域）**：
  - `cpp_qualifier()`（即 `rel` 相对路径）在 154 个公开枚举中 **154/154 两两唯一**，由 `check_enum_traits_sync.py` 静态断言。
  - `known_enums` 策展键（52 个）与 `aurora_api.json` 顶层 `enums[].name` 由 `std::map`/生成器键唯一性保证唯一，且每个键都等于其所映射真实枚举的 `short_name()`。
  - `props[].type`（扁平 `short_name()`）**只在拥有 `PropCodec` 的属性枚举类型域内要求唯一解析**：22 个 `PropCodec` 枚举类型的 `short_name()` 两两互不相同（清单见后文 `PropCodec` 小节，脚本断言其集合大小恰为 22），因此 `props[].type` 在枚举属性域内可无歧义解析。
  - 154 个公开枚举的短名（`name`）本身**不要求全库唯一**：`json::Type` 改名为 `aurora::JsonType` 后，剩余公开短名重名**只有** `Kind`×5（`SvgShape::Kind`、`icon::IconData::Kind`、`image::ImageSource::Kind`、`ModifierNode::Kind`、`net::NoProxy::Rule::Kind`）与 `Operation`×2（`TransformNode::Operation`、`storage::StorageChange::Operation`），共 7 个枚举；这 7 个枚举既不进入 `known_enums` 键也不作为任何 `props[].type` 值（`"Kind"`/`"Operation"` 均不在 22 个属性枚举短名内），因此扁平键域内无碰撞。
- **`KeyCode` 成员标识符改名与登记根治**（彻底替代「从 `key_name_switch` 派生 `entries()`」的原设想）：
  - **为什么不从 `key_name_switch` 派生**：`include/aurora/event/keycode.h` 的 `KeyCode` 共 **102 个成员**（`Unknown = 0`，数值递增但有空洞，最大 `Insert = 123`）；`detail::key_name_switch` 虽有 102 个 `case`，但 **`case` 顺序不等于枚举声明序**（如 `KP_Insert` 排在 `Insert` 前），且 **`KeyCode::D0`–`KeyCode::D9` 返回的字符串是 `"0"`–`"9"`**（不是成员名 `D0`–`D9`）。因此从 `key_name_switch` 派生会产出错误成员名 `"0"` 和错误顺序，`key_name(k)` 与 `to_string(k)` 在数字键上也不可能全等——该派生思路明确废弃。
  - **23 个小键盘成员标识符改名（根治 `check_naming_conventions` 23 项违规，零豁免）**：将 23 个成员标识符的前缀 `KP_` 机械替换为 `Keypad`（成员数 23 个，全部列出），**底层枚举数值完全不变**；`key_name_switch` 中对应的 23 个 `case` 标签同步改为新成员标识符，但其 **`return` 的字符串字面量保持 `"KP_Insert"`、`"KP_0"` 等原值不动**：
    - 导航与编辑：`KP_Insert→KeypadInsert`、`KP_Delete→KeypadDelete`、`KP_Begin→KeypadBegin`、`KP_End→KeypadEnd`、`KP_Home→KeypadHome`、`KP_Prior→KeypadPrior`、`KP_Next→KeypadNext`；
    - 四则运算与小数点/分隔符：`KP_Add→KeypadAdd`、`KP_Subtract→KeypadSubtract`、`KP_Multiply→KeypadMultiply`、`KP_Divide→KeypadDivide`、`KP_Decimal→KeypadDecimal`、`KP_Separator→KeypadSeparator`；
    - 小键盘数字：`KP_0→Keypad0`、`KP_1→Keypad1`、`KP_2→Keypad2`、`KP_3→Keypad3`、`KP_4→Keypad4`、`KP_5→Keypad5`、`KP_6→Keypad6`、`KP_7→Keypad7`、`KP_8→Keypad8`、`KP_9→Keypad9`。
  - **引用更新精确范围**：全仓引用这些旧标识符的代码与测试共涉及以下 14 个文件（已用整词匹配核实）：`include/aurora/event/keycode.h`、`include/aurora/event/event.h`、`src/aurora/window/detail/glfw_keymap.h`、`src/aurora/window/detail/win32_keymap.h`、`src/aurora/window/detail/win32_modifiers.h`、`src/aurora/window/detail/macos_keymap.h`、`src/aurora/window/keysym_map.h`、`src/aurora/app/os_hotkey.cpp`、`tests/unit/utest_glfw_keymap.cpp`、`tests/unit/utest_keycode.cpp`、`tests/unit/utest_keysym_map.cpp`、`tests/unit/utest_win32_modifiers.cpp`、`tests/unit/utest_event.cpp`、`tests/unit/utest_macos_keymap.cpp`。替换采用 23 个完整旧标识符的整词正则 `\b(?:KP_Insert|...|KP_9)\b`（落地按全部 23 个名字列出完整交替项），**严禁裸替换子串 `KP_`**（`keycode.h` 注释与字符串字面量里大量含 `KP_` 文本，`"KP_*"` 字符串与快捷键线名字面量一律保留不动）。同步更新 `keycode.h` 文件头与枚举注释中把 `KP_*` 当作成员标识符前缀的描述（区分「枚举成员标识符前缀 `Keypad`」与「快捷键显示线串前缀 `KP_`」）。
  - **统一宏登记 102 项**：23 个成员改名后，`KeyCode` 全部 102 个成员标识符均符合 `PASCAL_RE`（改名后与 `A`/`Z`/`D0`/`Insert` 等合并无重名，`Keypad0`–`Keypad9` 与 `D0`–`D9` 是不同成员名且底层值也不同）。在 `namespace aurora` 内紧跟 `KeyCode` 枚举定义后调用 `AURORA_ENUM_STRINGIFY(KeyCode, KeyCode::Unknown, ..., KeyCode::KeypadInsert, ..., KeyCode::Insert);` 完整列出 102 个成员（共 103 个宏实参 < MSVC 传统预处理器 127 上限；102 项多行宏调用经 `clang-format` 与 `check_doc_comments` 实测零 finding，`clang++`/`g++` 逐成员往返 102/102 通过）。刷新 `aurora_api.json` 后 `KeyCode` 的 102 个成员名全部通过 `check_naming_conventions.py`。
  - **领域快捷键名与成员名严格分工**（源码已核实 `key_name` 查 `AURORA_KEY_NAME_TABLE_SIZE` 定容表、`key_code_from_name` 遍历 `0..AURORA_KEY_NAME_TABLE_SIZE-1` 比对 `key_name(code)` 且显式跳过 `"Unknown"`）：
    - `aurora::to_string(k)` / `aurora::from_string<KeyCode>(s)`：走 C++ 成员名线格式——`to_string(KeyCode::D0) == "D0"`、`to_string(KeyCode::KeypadInsert) == "KeypadInsert"`、`from_string<KeyCode>("D0")` 成功、`from_string<KeyCode>("0")` 失败、`from_string<KeyCode>("KeypadInsert")` 成功、`from_string<KeyCode>("KP_Insert")` 失败、`from_string<KeyCode>("Unknown")` 返回 `KeyCode::Unknown`；
    - `key_name(k)` / `key_code_from_name(name)`：保留原名、原签名（`key_name` 返回 `const char *`，`key_code_from_name` 返回 `std::optional<KeyCode>`）与原快捷键显示线格式——`key_name(KeyCode::D0) == "0"`、`key_name(KeyCode::KeypadInsert) == "KP_Insert"`、`key_code_from_name("KP_Insert")` 返回改名后的同一逻辑键值 `KeyCode::KeypadInsert`、`key_code_from_name("0")` 返回 `KeyCode::D0`、`key_code_from_name("KeypadInsert")` 返回 `std::nullopt`、`key_code_from_name("Unknown")` 返回 `std::nullopt`（快捷键语义中 `Unknown` 表示未绑定）。

### 泛型 `to_string` 与 `from_string` 契约

- **签名**（全库各一对函数模板，全部 `inline` 头内定义于 `enum_traits.h`）：
  - `template <StringifiableEnum E> [[nodiscard]] constexpr auto to_string(E v) noexcept -> std::string_view;`
  - `template <FlagsEnum E> [[nodiscard]] inline auto to_string(E v) -> std::string;`（拼接 `std::string` 涉及动态内存分配，不标 `noexcept`、不标 `constexpr`）
  - `template <StringifiableOrFlagsEnum E> [[nodiscard]] inline auto from_string(std::string_view s) -> Result<E>;`（非 `constexpr`、不标 `noexcept`；调用方显式写 `from_string<E>(s)`）
  调用方若需要 `std::string` 版本，自行 `std::string{aurora::to_string(v)}` 包装（普通枚举显式构造）或直接使用返回的 `std::string`（flags）；不额外暴露第二组同名重载。
- **普通枚举行为**：`to_string` 在 `entries()` 中按值线性扫描匹配，命中返回静态字面量 `string_view`（静态存储期，无悬垂风险，可 `constexpr` 求值——已 `static_assert` 验证 `to_string` 可用于编译期常量表达式）；未命中（含强转越界值）返回空 `string_view` `""`，`noexcept`、零副作用零分配。`from_string(s)` 精确匹配 `entries()[i].name`，命中返回 `Result<E>` 成功值（`Result(T)` 隐式构造）；未命中（含空输入 `""`）直接 `return make_error_static_hint(ErrorCode::GeneralInvalidEnumValue, detail::enum_hint_view<E>());`，利用 `Result(Error)` 非 explicit 隐式构造函数（已在 `result.h` 核实）转成失败 `Result<E>`。
- **不逐枚举生成非模板重载**：全库不生成 `to_string(FontWeight)` 等 167 个非模板函数，只存在上述泛型模板。仓内现有的**所有**非模板枚举 `to_string`（包括错误码生成器发射的 4 个）要么删除并由泛型模板接管，要么改名成带领域语义的非 `to_string` 函数（见「既有 `to_string` 收编、领域线名分离与静默捕获防护」一节），绝不留同名非模板 `to_string` 遮蔽泛型模板。

### flags 枚举字符串与 JSON 语义

- **4 个 flags 枚举精确成员**（定义处用 `AURORA_ENUM_STRINGIFY_FLAGS` 登记，`is_flags()` 返回 `true`；已逐一核实成员列表与底层值，四者零值成员都叫 `None = 0`，其余每个非零成员都是互不重叠的 `1U << nU` 单比特掩码、没有复合值枚举项）：
  - `TextDecoration`（`include/aurora/core/enums.h`）：`None`、`Underline`、`Overline`、`LineThrough`（4 个）；
  - `ClipboardEventKind`（`include/aurora/app/clipboard.h`）：`None`、`ContentChanged`、`OwnershipLost`（3 个）；
  - `AccessibilityAction`（`include/aurora/core/accessibility.h`）：`None`、`Focus`、`Click`、`Value`、`Select`、`Invoke`、`Toggle`、`ScrollUp`、`ScrollDown`、`ScrollLeft`、`ScrollRight`、`ScrollIntoView`（12 个）；
  - `ModifierKey`（`include/aurora/event/event.h`）：`None`、`Shift`、`Control`、`Alt`、`Meta`、`NumLock`（6 个）。

  在 `utest_enum_traits.cpp` 中固定断言「每个非零成员值都是 2 的幂（单比特位）」这一前置契约，保证 `" | "` 分解与拼回双向唯一无歧义；未来若给 flags 枚举添加复合值成员将先被该测试拦截并要求显式设计，不会悄悄破坏分解规则。
- **字符串形态**：
  - `to_string`（flags）：值为 `0` 时在 `entries()` 中查找底层值为 `0` 的成员并返回其 `name`（对当前 4 个 flags 即 `"None"`；若某 flags 枚举无零值成员且传入 `0` 则返回 `""`）；非零时计算所有非零成员值的按位或 `mask` 作为已知位掩码，若 `(bits & ~mask) != 0` 返回空 `std::string`（含未被单成员覆盖的脏位）；否则按声明序挑出非零且 `(bits & m) == m` 的成员，用 `" | "` 连接（如 `"Underline | LineThrough"`）。骨架中 `to_string`（flags）为普通 `inline` 函数，不标 `constexpr`（内部使用 `std::string out` 动态拼接）。
  - `from_string`（flags）：若 `s` 为空串立即失败；否则按 `'|'` 分段，去掉每段首尾 ASCII 空格与制表符（`' '` 与 `'\t'`，由骨架 `detail::trim_space_tab` 实现）后必须非空且精确等于 `entries()` 中某成员的 `name`（不折叠大小写）；**0 值成员名（`"None"`）只允许作为唯一一段出现**（段首位置 `pos == 0` 且其后无 `'|'`，否则立即失败）。其余非零段成员值按位或累加合并；重复写同一成员（如 `"Underline | Underline"`）幂等合法。空输入 `""`、全空白 `"   "`、空段（`"A || B"`、`"|A"`、`"A |"`）、未知段、`"None | Underline"`、`"Underline | None"` 一律返回 `GeneralInvalidEnumValue` 失败。
- **JSON 形态与属性校验**（`PropCodec<E>` 的 flags 分支）：**注意字符串语义与 JSON 语义不同**——`aurora::to_string(flags)` 给的是 `"A | B"` 文本形式，而 flags 的**属性 JSON** 给的是**成员名数组**，二者不可混用（所以 `text_decoration_to_json` 等 flags JSON 转换调用点必须迁到 `PropCodec<E>::to_json`，不能拿 `Json{std::string{to_string(v)}}` 替换）：
  - `to_json(v)`：值为 `0` → JSON 数组 `["None"]`；非零无脏位 → 声明序启用成员名的 JSON 字符串数组（如 `["Underline","LineThrough"]`）；含脏位 → 返回空数组 `[]`（`validate` 拒收 `[]`，不会把非法内部位伪装成合法值）。`TextDecoration` 原有 `text_decoration_to_json` 本来输出的就是成员名数组，本批保持其 JSON 值类型为数组不变，只修 `PropCodec` 元数据与校验严格性。
  - `validate(const Json &j, const PropDescriptor &)` → `Result<E>`（`desc` 形参枚举分支不使用上下界约束，可省略形参名或标 `[[maybe_unused]]`）：**只接受非空 JSON 字符串数组**（首行检查 `!j.is_array()` 立即失败，再取数组长度，空数组立即失败）；逐元素要求 `elem.is_string()` 且其字符串值精确等于 `EnumTraits` 里某一个成员短名（**逐元素直接比对 `entries()[i].name`，绝不调用支持 `"A | B"` 组合的 `from_string`**，故 `["Underline | LineThrough"]` 拒收）；`0` 值成员名 `"None"` 只允许数组长度为 1 时单独出现（`["None"]` → `0` 值；`["None","Underline"]` 与 `["Underline","None"]` 均拒收）；`[]`、单个 JSON 字符串 `"Underline"`、非字符串元素、未知成员名元素全部返回失败 `Result<E>`（带 `enum_hint_view<E>()` 静态候选 hint）。重复单成员数组（如 `["Underline","Underline"]`）与字符串口径一致按位或幂等合法。
  - `PropCodec<E>::enum_names()` 返回全部声明成员短名（如 `TextDecoration` 的 `{"None","Underline","Overline","LineThrough"}` 4 个单成员名，不含组合串），`json_text()` 返回 `"array"`，`PropDescriptor.flags` 投影为 `true`。
  - 词表不变量区分：单值枚举 `set(props[].enum) == {s | aurora::from_string<E>(s) 成功}`；flags 枚举 `props[].enum` 是单成员名集合（即 `validate` 接受的数组元素全集），规格写明这一点，不把 `"A | B"` 组合串塞进 `props[].enum`。

### `from_string` 错误通路与零堆分配静态提示

- **新错误码声明**：在 `codespec/errors.toml` 的 `general` 组（紧跟 `GeneralInvalidArgument` 之后）新增：

  ```toml
  [[error]]
  enum = "GeneralInvalidEnumValue"
  slug = "general-invalid-enum-value"
  domain = "general"
  kind = "invalid"
  severity = "error"
  retryable = false
  message = "Bad enum"
  hint = "Use one of the declared enum member names"
  ```

  - `message` 取 8 字符 `"Bad enum"`（落在 `std::string` SSO 容量内，构造 `Error::message` 零堆分配）；表内兜底 `hint` 供未指定静态候选串时直接 `make_error(ErrorCode::GeneralInvalidEnumValue)` 使用。
  - 生成链唯一真源是 `cmake/aurora_gen_error_codes.cmake`（configure 阶段由 `cmake --preset ninja` 触发），生成 `include/aurora/core/error_codes.gen.h`、`include/aurora/core/enum_traits.gen.h`、`codespec/ERROR_CATALOG.md`（保持 LF）与 `aurora_api.json` 的 `error_codes` 段（merge-only）。旧 C++ 参考生成器 `tools/gen/gen_error_codes.cpp` 已不再被任何 CMake 目标或脚本引用，本批**直接删除该死文件**，消除仓库里存在两套错误码生成器的误导（历史 CHANGELOG 与归档提案正文不改）。
  - `ErrorCode` 枚举值在仓内仅作 `AURORA_ERROR_TABLE` 下标使用，对外稳定契约是 `slug`；首行 `GeneralUnknown == 0` 不变（生成器既有位置硬校验保留），插入新码导致后续码数值位移合法。`find_error_by_slug` 按 slug 有序表二分查找，生成器照常产出排序索引，插入后二分不受影响。`errors.toml` 中 `general` 组条数注释同步 +1。

- **`Error` 尺寸基线、字段布局与静态 hint 机制**（改动 `include/aurora/core/result.h` 与 `src/aurora/core/result.cpp`）：
  - **尺寸变化实测与 5 处精确门禁同步**：当前 `Error` 实测 `sizeof(Error) == 56`（不是 64）；新增一个 `std::string_view static_hint_`（64 位平台 16 字节）后 `sizeof(Error) == 72`。以下 5 处现有 `64` 字节上限门禁必须同批由 `64` 改为 `72`（`64` 与 `72` 同为 2 个字符，文本文件修改不增加任何字节数；`utest_diagnostics.cpp` 中 `sizeof(Diagnostic) == sizeof(Error)` 断言同步自动成立、保持不动）：
    1. `codespec/ARCHITECTURE.md` 中的 `sizeof(Error) <= 64` → `sizeof(Error) <= 72`；
    2. `codespec/specification/01-core.md` 中的 `sizeof(Error) <= 64` → `sizeof(Error) <= 72`；
    3. `codespec/specification/08-tooling.md` 中的 `sizeof(Error) <= 64` → `sizeof(Error) <= 72`；
    4. `tests/unit/utest_result.cpp` 中的 `static_assert(sizeof(Error) <= 64, "Error should stay compact");` → `static_assert(sizeof(Error) <= 72, "Error should stay compact");`（并可附 `static_assert(sizeof(Error) == 72, "Error layout baseline");` 锁定 64 位当前布局）；
    5. `tests/unit/utest_diagnostics.cpp` 中的 `static_assert(sizeof(Error) <= 64, "Error should stay compact");` → `static_assert(sizeof(Error) <= 72, "Error should stay compact");`。

    其它缓存行、SIMD 或性能测试中的「64 字节」文本以及已归档历史提案中的 `64` 一律不动。
  - **成员位置与布局**：`Error` 当前字段顺序为公有 `std::string message`、私有 `const char *location_file_`、私有 `std::unique_ptr<Detail> detail_`、私有 `std::uint32_t location_line_`、公有 `ErrorCode code_enum = ErrorCode::GeneralUnknown` 与 `ErrorSeverity severity = ErrorSeverity::Error`、私有 `bool has_code_ = false`（`Detail` 内含 `hint`/`where`/`code` 等覆盖字段，由 `ensure_detail()` 懒分配）。本批在**私有成员 `detail_` 之后、`location_line_` 之前**插入 `std::string_view static_hint_{};`（配 `///<` 中文注释说明它指向静态存储期候选提示、不触发 `Detail` 分配），`Error::Detail` 结构体本身不加字段，不设置其它覆盖项时 `detail_` 保持空指针。
  - **静态 hint 专用工厂（签名与 friend 写死）**：新增公有自由函数声明于 `result.h`、定义于 `src/aurora/core/result.cpp`（`std::source_location` 在 `result.h` 已包含）：

    ```cpp
    [[nodiscard]] auto make_error_static_hint(ErrorCode code,
                                              std::string_view static_hint,
                                              std::source_location loc = std::source_location::current()) -> Error;
    ```

    在 `Error` 类内添加精确匹配的非成员 friend 声明 `friend auto make_error_static_hint(ErrorCode code, std::string_view static_hint, std::source_location loc) -> Error;`（`Error` 已有 `friend class Diagnostics;` 以及 `make_error`/`make_error_raw` 的 friend 先例，保持同一模式）。`result.cpp` 实现参照现有 `make_error`：取 `const auto &meta = AURORA_ERROR_TABLE.at(static_cast<std::size_t>(code));`，默认构造 `Error error;`，赋 `error.message = std::string{meta.message_tpl};`（本工厂面向无占位符消息模板，`"Bad enum"` 8 字符走 SSO、不调用 `format_message`、零 `ErrorParams` 分配）、`error.code_enum = code;`、`error.severity = meta.severity;`、`error.has_code_ = true;`、`error.location_file_ = loc.file_name();`、`error.location_line_ = static_cast<std::uint32_t>(loc.line());`，然后直接写 `error.static_hint_ = static_hint;` 并 `return error;`——**绝不调用 `ensure_detail()`、绝不调用 `set_hint_override()`**，`detail_` 保持空、零 `Detail` 堆分配、零字符串堆分配（`loc.file_name()` 指向编译单元静态字面量）。`Diagnostic` 公有继承 `Error`，经拷贝/移动自然继承 `static_hint_` 与 `hint()` 行为，不新增结构字段。
  - **`Error::hint()` 优先级与拷贝/移动语义**（按 `src/aurora/core/result.cpp` 现有实现精确修订）：
    - `hint()` 返回顺序：① `detail_ != nullptr && !detail_->hint.empty()` → 返回 `detail_->hint`；② `!static_hint_.empty()` → 返回 `static_hint_`；③ 当 `has_code_ || code_enum != ErrorCode::GeneralUnknown` → 返回 `hint_of(code_enum)`；④ 否则返回空 `string_view` `{}`。同步更新 `result.h` 中 `hint()` 的 doc 注释优先级说明。
    - 现有 `Error` 移动构造与移动赋值会把 `detail_` 移走，并将源对象的 `message.clear()`、`location_file_ = nullptr`、`location_line_ = 0`、`code_enum = GeneralUnknown`、`severity = Error`、`has_code_ = false`。本批在 4 个特殊成员函数（拷贝构造、拷贝赋值、移动构造、移动赋值）中同步处理 `static_hint_`：拷贝/赋值直接复制 `static_hint_`；移动构造/移动赋值将 `static_hint_` 复制给目标对象后**把源对象的 `static_hint_` 重置为 `{}`**。因此移动后目标 `hint()` 仍返回完整静态候选串，而**移动后的源对象 `hint()` 返回空 `string_view`**（因 `static_hint_` 已清空且 `has_code_ == false`、`code_enum == GeneralUnknown` 不满足表内 hint 分支，单测按源 `hint().empty()` 断言）。
  - **生命周期与零分配边界**：`static_hint_` 是 `string_view` 视图，工厂 doc 注释写明「调用方必须保证 `static_hint` 指向的字符序列具有静态存储期（或生命周期不短于该 `Error` 的全部拷贝），推荐只传字符串字面量或 `enum_hint_view<E>()`」；`from_string` 传入的 `enum_hint_view<E>()` 来自 `inline constexpr` 变量模板缓冲（`kEnumHint<E>`，文本为 `"Expected one of: "` 后接 `entries()` 全部成员名以 `", "` 连接，如 `FontWeight` 精确为 `"Expected one of: Thin, ExtraLight, Light, Normal, Medium, SemiBold, Bold, ExtraBold, Black"`），天然静态存储期、永不悬垂。**零分配承诺精确限定在 `from_string` 失败与 `make_error_static_hint` 构造 `Error` 本身**（`detail_` 为空、`message` 走 SSO，零字符串堆分配、零 `Detail` 堆分配）；后续把该 `Error` 传给 `Diagnostics::degraded` 并附非空 `where` 时，会按诊断记录的正常路径懒分配 `Detail` 保存 `where` 字符串并写入诊断日志（冷路径诊断行为），不虚报「上报诊断也零分配」。`Error::to_json()` 现有非空 `hint()` 分支会自动把该候选提示写进 `"hint"` 键，`Error` 错误 JSON 结构不变。
  - **顺手修复 `format_message` 临时字符串分配**（同一 `cmake/aurora_gen_error_codes.cmake` 模板内）：现有 `params.find(std::string(key))` 为在 `ErrorParams`（`std::unordered_map<std::string, std::string>`，类型保持不变）中按 `string_view` 查找而临时构造 `std::string`；改为对 `params` 做线性遍历（范围 `for (const auto &kv : params)` 或 `std::ranges::find_if`，模板头若缺 `<algorithm>` 则补上）并用 `kv.first == key`（`std::string == std::string_view`）比较，零分配。参数表通常 1–3 项，线性比较开销可忽略。找到匹配项后 `it != params.end()` 的缺参 `AURORA_ASSERT` 行为与 `it->second` 取值逻辑保持原样。

### 属性写入校验与 `Diagnostics` 补强

- **`Diagnostics::degraded` 重载（保留字符串版，扩展 `Error` 版默认参数）**（改动 `include/aurora/core/diagnostics.h` 与 `src/aurora/core/diagnostics.cpp`）：
  - 现有 `static void degraded(std::string_view message, DiagnosticContext context = {});` **原样保留**（`Error` 没有从 `std::string_view` 的隐式构造，两个重载调用互不歧义）；
  - 现有 `static void degraded(const Error &error);` 改为 `static void degraded(const Error &error, DiagnosticContext context = {});`（用默认第二参数替换单参签名，不并存单参与双参两个 `const Error &` 版本，因此 `degraded(err)` 与 `degraded(err, {.where = key})` 均无歧义，既有单参调用源码兼容）。`DiagnosticContext` 已核实只有 `std::string_view where` 与 `std::string_view code` 两个字段。
- **`degraded(const Error&, DiagnosticContext)` 实现**：
  1. 复制局部 `Error copy(error);`（深拷贝 `detail_`，保留 `code_enum`、`has_code_`、`message`、`severity`、覆盖字段以及 `static_hint_` 视图）；
  2. 若 `!context.where.empty()`，调用 `copy.set_where_override(std::string(context.where))`（把 `where` 以 `std::string` 存进 `copy` 自己的 `Detail` 中，`string_view` 形参析构后不悬垂；`Diagnostics` 已是 `Error` 的 friend，可直接调私有方法）；
  3. 若 `!context.code.empty()`，严格复用现有 `report_string` 中的代码映射逻辑：`const ErrorMeta *meta = find_error_by_slug(context.code);` 命中则 `copy.code_enum = meta->code; copy.severity = meta->severity; copy.has_code_ = true;`，未命中则 `copy.set_code_override(std::string(context.code));`；
  4. 调 `report(copy, true)` 记入日志（保持原 `severity` 不被改成 `Warning`，且 `is_degraded = true`，与原 `degraded(const Error&)` 的 `report(error, true)` 一致）；
  5. 若 `strict_mode() == StrictMode::On`，调 `on_strict_failure("[strict] degraded diagnostic: " + std::string(copy.code()) + ": " + copy.message);`（与原 `degraded(const Error&)` 收尾完全一致）。
  可将第 2–3 步 context 应用逻辑抽成 `Diagnostics` 私有静态辅助函数供 `report_string` 与 `degraded(const Error&, DiagnosticContext)` 共用，避免逻辑分叉。`StrictMode::On` 完全复用既有 `on_strict_failure` 通路；测试使用仓库已有的严格模式测试钩子/作用域守卫拦截并断言触发，绝不在测试中裸调默认 `std::terminate`。
- **修正过时严格模式注释**：`diagnostics.h` 中 `degraded` 相关注释仍写「debug 下 AURORA_ASSERT 触发」，与 `diagnostics.cpp` 实现（统一调 `on_strict_failure`，默认 `std::terminate`，不依赖 `AURORA_ASSERT`，Release 下同样阻断）不符。本批把 `diagnostics.h` 相关注释改准，并 grep `codespec/` 现行正式规格（排除 `codespec/changes/` 下历史提案）中照抄「debug 下 AURORA_ASSERT」的旧句一并改准。
- **属性枚举校验统一走 `validate` 通路并保留静态候选 hint**：
  - `PropCodec<T>::validate` 的仓库既有约定签名是 `[[nodiscard]] static auto validate(const Json &j, const PropDescriptor &desc) -> Result<T>`（概念 `prop_codec_has_validate<T>` 检测 `PropCodec<T>::validate(Json{}, PropDescriptor{})`）。`EnumPropCodec<E>` 基座提供该精确签名的 `validate`，且**只提供 `to_json` 与 `validate`（不提供 `from_json`）**：`prop_bare_checked` 的 `if constexpr (prop_codec_has_validate<T>)` 分支在枚举具备 `validate` 后自动接管，`else` 分支的 `PropCodec<T>::from_json(raw)` 在枚举模板实例化时被直接丢弃，从机制上彻底关闭宽容 `from_json` 静默回退写入通道。
  - `props.h` 的 `prop_bare_checked` 在 `validate` 失败分支现状是调字符串版 `Diagnostics::degraded("Property '" + entry.name + "' is invalid: " + checked.error().message, {.where = entry.name, .code = checked.error().code()});` 后 `return std::nullopt;`——这会把刚构造好的 `Error` 压成 `message` 文本再重建，丢掉 `static_hint_` 静态候选提示。改为 `Diagnostics::degraded(checked.error(), {.where = entry.name});` 后仍 `return std::nullopt;`：`where` 传属性键名，`code` 留空，保留原错误的 `code_enum == ErrorCode::GeneralInvalidEnumValue`、`code()` 为 `"general-invalid-enum-value"` 以及静态候选 `hint()`；调用方按既有机制不写入目标值/保持原状态。

### 现有 `PropCodec` 桥改造与 22 个枚举编解码器

- **统一桥接基座**：把 `include/aurora/widget/props.h` 中现有的带函数指针模板参数桥接 `detail::EnumPropCodec<T, ToJsonFn, FromJsonFn>` 替换为**无函数指针模板参数的 `detail::EnumPropCodec<E>`** 基座（约束 `HasEnumTraits<E>`；旧基座仅有 `json_text()`/`to_json`/`from_json`，`PropCodec` 特化自己另写手抄 `type_text()`/`enum_names()`）。新基座 `EnumPropCodec<E>` 的 `type_text()`/`cpp_qualifier()`/`is_flags()` 为 `static constexpr` 函数，`json_text()`/`enum_names()`/`to_json`/`validate` 为 `static` 函数，全部公有、静态（`PropCodec` 特化都是公有 `struct` 继承本基座）：
  - `type_text()`：返回 `EnumTraits<E>::short_name()`（扁平类型短名，如 `"FontWeight"`、`"WebViewMode"`）。`PropDescriptor.type` / schema `props[].type` 继续使用该扁平字符串（既有枚举属性 `type` 扁平值不变，只有基类 `overflow` 由 `"string"` 改为 `"OverflowStrategy"`）。
  - `cpp_qualifier()`：返回 `EnumTraits<E>::cpp_qualifier()`（相对 `aurora` 的 C++ 限定路径），供 `PropDescriptor.enum_cpp` 与 `codegen` 生成枚举限定表达式。
  - `is_flags()`：返回 `EnumTraits<E>::is_flags()`（成员函数名统一叫 **`is_flags()`**，与 `EnumTraits<E>::is_flags()` 同名一致；只有 `PropDescriptor` 的布尔**数据字段**叫 `flags`）。彻底消除 `is_flags` 变量、`is_flags()`、`flags()` 混写。
  - `json_text()`：返回 `EnumTraits<E>::is_flags() ? "array" : "string"`（`TextDecoration` 因此从旧基座硬编码的错误 `"string"` 修正为 `"array"`，与其实际输出 JSON 数组一致）。
  - `enum_names()`：返回 `detail::enum_names_list<E>()`（`std::vector<std::string_view>`，遍历 `EnumTraits<E>::entries()` 收集 `name`，与现有 `enum_names()` 返回类型完全一致，因此 `props.h` 现有的 `detail::prop_codec_enum_names<T>()`（遍历 `PropCodec<T>::enum_names()` 转 `std::vector<std::string>`）**一行都不用改**）。
  - `to_json(const E &v) -> Json`：`if constexpr (EnumTraits<E>::is_flags())` 走 flags 数组成员名规则（见上节，含脏位返回 `[]`）；否则用 `aurora::to_string(v)` 构造成员名 JSON 字符串（`Json{std::string{aurora::to_string(v)}}`；若越界未命中 `to_string` 返回空串则返回空 `Json{}` 由调用方拒识）。
  - `validate(const Json &j, const PropDescriptor &desc) -> Result<E>`：`if constexpr (EnumTraits<E>::is_flags())` 按 flags 非空数组成员名严格规则校验；否则先查 `j.is_string()`（非字符串直接返回 `make_error_static_hint(ErrorCode::GeneralInvalidEnumValue, detail::enum_hint_view<E>())`），再 `return aurora::from_string<E>(j.as_or<std::string>(""));`。失败统一带 `GeneralInvalidEnumValue` 与静态候选 hint。
  - **不提供 `from_json`**：枚举的 `prop_codec_has_validate<T>`（`concept`，检测 `PropCodec<T>::validate(Json{}, PropDescriptor{})`）全部为 `true`；非枚举结构体 `PropCodec`（如 `PropCodec<IconSlot>`）不继承本基座、没有 `cpp_qualifier()`/`is_flags()`，由 `requires` 探测自然隔离。

- **特化宏与 22 个枚举 `PropCodec` 精确落位（不留包含环、不留「若循环再前置声明」模糊分支）**：
  - 在 `props.h` 定义宏 `AURORA_PROP_ENUM_CODEC(E)`（文档注释写在宏定义上方，宏体无分号、空体继承基类）：

    ```cpp
    #define AURORA_PROP_ENUM_CODEC(E) template <> struct PropCodec<E> : detail::EnumPropCodec<E> {}
    ```

    调用处写 `AURORA_PROP_ENUM_CODEC(TextAlign);`（在 `namespace aurora` 内，末尾分号由调用处加；各 `PropCodec` 特化必须在主模板 `PropCodec` 所属命名空间 `namespace aurora` 内声明）。
  - 22 个完整枚举类型集合（`short_name()` 两两唯一，门禁断言集合大小恰为 22）：`Alignment`、`BoxFit`、`ButtonSizeTier`、`ButtonVariant`、`CrossAxisAlignment`、`DragAxis`、`DrawerSide`、`FontStyle`、`FontWeight`、`MainAxisAlignment`、`MainAxisSize`、`Orientation`、`OverflowStrategy`、`ScrollSnapAlignment`、`SplitterOrientation`、`StackFit`、`TextAlign`、`TextDecoration`、`TextDirection`、`TextOverflow`、`ToastPosition`、`webview::WebViewMode`（其 `short_name()` 为 `"WebViewMode"`）。
  - 放置位置（现有 17 个枚举 `PropCodec` 原地替换 + 新增 5 个共 22 个，分布写死）：
    - **`include/aurora/widget/props.h`（15 个）**：现有 13 个原地改为 `AURORA_PROP_ENUM_CODEC(...)`（即 `TextAlign`、`TextDirection`、`TextOverflow`、`FontWeight`、`FontStyle`、`TextDecoration`（flags）、`MainAxisSize`、`MainAxisAlignment`、`CrossAxisAlignment`、`ScrollSnapAlignment`（对应旧 `snap_alignment_to_json`/`json_to_snap_alignment` 的枚举类型）、`StackFit`、`BoxFit`、`OverflowStrategy`）+ **新增 `Alignment` 与 `DragAxis` 两个**。`props.h` 顶部新增 `#include "aurora/widget/alignment.h"` 和 `#include "aurora/event/gesture.h"`（已核实二者及其包含链均不含 `props.h`，无循环依赖）。同时删除现有 13 个特化内手抄的 `type_text()`、`enum_names()` 与 `detail::EnumPropCodec<..., &xxx_to_json, &json_to_xxx>` 绑定。
    - **`include/aurora/widget/button.h`（2 个，原地）**：`ButtonVariant`、`ButtonSizeTier` 原 `PropCodec` 特化换成 `AURORA_PROP_ENUM_CODEC(ButtonVariant);` 与 `AURORA_PROP_ENUM_CODEC(ButtonSizeTier);`（`button.h` 已 include `props.h`；同文件 `PropCodec<IconSlot>` 是结构体桥接保持不动）。
    - **`include/aurora/widget/divider.h`（1 个，原地）**：`Orientation`（定义在 `divider.h` 的 `namespace aurora` 直属枚举）。`divider.h` 确保 include `props.h` 与 `enum_traits.h`；`EnumTraits<Orientation>` 宏登记紧跟枚举定义、在原 `PropCodec` 位置之前，`PropCodec` 原位置写 `AURORA_PROP_ENUM_CODEC(Orientation);`。
    - **`include/aurora/webview/web_view.h`（1 个，原地）**：`webview::WebViewMode`。`web_view.h` 确保 include `props.h` 与 `enum_traits.h`；`EnumTraits` 特化写在枚举之后、`PropCodec` 之前，`PropCodec` 原位置写 `AURORA_PROP_ENUM_CODEC(webview::WebViewMode);`。
    - **`drawer.h`（`DrawerSide`）、`splitter.h`（`SplitterOrientation`）、`toast.h`（`ToastPosition`）各 1 个（共 3 个）**：这三个头当前不含 `props.h`，`props.h` 也不含它们（互不构成环）。各头顶部新增 `#include "aurora/widget/props.h"`，并在各自枚举定义及 `AURORA_ENUM_STRINGIFY` 之后、控件类定义之前写 `AURORA_PROP_ENUM_CODEC(DrawerSide);` / `AURORA_PROP_ENUM_CODEC(SplitterOrientation);` / `AURORA_PROP_ENUM_CODEC(ToastPosition);`（均位于 `namespace aurora` 内）。这样本头描述行与控件类在使用时 `PropCodec` 特化早已可见，而类内 `inline` 序列化仍按硬规则直接调 `aurora::to_string`/`detail::read_enum_prop`，双保险。
  - 合计 `15 + 2 + 1 + 1 + 3 = 22`。`LegendPosition` **不新增**顶层 `PropCodec`（见 `ChartLegendSpec` 收口）。

- **`PropDescriptor` 与 `prop_entry`、`descriptor_to_json`、`build_component_schema`**：
  - `include/aurora/widget/descriptor.h` 的 `PropDescriptor` 现有 15 字段按声明顺序为 `name, type, default_value, default_native, required, source, note, json_type, enum_values, min_value, max_value, pattern, constraint, requires_props, conflicts_with`。在**最末尾 `conflicts_with` 之后**依次追加：
    ```cpp
    std::string enum_cpp;  ///< C++ 枚举类型相对 `aurora` 的限定路径（如 "DrawerSide"、"webview::WebViewMode"）；非枚举属性为空。
    bool flags = false;  ///< 是否为位掩码 flags 枚举（enum 为单成员名集合、JSON 值为成员名数组）；仅 flags 属性为 true。
    ```
    追加在末尾保证全仓现有聚合/指定初始化器不被插入打乱（C++20 指定初始化器按声明顺序出现但可跳过中间字段），且新字段自带默认初始值。
  - `props.h` 的 `prop_entry(const Row &row)` 现状（已核对源码）填 `entry.type = std::string{PropCodec<Bare>::type_text()};`、`entry.json_type = row.json_type_text.empty() ? std::string{PropCodec<Bare>::json_text()} : std::string{row.json_type_text};`（全仓 `.json_type(` 链式覆写调用实测为 **0 处**，故 `json_type` 全取 `PropCodec<Bare>::json_text()`）、`entry.enum_values = detail::prop_codec_enum_names<Bare>();` 以及 `requires` 等。本批在 `entry.enum_values` 赋值之后紧接着追加：

    ```cpp
    if constexpr (requires { PropCodec<Bare>::cpp_qualifier(); }) {
        entry.enum_cpp = std::string{PropCodec<Bare>::cpp_qualifier()};
    }
    if constexpr (requires { PropCodec<Bare>::is_flags(); }) {
        entry.flags = PropCodec<Bare>::is_flags();
    }
    ```

    非枚举 `PropCodec`（如 `float`、`Color`、`IconSlot`）无这两个静态成员，`requires` 为假，`entry.enum_cpp` 保持空、`entry.flags` 保持 `false`。由此 props 表生成的所有枚举行自动具备 `type`、`enum_values`、`enum_cpp`、`flags`（仅 `TextDecoration` 行为 `true`）与正确 `json_type`。
  - `src/aurora/widget/descriptor.cpp` 的 `descriptor_to_json(const PropDescriptor &p)` 在 `return j;` 之前追加：
    ```cpp
    if (!p.enum_cpp.empty()) {
        j.set("enum_cpp", p.enum_cpp);
    }
    if (p.flags) {
        j.set("flags", true);
    }
    ```
    `"enum"` 键沿用现有 `!p.enum_values.empty()` 分支写 JSON 数组。同步 `rg` 核查 `tools/include/api_schema.h`：若 `api_schema.h` 直接消费 `component_schema`/`descriptor_to_json` 则自动携带新键；若它自行拼 `props` 字段 JSON，则在该处同样补 `enum_cpp` 与 `flags` 的稀疏输出（实施时以构建 `aurora_api_json` 后 `aurora_api.json` 实际含 `enum_cpp`/`flags` 并由 `check_api_schema_sync` 校验为准）。
  - `src/aurora/widget/serialization.cpp` 的 `build_component_schema`（已逐行核对源码）：
    - 第一循环遍历 `desc.properties`：`Json entry = descriptor_to_json(pd);` 后 `entry.erase("json_type")`、非必填擦 `required`、非来源擦 `source`；随后 `if (const auto *native = serialized.at(pd.name); native != nullptr) { entry.set("default", *native); } else if (pd.default_native.is_null()) { entry.erase("default"); if (!pd.default_value.empty()) { entry.set("default_expr", pd.default_value); } }`（若 `pd.default_native` 非空且 `serialized` 无该键，保留 `descriptor_to_json` 按 `default_native` 已写好的 `default`）。**第一循环不擦 `enum`、`enum_cpp`、`flags`**，因此 `descriptor_to_json` 写出的 `flags` 只在为 `true` 时存在（`flags == false` 本来就不生成，天然稀疏，无需额外 `erase`）。
    - 第二循环遍历 `serialized.entries()` 中不在 `desc.properties` 里的键（公共布局序列化键），手工 `Json entry = Json::object(); entry.set("name", e.key); entry.set("type", layout_prop_type(e.key, e.value)); entry.set("default", e.value);` ——**手工构造的 `entry` 不会自动带 `enum`/`enum_cpp`**。精确修改：
      1. `layout_prop_type` 中 `std::pair{"overflow", "string"}` 改为 `std::pair{"overflow", "OverflowStrategy"}`；
      2. 第二循环中 `entry.set("default", e.value);` 之后加：
         ```cpp
         if (e.key == "overflow") {
             Json ev = Json::array();
             for (const auto &name : detail::enum_name_strings<OverflowStrategy>()) {
                 ev.push_back(name);
             }
             entry.set("enum", ev);
             entry.set("enum_cpp", "OverflowStrategy");
         }
         ```
         `default` 已由 `entry.set("default", e.value)` 落基类当前 `overflow_` 的成员名原生字符串（默认 `"Visible"`）。

### 删除 18 对（36 个）公开枚举 JSON 函数与保留清单

- **彻底删除下表全部 18 对（36 个）公开枚举自由函数**（不留转发封装、不标 `[[deprecated]]`）。逐头 grep 核实精确函数名如下：

  | 所在头 | `to_json` 函数 | 配对反向函数 | 对应枚举 |
  |---|---|---|---|
  | `widget/props_io.h` | `text_align_to_json` | `json_to_text_align` | `TextAlign` |
  | `widget/props_io.h` | `text_direction_to_json` | `json_to_text_direction` | `TextDirection` |
  | `widget/props_io.h` | `text_overflow_to_json` | `json_to_text_overflow` | `TextOverflow` |
  | `widget/props_io.h` | `font_weight_to_json` | `json_to_font_weight` | `FontWeight` |
  | `widget/props_io.h` | `font_style_to_json` | `json_to_font_style` | `FontStyle` |
  | `widget/props_io.h` | `text_decoration_to_json` | `json_to_text_decoration` | `TextDecoration` |
  | `widget/props_io.h` | `main_axis_size_to_json` | `json_to_main_axis_size` | `MainAxisSize` |
  | `widget/props_io.h` | `snap_alignment_to_json` | `json_to_snap_alignment` | `ScrollSnapAlignment` |
  | `widget/props_io.h` | `main_axis_alignment_to_json` | `json_to_main_axis_alignment` | `MainAxisAlignment` |
  | `widget/props_io.h` | `cross_axis_alignment_to_json` | `json_to_cross_axis_alignment` | `CrossAxisAlignment` |
  | `widget/props_io.h` | `stack_fit_to_json` | `json_to_stack_fit` | `StackFit` |
  | `widget/props_io.h` | `box_fit_to_json` | `json_to_box_fit` | `BoxFit` |
  | `widget/props_io.h` | `overflow_strategy_to_json` | `json_to_overflow_strategy` | `OverflowStrategy` |
  | `widget/button.h` | `button_variant_to_json` | `json_to_button_variant` | `ButtonVariant` |
  | `widget/button.h` | `button_size_tier_to_json` | `json_to_button_size_tier` | `ButtonSizeTier` |
  | `widget/divider.h` | `orientation_to_json` | `json_to_orientation` | `Orientation` |
  | `webview/web_view.h` | `mode_to_json` | `mode_from_json` | `webview::WebViewMode` |
  | `widget/chart_common.h` | `legend_position_to_json` | `json_to_legend_position` | `LegendPosition` |

  真实总数就是 **18 对（36 个）**（`props_io.h` 13 对 + `button.h` 2 对 + `divider.h` 1 对 + `web_view.h` 1 对 + `chart_common.h` 1 对）。删除前必须完成所有调用点迁移（含 `props.h`、`props_io.h` 内部互调、`codegen.h`、控件实现 `.cpp`、inspector/tools 与测试），不留编译断点。

- **调用点迁移映射表**（统一且语义精确，消除 `TextDecoration` 字符串/数组混淆）：
  - 原 `<x>_to_json(v)` 或 `mode_to_json(v)` 用于构造 JSON 的调用：**统一改为 `PropCodec<E>::to_json(v)`**（返回类型同为 `Json`；普通枚举输出成员名 JSON 字符串如 `"Center"`/`"Bold"`/`"TopLeft"`，flags `TextDecoration` 输出成员名数组如 `["Underline"]`）。在头文件类内 `inline` 函数中若担心 `PropCodec` 特化可见性顺序（仅当该处上下文不在 `props.h` 之后时），普通枚举也可直接写 `Json{std::string{aurora::to_string(v)}}`，但**flags 枚举绝不能用 `to_string` 包字符串**，一律用 `PropCodec<TextDecoration>::to_json` 或该表自带的数组转换逻辑收敛到一处。
  - 原 `json_to_<x>(j)` 或 `mode_from_json(j)` 用于**控件属性反序列化写入**的调用：删除直接调用，统一由 `PropCodec<E>::validate`（经 `prop_bare_checked`/`props_deserialize` 或 `detail::read_enum_prop`）接管，非法输入拒写 + `Diagnostics::degraded` 诊断，不再静默回落。
  - 原 `json_to_<x>(j)` 用于**非控件属性的局部容错解析**（如解析辅助配置、测试输入构造，期望旧函数对非法输入返回默认值的行为）的调用：改为 `aurora::from_string<E>(j.is_string() ? j.as_or<std::string>("") : std::string{}).value_or(原回落枚举值)`——**把原来的默认回落值从被删函数体内显式搬到调用点 `.value_or(...)`**，调用点意图清晰可读，库内不再提供任何隐式宽容解析函数；测试代码中需要断言拒绝非法输入的一律改为断言 `from_string` 或 `validate` 失败。
  - `codegen.h` 中所有 `emit_font_weight` 等内部调用 `json_to_*` 的位置随「`codegen.h` 收敛」一节删除/重写，不残留对已删函数的引用。

- **保留的非枚举转换函数**：`props_io.h` 与 `chart_common.h` 中的 `length_to_json`/`json_to_length`、`color_to_json`/`json_to_color`、`edge_insets_to_json`/`json_to_edge_insets`、`double_vector_to_json`/`json_to_double_vector`、`chart_series_to_json`/`json_to_chart_series` 等非枚举转换保留原名与签名，不替换。`props_io.h` 中指向 `validate_enum_string` 的注释同步删除。
- **保留的领域字符串函数**：`key_name`/`key_code_from_name`、`early_view_to_string`（CLI 提前视图 kebab 线名）、`guess_paragraph_direction`（文本内容方向推断，非枚举解析）与 `src/` 内非公开私有转换辅助保留。
- **`LegendPosition` 收口**（`include/aurora/widget/chart_common.h` 中 `ChartLegendSpec` 的 JSON 转换，删除 `legend_position_to_json`/`json_to_legend_position` 与 `mode_*` 无关）：`position` 写侧改为 `Json{std::string{aurora::to_string(spec.position)}}`（成员名如 `"Top"`，字段与变量名按 `chart_common.h` 实际写法）；读侧用 `aurora::from_string<LegendPosition>` 并对该**值结构体**的局部容错回落 `.value_or(LegendPosition::Top)`（属于值对象 `from_json` 的默认回填语义；控件属性写路径不走 `value_or` 静默吞错，统一走 `PropCodec::validate` 拒写诊断）。同步更新 `ChartLegendSpec` 相关测试期望。`LegendPosition` 登记普通 `AURORA_ENUM_STRINGIFY`（`EnumTraits`），但不注册顶层 `PropCodec<LegendPosition>`。

### 手写枚举序列化与描述符统一收口

计数口径写死：**6 处手写 `serialize_props`/`deserialize_props` 共涉及 7 个序列化枚举属性键**（`Stack` 一处含 `alignment` 和 `fit` 两个键）；另有**第 7 处独立手写描述行 `Dismissible.axis`** 是构造参数描述投影，不参与序列化。

- **实例化顺序约束与统一读助手落点**（已用 `clang++`/`g++` 实测验证）：
  - 非模板类的类内 `inline` 成员函数体内直接引用后置的 `PropCodec<E>` 特化，两个编译器都报 `explicit specialization after instantiation`。而 `widget.h`（含 `Widget` 基类）不能 include `props.h`（`props.h` 反向依赖控件/属性体系，且 `props.h` 枚举特化列表包含 `Alignment` 等会放大耦合），也不应去包含各控件头。
  - 因此手写控件的类内 `inline` `serialize_props`/`deserialize_props` **直接调用 `aurora::to_string` / `aurora::from_string` 与 `Diagnostics::degraded`**，不调用 `PropCodec`。
  - 在 `include/aurora/widget/widget.h` 顶部显式新增 `#include "aurora/core/diagnostics.h"` 和 `#include "aurora/core/enum_traits.h"`（均为 core 头，无环；`widget.h` 通过既有包含链已有 `Json` 类型可用）。在 `widget.h` 的 `namespace aurora::detail`（位于 `Widget` 类定义之前）新增 `inline` 模板助手（`Json::at(std::string_view) const` 已核实返回 `const Value *` 指针、`Value::set(std::string_view, Value)` 为值参数）：

    ```cpp
    template <StringifiableOrFlagsEnum E, typename Setter>
    inline void read_enum_prop(const Json &props, std::string_view key, Setter &&setter) {
        const Json *raw = props.at(key);
        if (raw == nullptr) {
            return;
        }
        if (raw->is_string()) {
            auto r = aurora::from_string<E>(raw->as_or<std::string>(""));
            if (r.ok()) {
                setter(r.value());
                return;
            }
            Diagnostics::degraded(r.error(), {.where = key});
            return;
        }
        Diagnostics::degraded(make_error_static_hint(ErrorCode::GeneralInvalidEnumValue, detail::enum_hint_view<E>()),
                              {.where = key});
    }
    ```

    语义：**键不存在**（`at` 返回 `nullptr`）静默返回、不调用 `setter`；键存在但 JSON 非字符串或字符串非法时调 `Diagnostics::degraded` 上报 `GeneralInvalidEnumValue`（`where = key`，静态候选 hint 保留）且**不调用 `setter`**（目标成员保持原值）；字符串合法时 `setter(r.value())` 写回。6 处手写属性全是普通单值枚举，故写侧统一 `props.set(key, Json{std::string{aurora::to_string(val)}})`（成员名 JSON 字符串）。在 `.cpp` 非模板函数（如 `RichTextEdit`）中同样可直接调用该助手或 `read_enum_prop`（已含于 `widget.h` 链）/ `PropCodec`。
  - 6 处手写控件**保持现有存储字段、默认值来源与类骨架不变**（不借本批把非权威表控件重构成 `Props` 权威表），只把枚举值读写格式与描述符元数据对齐成员名契约。

- **逐处精确改动**（各行 `.default_native` 除特别说明外保持默认不填：`Drawer`/`Splitter`/`ToastHost`/`Stack` 的序列化属性都在 `serialize_props` 中无条件写入，故 `build_component_schema` 第一循环会用 `serialized` 实测成员名值覆盖 `default`）：
  1. **`Widget` 基类 `overflow`**（`include/aurora/widget/widget.h` 类内 `inline`）：
     - 写侧现状为 `props.set("overflow", overflow_strategy_to_json(overflow_));`，改为 `props.set("overflow", Json{std::string{aurora::to_string(overflow_)}});`（输出 `"Visible"`/`"Hidden"`/`"Clip"`/`"Scroll"`）。
     - 读侧现状为 `if (const auto *v = props.at("overflow"); v != nullptr) { overflow_strategy(json_to_overflow_strategy(*v)); }`，改为 `detail::read_enum_prop<OverflowStrategy>(props, "overflow", [this](OverflowStrategy v) { overflow_strategy(v); });`。**注意读侧必须调 setter `overflow_strategy(v)`**（源码中 setter 内部除了 `overflow_ = strategy;` 还执行 `mark_needs_layout();`，不能直接写 `overflow_ = v` 丢掉布局标脏副作用）；getter `overflow_strategy()` 与 `overflow_strategy(OverflowStrategy)` 名称本身不改。
  2. **`Drawer`（`include/aurora/widget/drawer.h` 类内 `inline` + `src/aurora/widget/drawer.cpp` 的 `describe_static`）**：
     - `side_` 类型 `DrawerSide`（成员 `Left`、`Right`）。`serialize_props` 写 `"side"` 由小写 `"left"`/`"right"` 改为 `Json{std::string{aurora::to_string(side_)}}`（`"Left"`/`"Right"`）；`deserialize_props` 删除「`== "right"` 取 `Right` 否则落 `Left`」的三目与「非 `right` 落左停靠」过时注释，改为 `detail::read_enum_prop<DrawerSide>(props, "side", [this](DrawerSide v) { side_ = v; });`（若源码原读侧调 setter 则保留 setter，原逻辑为直接赋 `side_` 时赋 `side_`）。
     - `src/aurora/widget/drawer.cpp` 中 `side` 描述行现状（已核实）为 `.name = "side"`、`.type = "DrawerSide"`、`.default_value = "Left"`、`.required = false`、`.note = "Dock side"`、`.json_type = "string"`、`.enum_values = {"Left", "Right"}`：**现状矛盾点是 `serialize_props` 写小写 `"left"` 而描述行 `.default_value`/`.enum_values` 已写成员名**，并非描述行缺 `enum_values`。本批保留 `.type`/`.default_value`/`.json_type` 不变，把 `.enum_values` 改为 `aurora::detail::enum_name_strings<DrawerSide>()` 并在其后（该行初始化列表最后）加 `.enum_cpp = std::string{EnumTraits<DrawerSide>::cpp_qualifier()}`（声明序 `json_type`(8) < `enum_values`(9) < `enum_cpp`(16)，合法）。`open`/`panel_width`/`permanent` 三行不动。
  3. **`Splitter`（`include/aurora/widget/splitter.h`）**：
     - 存储成员名为 `orient_`（类型 `SplitterOrientation`，定义在同文件 `namespace aurora` 直属，成员 `Horizontal`/`Vertical`；已核实 `props.set("orientation", orient_ == ...)` 与 `orient_ = ...` 原文）。写侧由 `props.set("orientation", orient_ == SplitterOrientation::Horizontal ? "horizontal" : "vertical");` 改为 `props.set("orientation", Json{std::string{aurora::to_string(orient_)}});`（输出 `"Horizontal"`/`"Vertical"`）；读侧把 `orient_ = ... == "vertical" ? ...` 改为 `detail::read_enum_prop<SplitterOrientation>(props, "orientation", [this](SplitterOrientation v) { orient_ = v; });`。
     - `describe_static` 中 `orientation` 行现状 `.name`/`type="SplitterOrientation"`/`.default_value="Horizontal"`/`.required=false`/`.note="Split direction"`：**`.type` 与 `.default_value` 本就正确、保持不动**，在 `.note` 之后按序补 `.enum_values = aurora::detail::enum_name_strings<SplitterOrientation>(), .enum_cpp = std::string{EnumTraits<SplitterOrientation>::cpp_qualifier()}`（声明序 `note`(7) < `enum_values`(9) < `enum_cpp`(16)，合法）。
  4. **`ToastHost`（`include/aurora/widget/toast.h`）**：
     - `position_` 类型 `ToastPosition`（成员 `Bottom`、`Top`，默认 `ToastPosition::Bottom`），当前 `serialize_props` 写 `props.set("position", position_ == ToastPosition::Bottom ? "bottom" : "top");`，改为 `props.set("position", Json{std::string{aurora::to_string(position_)}});`（输出 `"Bottom"`/`"Top"`）。
     - **新增 `deserialize_props` override**（当前只有 `serialize_props` 覆写、无 `deserialize_props` 覆写）：签名与基类一致 `auto deserialize_props(const Json &props) -> void override`，函数体先调直接基类 `SingleChild::deserialize_props(props);`（`SingleChild` 已在 `widget.h` 核实存在 `deserialize_props` 成员）再调 `detail::read_enum_prop<ToastPosition>(props, "position", [this](ToastPosition v) { position_ = v; });`，补齐「只写不读」缺口。
     - `describe_static` 中 `position` 行 `.type = "ToastPosition"` 与 `.default_value = "Bottom"` 保持，该行原文为 `{.name = "position", .type = "ToastPosition", .default_value = "Bottom", .required = false, .note = "Notification display position"}`，按声明序完整改为 `{.name = "position", .type = "ToastPosition", .default_value = "Bottom", .required = false, .note = "Notification display position", .enum_values = aurora::detail::enum_name_strings<ToastPosition>(), .enum_cpp = std::string{EnumTraits<ToastPosition>::cpp_qualifier()}}`（声明序 `note(7) < enum_values(9) < enum_cpp(16)` 合法）。
  5. **`Stack`（`include/aurora/widget/stack.h`）**：
     - 存储成员为 `Alignment align_ = Alignment::TopLeft;` 与 `StackFit fit_ = StackFit::Passthrough;`（均已核实原文）。`serialize_props` 中 `alignment`/`fit` 由 `static_cast<int>` 整数写入改为 `Json{std::string{aurora::to_string(align_)}}` 与 `Json{std::string{aurora::to_string(fit_)}}`；`deserialize_props` 中 `static_cast<Alignment>(props.at("alignment")->as_or<std::int32_t>(0))` 与 `fit` 的整数强转改为 `detail::read_enum_prop<Alignment>(props, "alignment", [this](Alignment v) { align_ = v; });` 与 `detail::read_enum_prop<StackFit>(props, "fit", [this](StackFit v) { fit_ = v; });`。
     - `describe_static` 中 `alignment` 行 `.type` 现状已是 `"Alignment"`、`.default_value` 已是 `"TopLeft"`，`fit` 行 `.type` 现状已是 `"StackFit"`、`.default_value` 已是 `"Passthrough"`（**修正原提案「把 `.type` 改为…」的误述——`.type` 无需改**）：只在两行 `.note` 后按序补 `.enum_values = aurora::detail::enum_name_strings<Alignment>()` / `aurora::detail::enum_name_strings<StackFit>()`，并在初始化列表最后补 `.enum_cpp = std::string{EnumTraits<Alignment>::cpp_qualifier()}` / `std::string{EnumTraits<StackFit>::cpp_qualifier()}`。同步更新注释中「以枚举整数值写入」的描述。
  6. **`RichTextEdit`（`src/aurora/widget/rich_text_edit.cpp`）**：
     - `direction` 手写描述行现状 `.type="TextDirection", .default_value="\"auto\"", .json_type="string"`：把 `.default_value` 从 `"\"auto\""` 改为 **`"auto"`**（去内层转义引号），保留 `.type="TextDirection"` 与 `.json_type="string"`，在 `.json_type` 后补 `.enum_values = aurora::detail::enum_name_strings<TextDirection>(), .enum_cpp = std::string{EnumTraits<TextDirection>::cpp_qualifier()}`，`.default_native` 保持空（schema 落 `default_expr: "auto"`、无 `default`）。
     - `serialize_props` 保持 `direction_.has_value()` 时才写 `"direction"`（未表态不写入 JSON），写值改为 `Json{std::string{aurora::to_string(*direction_)}}`（成员名即 `"LTR"`/`"RTL"`）。`deserialize_props` 把现有「`contains("direction") && is_string` 才读、非 `"RTL"` 落 `LTR`」改为 `detail::read_enum_prop<TextDirection>(props, "direction", [this](TextDirection v) { direction_ = v; });`：键存在时非字符串 JSON 和非法字符串统一拒写保原 `direction_` 并诊断，`"LTR"`/`"RTL"` 正常写 `direction_`。
  - **`Dismissible.axis` 手写描述行**（`include/aurora/widget/dismissible.h`）：它是构造参数描述投影（构造函数默认 `DragAxis::Horizontal`），**不新增序列化行为**。已核实其描述行现状只有 `.name = "axis", .type = "DragAxis", .note = "Drag main axis (Horizontal/Vertical)"`（**原本没有 `.default_value` 字段**，且 `.default_value` 声明序在 `.note` 之前，不能在 `.note` 后追加）。本批将该初始化列表按声明序完整写为：`{.name = "axis", .type = "DragAxis", .default_value = "Horizontal", .note = "Drag main axis (Horizontal/Vertical)", .enum_values = aurora::detail::enum_name_strings<DragAxis>(), .enum_cpp = std::string{EnumTraits<DragAxis>::cpp_qualifier()}}`（字段序 `name(1) < type(2) < default_value(3) < note(7) < enum_values(9) < enum_cpp(16)` 严格递增；`default_native` 不填保持空），加注释注明为构造参数描述行。schema 中落 `default_expr: "Horizontal"`（无 `default`）、`enum` 为 `DragAxis` 成员名数组、`enum_cpp: "DragAxis"`。

  **指定初始化器通用纪律**：以上所有手写行凡需补字段时，统一核对 `PropDescriptor` 声明序 `name(1) < type(2) < default_value(3) < default_native(4) < required(5) < source(6) < note(7) < json_type(8) < enum_values(9) < min_value(10) < max_value(11) < pattern(12) < constraint(13) < requires_props(14) < conflicts_with(15) < enum_cpp(16) < flags(17)`（此处括号内数字仅解释声明先后，源码不写这些数字），保证新补的 `.enum_values` 放在所有已写的高序号字段（如 `min_value`/`constraint` 等）之前、`.enum_cpp` 放在整个初始化列表最后一项；不为此重排或漏写原有字段。

- **`overflow` 撞键根治：`Text` 键改名 `text_overflow`（`text.h` 与 `src/aurora/widget/text.cpp`）**：
  - 基类 `Widget` 保留 `"overflow"` 作为 `OverflowStrategy` 唯一键；`Text` 继承的 `TextProps` 文本溢出属性改用键 **`"text_overflow"`**，彻底解耦：
    - `text.h` 的 `TextProps`（已核实原文）：成员 `std::optional<TextOverflow> overflow_` 改名 `text_overflow_`；`overflow_row()` 改名 `text_overflow_row()`，函数体完整改为 `return prop_row<&TextProps::text_overflow_>("text_overflow").layout().paint().fallback(&TextProps::text_overflow_default).note("Overflow handling");`（已核实原链式旁注依次为 `.layout()`、`.paint()`、`.fallback(...)`、`.note("Overflow handling")` 且无 `.shows`，原样保留）；`overflow_default()` 改名 `text_overflow_default()`（仍返回 `TextOverflow::Clip`）；`TextProps` 成员函数 `overflow()` 改名 `text_overflow()`（函数体 `stated(text_overflow_row())`）、`set_overflow(TextOverflow)` 改名 `set_text_overflow(TextOverflow)`（函数体 `assign(text_overflow_row(), value)`）；行清单列表中的 `overflow_row()` 引用改为 `text_overflow_row()`；`text.h` 顶部常量档注释里 `` `overflow` `` 指代文本溢出处改为 `` `text_overflow` ``；纯内部排版函数形参 `TextOverflow overflow` 不是属性键可不改。
    - `src/aurora/widget/text.cpp`：`Text::serialize_props` 现状是 `Widget::serialize_props(props); props_serialize(props);` 加撞键注释再加末尾 `props.set("overflow", text_overflow_to_json(overflow()));`。**只删除末尾这句 `props.set(...)` 和过时撞键注释**，保留基类与 `props_serialize` 两行。`Text::deserialize_props` 现状已经是 `Widget::deserialize_props(props); props_deserialize(props);` 两行（**保持完全不动**，不新增手写读取——`props_deserialize` 按新行键 `"text_overflow"` 自动经 `PropCodec<TextOverflow>::validate` 处理，`Widget` 处理基类 `"overflow"`）。
    - 检查 `props.h` 与 `serialization.cpp`：针对 `Text` 的 `"overflow"` 特判一律清理；用 `rg` 排查 `tests/`、`examples/` 与 `src/` 中引用 `Text` 旧 `"overflow"` 文本溢出键、`overflow()`/`set_overflow()` 的用例同步改为 `"text_overflow"` 与 `text_overflow()`/`set_text_overflow(...)`（**区分**基类 `overflow_strategy(...)` 接口——基类接口不叫 `set_overflow`，故 `set_overflow` 全局整词重命名对 `TextProps` 是安全的，仍用编译验证）。
    - **未表态与表态后的精确 schema 行为**（写进测试断言）：`props_serialize` 对非必填行只在 `present`（`std::optional` 有值或显式表态）时写键。默认构造 `Text` 调 `serialize_props` 时 **JSON 只含基类 `"overflow": "Visible"`、不含 `"text_overflow"`**；`text_overflow` 行因无 `.shows` 走常量档 `default_native = PropCodec<TextOverflow>::to_json(TextOverflow::Clip)`（非空），`serialized` 又无 `"text_overflow"`，故 schema 第一循环保留 `descriptor_to_json` 已写的 **`default: "Clip"`**（不落 `default_expr`），且 `type: "TextOverflow"`、`enum_cpp: "TextOverflow"`、`enum` 非空。同时 `Text` 的基类 `"overflow"` 因 `desc.properties` 中不再有键名为 `"overflow"` 的行，正常进入 schema 第二循环拿到与所有其它控件完全相同的 `type: "OverflowStrategy"`、`enum`、`enum_cpp: "OverflowStrategy"`、`default: "Visible"`（**全控件统一代码路径，无 Text 特判**）。调用 `set_text_overflow(TextOverflow::Ellipsis)` 表态后再 `serialize_props`，JSON **同时包含** `"overflow"` 与 `"text_overflow"` 两个键，各自存对应类型的成员名；`deserialize_props` 到默认新实例后 `overflow_strategy()` 与 `text_overflow()` 各自恢复对应值、互不覆盖。

### 命名契约：类型名、`props[].type` 与 `cpp_qualifier` 分离

- **唯一 C++ 枚举改名**：`aurora::json::Type` 改名为 `aurora::JsonType` 并放进 `namespace aurora`（声明在 `include/aurora/core/json.h` 顶部 `namespace aurora` 内，`namespace aurora::json` 内引用处用 `JsonType` 或 `::aurora::JsonType`）。**不留 `using Type = ...` 别名**：原 `json::Type` 的声明移动/改名为 `aurora::JsonType`，`Value::type()` 等公开签名返回 `aurora::JsonType`；底层序数 `Null=0`…`Object=8` 完全不动。全库所有 `json::Type` 与 `aurora::json::Type` 引用（以及 `namespace aurora::json` 内部裸写 `Type` 指代该枚举的上下文——注意不要误改函数模板里其它名为 `Type` 的模板参数，只按语义精确的枚举声明与枚举用法位置改，以编译器全量构建验证）替换为 `aurora::JsonType`（在 `aurora`/`aurora::json` 内可简写 `JsonType`）。在 `json.h` 的 `namespace aurora` 内紧跟该枚举定义写 `AURORA_ENUM_STRINGIFY(JsonType, JsonType::Null, ..., JsonType::Object);`（成员列表按 `json.h` 实际声明序列出全部 9 个成员，与 `entries()` 一致）。
  - **用户未提交改动保护**：`src/aurora/core/json/value.cpp` 当前工作区带有用户未提交的 3 处改动（移除 `#include <cmath>`、`platform.h` 行尾加 `// NOLINT`、模板 `read_impl` 末尾补 `return std::nullopt;`）。落地时绝不执行 `git checkout`/`git restore` 或用旧副本整体覆盖它；若该文件确含 JSON `Type` 枚举引用需改 `JsonType`，只用精确上下文最小增量修改标识符，改完 `git diff` 复核上述 3 处原样保留。
- **`known_enums` 键与真实类型短名对齐**：键 `"Curve"` 改名为 `"CurveKind"`（映射真实枚举 `aurora::CurveKind`，`short_name()` 为 `"CurveKind"`）；键 `"JsonType"` 保留且在 `json::Type` 改名后正好等于真实枚举短名；其余 49 个现有策展键名全部保持原样（它们本身就是对应真实枚举的 `short_name()`），另有 `"OverflowStrategy"` 新键入表（见 `known_enums` 小节）。15 个公开类内嵌套枚举的 C++ 类型名不改；既有枚举属性 `props[].type` 的扁平字符串（由 `short_name()` 提供）除新增属性与基类 `overflow` 改 `"OverflowStrategy"` 外均不变。
- **`cpp_qualifier` 与 `ns_prefix`**：`EnumTraits`/`PropCodec` 的 `cpp_qualifier()`（相对 `aurora` 的限定路径）只用于生成 C++ 代码引用（`PropDescriptor::enum_cpp` 与 `codegen` 的 `<ns_prefix>::<enum_cpp>::<Member>`），不污染扁平 `props[].type`。`codegen` 的 `ns_prefix` 默认 `"aurora"`（见下文 `codegen` 小节）。
- **唯一性与解析门禁**：`cpp_qualifier()` 在 154 个公开枚举中唯一（`check_enum_traits_sync.py` 静态断言）；`known_enums` 策展键（52 个）与 `aurora_api.json` 顶层 `enums[].name` 唯一；`props[].type` 在枚举属性域内按 22 个 `PropCodec` 枚举类型的 `short_name()` 唯一解析（`itest_known_enums`/`itest_api_json_integrity` 断言所有枚举属性 `type` 都能在 `known_enums` 与 `EnumTraits` 集合中解析且映射到唯一 `cpp_qualifier`——注意对 `"WebViewMode"` 等扁平键，测试按策展键到 `cpp_qualifier` 映射表核对，不去全库按短名盲目搜嵌套枚举 `Kind`/`Operation`）。静态 Python 门禁不依赖 `aurora_api.json` 存在，`props[].type` 解析断言放在 CTest 集成测试中跑。

### 既有 `to_string` 收编、领域线名分离与静默捕获防护

- **核心原则**：泛型 `aurora::to_string(E)` 对已登记枚举**只返回成员名**。凡属领域线格式（小写/kebab、清单专用写法等）一律用显式命名的领域函数，不再占用 `to_string`。删除任何旧非模板 `to_string` 重载前，**先把所有会静默改绑到泛型的调用点改成显式新函数名**（这是本批最容易踩的坑：删掉 `namespace aurora::asset` 的 `to_string(AssetKind)` 后，`asset` 内的 `to_string(kind)` 会沿外层命名空间找到 `aurora::to_string` 模板并把 `"kind"` 变成 `"MessageCatalog"`）。

- **`WindowState` 与 `WindowMode`**（`include/aurora/window/window_state.h`）：删除两个非模板 `to_string` 声明与定义，登记 `EnumTraits` 后由泛型 `aurora::to_string` 提供，返回类型从 `std::string` 变为 `std::string_view`（零分配）。已核实其成员名字面量与旧手写返回串逐字一致（`"Visible"`/`"Occluded"`/`"Hidden"` 与 `"Normal"`/`"Maximized"`/`"Minimized"`/`"FullScreen"`，注意全屏成员名是 `FullScreen`），但旧实现越界兜底返回 `"Visible"`/`"Normal"`，新实现越界返回 `""`。`utest_window_state.cpp` 等把 `to_string(s)` 直接构造/赋值给 `std::string` 的代码改成 `string_view` 或 `std::string{...}`；全库 grep `WindowState`/`WindowMode` 的 `to_string` 调用并改为 `aurora::to_string` 限定调用。

- **错误码与分类枚举**（`cmake/aurora_gen_error_codes.cmake` 模板与 `src/aurora/core/result.cpp`）：
  - 删除生成器发射的 4 个非模板 `to_string` 重载（`ErrorCode`/`ErrorDomain`/`ErrorKind`/`ErrorSeverity`），改发 4 份 `EnumTraits` 特化以及三个显式线名函数（在 `namespace aurora`，声明内联或按现有非模板函数同机制生成，返回 `std::string_view`）：
    - `domain_slug(ErrorDomain) noexcept -> std::string_view`：返回 `ErrorDomain` 对应的表内 `domain` 线名（如 `"general"`、`"io"`、`"i18n"`、`"http"`、`"ws"` 等原表值，即现有 `to_string(ErrorDomain)` 的返回内容，可用生成期已有的 domain 字符串数组直接索引），越界返回 `""`。
    - `kind_slug(ErrorKind) noexcept -> std::string_view`：返回表内 `kind` 线名（如 `"invalid"`、`"not-found"`、`"io"`；注意成员 `ErrorKind::IO` 对应 slug `"io"`，成员名 `"IO"` 与 slug `"io"` 不同），越界返回 `""`。
    - `severity_slug(ErrorSeverity) noexcept -> std::string_view`：返回 `"error"`/`"warning"` 等表内严重度线名（与现有 `to_string(ErrorSeverity)` 一致），越界返回 `""`。
  - 泛型 `aurora::to_string` 在这 4 个枚举上的行为：`ErrorCode` 返回成员名（与旧 `to_string(ErrorCode)` 的 `ident` 一致，如 `"GeneralInvalidEnumValue"`）；`ErrorDomain`/`ErrorKind`/`ErrorSeverity` 返回成员名（如 `"General"`、`"NotFound"`、`"IO"`、`"Error"`），不再是小写 slug。
  - **`Error::to_json()`（`src/aurora/core/result.cpp`）同步改**：`"severity"`、`"domain"`、`"kind"` 三个键分别改用 `severity_slug(severity)`、`domain_slug(domain())`、`kind_slug(kind())`，保证序列化输出线格式（`"domain":"general"`、`"kind":"invalid"`、`"severity":"error"`）逐字不变；`"code_enum"` 键继续用 `aurora::to_string(code_enum)`（与旧 ident 相同）。
  - 全库其余 `to_string` 传 `ErrorDomain`/`ErrorKind`/`ErrorSeverity` 的调用点逐一审计：期望线名的代码与测试（如 `utest_diagnostics.cpp` 的 `to_string(d.domain())`/`to_string(d.kind())`、`utest_error_codes.cpp` 中遍历 domain/kind/severity 断言 `to_string(x)` 等于表线名的用例）改为调用 `domain_slug`/`kind_slug`/`severity_slug`；同时新增泛型 `aurora::to_string` 返回成员名的测试（如 `to_string(ErrorKind::IO) == "IO"`、`to_string(ErrorDomain::General) == "General"`）以及 `decltype(to_string(...))` 为 `std::string_view` 的泛型绑定断言。`Diagnostic` 类没有 `domain_str`/`kind_str` 成员，无需改动。

- **`AssetKind`**（`aurora::asset`，`include/aurora/asset/manifest.h` / `src/aurora/asset/manifest.cpp`）：
  - 新增 `[[nodiscard]] auto asset_kind_text(AssetKind kind) noexcept -> std::string_view;`（`namespace aurora::asset`，`manifest.h` 声明、`manifest.cpp` 定义），返回既有线名 `"auto"`、`"image"`、`"svg"`、`"font"`、`"message-catalog"`、`"binary"`（越界由旧兜底 `"binary"` 改为返回 `""`）。
  - **先迁移全部旧 `to_string(AssetKind)` 调用点再删除旧函数**：`src/aurora/asset/loader.cpp`（2 处错误参数 `"kind"`）、`src/aurora/asset/manager.cpp`（2 处错误参数 `"kind"`/缓存键拼接）、`src/aurora/asset/manifest.cpp`（清单 `item.set("kind", ...)`）共 5 处生产代码改为 `asset_kind_text(...)`；`parse_asset_kind(std::string_view)` 保留原名、`Result<AssetKind>` 返回与线名集合（内部无需改或改用 `asset_kind_text` 做反向遍历）。测试 `tests/unit/utest_asset_manifest.cpp` 中期望线名的 `to_string` 调用改 `asset_kind_text`。
  - `AssetKind` 用 `AURORA_ENUM_STRINGIFY(asset::AssetKind, ...)` 登记 `EnumTraits`（在 `manifest.h` 末尾 `namespace aurora` 块），泛型 `aurora::to_string(AssetKind::MessageCatalog)` 返回 `"MessageCatalog"`；新增断言验证清单 JSON `"kind"` 仍为 `"message-catalog"`（未被泛型污染）。

- **`ValueKind`**（`aurora::cli`，`include/aurora/cli/args.h` / `src/aurora/cli/args.cpp`）：
  - 新增 `[[nodiscard]] auto cli_value_kind_text(ValueKind kind) noexcept -> std::string_view;`（`namespace aurora::cli`），返回 `"bool"`、`"int"`、`"double"`、`"string"`、`"enum"`、`"length"`、`"color"`、`"log-level"`、`"duration"`（越界由旧兜底 `"unknown"` 改为返回 `""`）。
  - **先迁移全部旧 `to_string(ValueKind)` 调用点再删除旧函数**：`src/aurora/cli/args.cpp`（`"kind"` 参数构造、`to_string(slot->kind)` 错误参数、`value_kind_from_name` 内部比对 `to_string(kind) == name` 等所有实参类型为 `ValueKind` 的点）与 `src/aurora/cli/command.cpp`（`spec_invalid` 消息里的 `to_string(kind)` 与 `schema_json` 里两处 `to_string(option.kind)`/`to_string(slot.kind)`）全部改为 `cli_value_kind_text(...)`，保持 CLI JSON `"type"` 值与错误信息线名不变。删除旧 `to_string(ValueKind)` 并更新 `args.h` 中 `value_kind_from_name` 注释（“须与 `cli_value_kind_text` 输出精确相等”）。
  - `value_kind_from_name` 与 `all_value_kinds()` 保留原名与返回类型不变。`ValueKind` 用 `AURORA_ENUM_STRINGIFY(cli::ValueKind, ...)` 登记，泛型 `aurora::to_string(cli::ValueKind::LogLevel)` 返回 `"LogLevel"`；`tests/unit/utest_cli_format.cpp` 中 `to_string` 测线名的断言改 `cli_value_kind_text`，并加 schema `"type"` 仍为 `"log-level"` 的反向断言。

- **其它保留的领域函数**：`early_view_to_string` 保留原名；`key_name`/`key_code_from_name` 保留；src 私有 `to_*` 转换若返回领域专用串（非成员名）保持私有且不改名进公共面。

- **同名非模板 `to_string` 全仓审计闭环**：除上述 `WindowState`/`WindowMode`/`AssetKind`/`ValueKind`/`ErrorCode`/`ErrorDomain`/`ErrorKind`/`ErrorSeverity` 外，落地时对 `include/`、`src/`、`tools/` 做一轮非模板 `to_string(` 声明扫描，确认没有任何已登记 `enum class` 仍保留返回非成员名字符串的非模板 `to_string` 重载（避免非模板优先匹配遮蔽泛型模板）；若 `src/` 内部私有辅助函数确需返回领域线名，改用领域专用命名（不命名为 `to_string`）并保持内部链接/文件局部可见性。

### 测试框架枚举打印与废弃校验器删除

- **`tests/framework/value_print.h`** 的 `enum_text<E>`：对具备 `EnumTraits` 的枚举用 `if constexpr` 改为直接遍历 `EnumTraits<E>::entries()` 按值匹配返回 `<短名>::<成员名>`（如 `"FontWeight::Bold"`，保留类型短名前缀便于测试失败可读性），未匹配到底层值时回退 `"<短名>(<数值>)"`（越界值仍可读），不再从 `known_enums()` 按数值当下标索引；对没有 `EnumTraits` 的其它 `enum` 类型保留原有通用回退（数值形式），保证测试框架模板对任意类型可编译。同步更新 `tests/framework/test_selftest.cpp` 中期望 `"FontWeight(700)"` 的断言为 `"FontWeight::Bold"`，并增加越界值与 `CurveKind` 等枚举打印测试。
- **删除 `validate_enum_string`**：从 `include/aurora/widget/descriptor.h` 删除该函数模板（及其专属内部辅助如仅它使用的 `enum_values` 参数），同步清理 `props_io.h` 注释。清理测试引用：`tests/integration/itest_prop_validation.cpp` 中的 `validate_enum_string_membership` 用例删除（或改为直接测试属性表 `PropCodec` 校验同语义的用例，避免重复），`tests/integration/itest_props_constraint.cpp` 中调用 `validate_enum_string` 的白名单断言段（自定义 `{"start","center","end"}` 用例）改写为通过对应属性行自身的约束/枚举校验公开入口验证，不保留第二枚举校验函数。落地前先 Read 这两个测试段落确认上下文再精确替换。

### `codegen.h` 收敛与 `ns_prefix` 参数

- **删除的专用函数与猜测逻辑**（`include/aurora/widget/codegen.h`，命名空间 `aurora::serialization`）：
  - 删除顶层函数 `emit_font_weight`（字重改由通用普通枚举分支按 `enum` + `enum_cpp` 处理，且它内部调用的 `json_to_font_weight` 本批删除）；
  - 删除顶层函数 `emit_text_decoration`（改由通用 flags 分支处理）；
  - 删除顶层函数 `enum_type_for_key` 整张静态猜测表（含 `fit`/`orientation`/`overflow` 特判与 `stack_fit`/`box_fit`/`overflow_strategy` 历史合成键兜底；`text_overflow` 与 `overflow` 现在都是真实键且自带 `type`/`enum`/`enum_cpp`）；
  - `same_ignore_case` 与 `identifier_shaped` 在源码中是旧枚举手写表达式生成函数（`descriptor_enum_expression` 等）内的**局部 lambda 变量名**——随下面对旧枚举表达式生成逻辑的整体重写一并移除。最终验收断言这 5 个标识符（`enum_type_for_key`、`emit_font_weight`、`emit_text_decoration`、`same_ignore_case`、`identifier_shaped`）在 `codegen.h` 全文中**零出现**。已核实 `enum_type_for_key` 在 `codegen.h` 之外零生产调用；`descriptors_for` 保持原函数名与签名。

- **统一枚举发射规则**（`descriptors_for`、枚举手写表达式函数与 `emit_prop_value`）：
  - `codegen.h` 内局部 `struct PropDescriptor` 现状有 3 个字段：`std::size_t order{};`、`std::string cpp_type;`（赋的是 schema `props[]` 的扁平 `type`）、`std::vector<std::string> enum_values;`。本批在该结构体**末尾**追加 `std::string enum_cpp;` 与 `bool flags = false;`；`descriptors_for` 解析 `props[]` 条目时，除现有 `order`/`cpp_type`（扁平 `type`）/`enum`（`enum_values`）外，对 `d.at("enum_cpp")` 非空且 `is_string()` 填 `enum_cpp`、对 `d.at("flags")` 非空且为布尔（用 `as_or<bool>(false)`）填 `flags`（若 `Json` 类型查询方法名与 `is_bool()` 略有差异按 `json.h` 已有接口写）。`statement_assignable` 继续用扁平 `cpp_type` 与既有 `prop_target` 表判断可赋值性；**枚举 C++ 表达式一律用 `pd.enum_cpp` 拼类型名，绝不再用扁平 `pd.cpp_type` 或 `cpp_namespace(type)` 猜命名空间**。同步改写 `descriptors_for` 上方「把快照里的 `"left"` 规范化回 `DrawerSide::Left`」的过时注释为「按 `enum` 精确校验成员名并按 `enum_cpp` 生成 C++ 枚举表达式」。
  - **普通枚举行**（`pd.enum_values` 非空且 `!pd.flags`）：仅当属性值为 JSON 字符串且其文本**精确等于** `pd.enum_values` 中某一项时，生成 `<ns_prefix>::<enum_cpp>::<value>`（如 `aurora::TextAlign::Center`、`aurora::webview::WebViewMode::Snapshot`、`aurora::FontWeight::Bold`）。若值是旧格式（`"700"`、`"left"`、`"horizontal"`、`"snapshot"`、`"bold"`）、不在 `enum` 列表中、或 JSON 值不是字符串（`emit_prop_value` 先判 `value.is_string()` 再取字符串），**用 `AURORA_LOG_WARN` 打一条含控件类型、属性键与值的告警并省略该属性的生成赋值**（不生成 `::700` 等非法代码，不回退列表外原样拼接，不做忽略大小写改写；外层拼接循环确保被省略项不留下残缺的参数或赋值语法）。若防御分支下 `enum_values` 为空或 `enum_cpp` 为空同样告警省略。
  - **flags 行**（`pd.flags == true`）：属性值须为非空 JSON 字符串数组，每个元素都是字符串且精确属于该行 `enum_values` 列表，且零值成员名 `"None"` 只在数组长度为 1 时单独出现：合法时发射 `<ns_prefix>::<enum_cpp>::A | <ns_prefix>::<enum_cpp>::B`（多项按数组内出现顺序用 ` | ` 连接），`["None"]` 发射 `<ns_prefix>::<enum_cpp>::None`。`[]`、`["None","Underline"]`、元素含 `" | "` 组合串、非字符串元素、未知成员名均 `AURORA_LOG_WARN` 告警并省略该属性赋值。
    - 零值名 `"None"` 的协议依据：**把「所有 flags 枚举的底层值为 `0` 的成员名恒为 `"None"`」写进全库 flags 契约**，并由 `check_enum_traits_sync.py` 在静态扫描中强制校验（当前 4 个 flags 枚举的零值成员全部就叫 `None`，已核实满足）。这样编译期的 `from_string`/`validate`（按 `entries()` 查底层值 `0` 成员）与纯数据驱动的 `codegen`（按契约零值名 `"None"`）口径永久一致，不是特判某个具体类型。
  - **非枚举属性分支保持原逻辑**（`enum_values` 为空的 `float`/`int`/`bool`/`string`/`Color`/`Length` 等按 `emit_prop_value` 现有分支处理，不受本规则影响）。`codegen.h` 中若缺日志宏声明则补 `#include "aurora/core/log.h"`，告警一律走 `AURORA_LOG_WARN`，严禁 `printf`/`std::cout`。
  - **发射集合与默认值说明（修正原提案不实表述）**：`codegen.h` 全文中 `"default"` 与 `default_expr` 字面量出现次数均为 **0**——现有 `codegen` **没有**「与默认值相等则省略该属性赋值」的比较逻辑。发射哪些属性完全由输入快照 `props` 对象中实际存在的键决定：未表态的 `text_overflow` 不出现在 `serialize_props` 快照中，因此不生成赋值；`RichTextEdit.direction` 未表态同理不生成。`default`/`default_expr` 只是 schema 对外自描述字段，`codegen` 不读取它们，提案与 `08-tooling.md` 均按此准确描述，不再写「沿用默认值相等省略」。
  - 同时清理 `codegen.h` 中所有引用已删 18 对 `json_to_*`/`*_to_json` 函数的代码路径（如 `emit_prop_value` 内联分派处），确保删函数后 `codegen.h` 自洽可编译。

- **`ns_prefix` 参数贯通与默认前缀变更**：
  - `codegen.h` 现有公开入口（已核实签名）：
    - `to_code(const Json &node, int indent = 0)`；
    - `to_code(const Json &node, CodeStyle style, int indent = 0)`；
    - `to_code(const Widget &w)`；
    在这三个入口参数列表**末尾**分别追加默认参数 `std::string_view ns_prefix = "aurora"`（`to_code(node, int)` 与 `to_code(node, CodeStyle, int)` 第二参数类型 `int` 与 `CodeStyle` 不同，追加末尾默认参数不产生重载歧义）。内部递归函数 `to_code_expr`、`to_code_di`、`to_code_sb` 与全部 `emit_*` 发射助手参数列表末尾同样增加 `ns_prefix`（内部助手可不带默认实参，由公开入口向下透传）。
  - 性能与实现统一：每个公开入口在函数体开头计算一次 `const std::string ns_qualifier = std::string{ns_prefix} + "::";`（入口统一执行 `const std::string ns_qualifier = (ns_prefix.empty() ? std::string{"aurora"} : std::string{ns_prefix}) + "::";`，并在 doc 注释写明 `ns_prefix` 为空串时按 `"aurora"` 处理），向下透传该 `ns_qualifier` 字符串视图，子节点递归沿用同一 `ns_qualifier`。
  - 把 `codegen.h` 中全部硬编码 `"au::"`（控件类名、`make_shared`、`Node`、`Props` 聚合、枚举、`px`/`fill`/`auto_length` 等 `Length` 构造、`Color` 等所有公共库符号限定前缀）统一改为用 `ns_qualifier` 拼接，不保留任何硬编码 `"au::"` 或 `"aurora::"` 前缀片段（测试中以 `ns_prefix = "my_ns"` 生成产物全文不含 `"au::"` 与 `"aurora::"` 子串作为硬断言）。
  - 默认 `ns_prefix = "aurora"`：产物从原来的 `au::...` 变为 `aurora::...`（完整规范命名空间，不依赖使用方是否定义 `namespace au = aurora;` 别名）；使用者想要 `au::` 前缀时显式传 `ns_prefix = "au"`（此时调用方自行保证 `au` 指向 `aurora`）。
  - 已核实的 5 个外部调用文件（不传 `ns_prefix` 即可编译，但输出文本前缀由 `au::` 变 `aurora::`）：`tools/servers/aurora_mcp.cpp`（`to_code(*tree_v, style)`）、`tools/servers/aurora_cli.cpp`（`to_code(tree, style)`）、`tools/gen/gen_codegen_matrix.cpp`（`au::serialization::to_code(node, style)` 等 3 处）、`src/aurora/inspector/inspector_server.cpp`（`serialization::to_code(node, style)`）、`src/aurora/inspector/inspector_api.cpp`（`serialization::to_code(root.widget())`）。同步更新 `itest_to_code.cpp`、生成代码矩阵快照/期望、inspector 代码生成断言中期望 `codegen` 产物的 `"au::"` 字符串断言为 `"aurora::"`，并新增显式传 `ns_prefix = "au"`（产物统一 `au::` 前缀）与 `ns_prefix = "my_ns"` 的正向测试。**注意严格区分 `codegen` 输出期望与 LSP/测试输入文本**：`itest_aurora_lsp.cpp` 等 LSP 测试里作为用户源码输入的 `"au::Button(...)"` 字符串不改，只改 `codegen` 产物期望。

### `known_enums` 去手抄与 LSP schema 对齐

- **`tools/include/known_enums.h`**（`namespace aurora::tools`）：
  - 现状是 52 行手写的 `enums["Key"] = {...};` 成员名字面量赋值。改造后 `enums` 表**值列表零手抄**：保留 `known_enums() -> std::map<std::string, std::vector<std::string>>` 签名不变，新增 `known_enum_cpp_names() -> std::map<std::string, std::string>`（返回值统一 `std::map<std::string, std::string>`，不用 `string_view` 避免调用方持有 map 生命周期问题）。
  - 内部用一个私有辅助 `build_curated_enums()` 返回包含两张 `std::map` 的结构体（`values` 与 `cpp_names`），由 52 行模板 lambda 调用 `add<E>(key)`（每个 `E` 调用时先从 `EnumTraits<E>::entries()` 把每个 `entry.name` `emplace_back` 进 `std::vector<std::string>` 作为 `values[key]`，再把 `EnumTraits<E>::cpp_qualifier()` 构造为 `std::string` 写入 `cpp_names[key]`）一次性填齐。`known_enums()` 返回 `build_curated_enums().values`、`known_enum_cpp_names()` 返回 `build_curated_enums().cpp_names`（每次调用按值构造局部表返回，**不使用函数级可变 `static` 缓存**，既不共享可变状态也彻底避免 `bugprone-dynamic-static-initializers` clang-tidy 告警）。`tools/include/known_enums.h` 顶部 include 对应的枚举头（含 `enum_traits.h` 已由各枚举头带入）。
  - **策展键集合精确推导（仍是 52 个键，不是 51 个）**：
    - 原 52 键中删除 `"ColorPalette"`（它是 `aurora::colors` 下的常量色板名集合，根本不是 `enum class`），数量 `-1` → 51；
    - 键 `"Curve"` 改名为 `"CurveKind"`（映射 `aurora::CurveKind`，改键名不增减键数），其余键名不变 → 仍 51；
    - **只缺一个属性枚举键 `"OverflowStrategy"`**：把 22 个 `PropCodec` 扁平短名与原 52 键做集合比对，`Alignment`、`DragAxis`、`DrawerSide`、`Orientation`、`SplitterOrientation`、`ToastPosition` 等 21 个早已在原 52 键中（所以原提案中「若还要补其它属性键」的猜测不成立），**唯一不在原 52 键里的是 `"OverflowStrategy"`**（因为原基类 `"overflow"` 的 `layout_prop_type` 是 `"string"`，没触发工具词表覆盖要求）。补入 `add<OverflowStrategy>("OverflowStrategy")` 后回到 **52 个唯一策展键**；
    - 结果：新 52 键集合恰好为「原 52 键 − `ColorPalette` + `CurveKind`（替代 `Curve` 位置）+ `OverflowStrategy`」，包含全部 22 个 `PropCodec` 扁平短名（`webview::WebViewMode` 对应策展键 `"WebViewMode"`），且每个策展键名都等于其映射枚举的 `short_name()`（`CurveKind` 真实 15 个成员已核实为 `Linear, EaseIn, EaseOut, EaseInOut, EaseInSine, EaseOutSine, EaseInOutSine, EaseInQuad, EaseOutQuad, EaseInOutQuad, EaseInCubic, EaseOutCubic, EaseInOutCubic, BounceOut, Custom`，与原手抄 15 项完全一致）。
  - **`cpp_qualifier`（`cpp_name`）与策展键名不等的精确 19 个键**（其余 33 个键 `cpp_qualifier() == key`，`EnumTraits` 自动给出无需手抄；此清单仅用于测试核对与理解，代码中仍全部由 `EnumTraits<E>::cpp_qualifier()` 生成）：
    - `webview::` 1 个：`WebViewMode` → `"webview::WebViewMode"`；
    - `net::` 11 个：`AddressFamily`、`ConnectivityChangeCause`、`ConnectivitySource`、`NetworkState`、`ExportSurface`、`FieldClass`、`LengthByteOrder`、`ProxyKind`、`ShutdownMode`、`TlsVersion`、`WsMessageKind`（各键名加 `"net::"` 前缀即为其 `cpp_name`）；
    - `net::http::` 7 个：`ExchangeLeg`、`HttpStage`、`AuthScheme`、`HttpErrorClass`、`Method`、`ProgressPhase`、`SinkFlow`（各键名加 `"net::http::"` 前缀即为其 `cpp_name`）。
  - 入表规则注释更新：写明「策展表只收录真实公开的 `enum class`，键为该枚举扁平 `short_name()`，值列表与 `cpp_name` 全部由 `EnumTraits` 派生；仅作为工具可配置属性/引用词表的枚举入表，纯内部状态机或常量色板不入表」。删除 `known_enums.h` 头注中的旧行号引用（如 `easing.h:39`）、旧 `Curve`/`ColorPalette` 辩解注释以及对已删函数的引用。

- **`itest_known_enums.cpp` 精确改法**（已核对原文）：
  - 删除 `(void)&aurora::colors::AURORA_WHITE;` 与 `(void)&aurora::colors::AURORA_TRANSPARENT;` 两行常量锚点（同时 grep 该文件确认求和锚点表达式里没有别的 `ColorPalette` 相关项）；
  - `AURORA_TEST_REQUIRE(reg.size() >= 19);` 收紧为 `AURORA_TEST_REQUIRE(reg.size() == 52);`；
  - `AURORA_TEST_CHECK(static_cast<int>(reg.at("KeyCode").size()) == 78);` 改为 `== 102`；保留 `has_value(reg.at("KeyCode"), "D0")` 与 `!has_value(reg.at("KeyCode"), "Digit0")`，新增 `has_value(reg.at("KeyCode"), "KeypadInsert")` 与 `has_value(reg.at("KeyCode"), "Insert")`；
  - 3 处 `reg.at("Curve")` 改为 `reg.at("CurveKind")`（上方注释 `// Curve：` 改为 `// CurveKind：`），`"EaseInOutCubic"`、`"Decelerate"`、`"Spring"` 三个断言值不变（`EaseInOutCubic` 是 `CurveKind` 第 13 个真实成员）；
  - 原 `reg.at("ColorPalette")` 的 3 条成员断言改为 `AURORA_TEST_CHECK(!reg.contains("ColorPalette"));`，并补 `AURORA_TEST_CHECK(!reg.contains("Curve"));` 与 `AURORA_TEST_CHECK(reg.contains("CurveKind"));`；
  - 新增 `reg.at("OverflowStrategy")` 与 `std::vector<std::string>{"Visible", "Hidden", "Clip", "Scroll"}` 相等断言；
  - 保留 `enum_anchors()` 其余锚点与 `known_enums_cover_all_enum_typed_props` 断言原逻辑不动，其中 `is_non_enumerable_type` 集合与规则**不改**：当前非豁免 `props[].type` 恰为 21 个枚举短名（因 `"overflow"` 的 `type` 原是 `"string"` 被 `SCALAR` 豁免），基类 `"overflow"` 的 `type` 改为 `"OverflowStrategy"` 后非豁免 `type` 集合恰好变为 **22 个 `PropCodec` 扁平短名**，全部在新 52 键内，`uncovered` 必为空。

- **LSP 补全与引用解析**（`tools/include/lsp_schema.h`、`lsp_live_schema.h`、`lsp_features.h`，命名空间 `aurora::tools`；已核对源码结构）：
  - `lsp_schema.h` 中 `struct EnumSchema` 现状只有 `std::string name; std::vector<std::string> values;`。新增字段 `std::string cpp_name;`（放末尾，默认空表示等同扁平 `name`）。`lsp_live_schema.h` 构造 `enums` 列表时从 `known_enums()` 与 `known_enum_cpp_names()` 按同一键 `kv.first` 填入 `name = kv.first`、`values = kv.second`、`cpp_name = cpp_map.at(kv.first)`（这样 `cpp_name` 一定非空）。
  - `lsp_schema.h` 中函数现状（已核实原文）：`find_enum(t)` 遍历 `enums` 比 `e.name == t`；`head_segment(t)` 返回**第一个** `"::"` 前的子串；`find_enum_qualified(t)` 现状是 `find_enum(t)` 失败则 `find_enum(head_segment(t))`；`is_known_ref(t)` 现状是 `is_known_component(t) || is_known_enum(t) || is_known_enum(head_segment(t))`。问题在于 `"webview::WebViewMode"` 的 `head_segment` 是 `"webview"` 无法命中扁平键 `"WebViewMode"`，而子命名空间枚举的 `cpp_name`（`"webview::WebViewMode"`）又无法与键 `"WebViewMode"` 对应。
  - 精确修改方案：
    - `find_enum(t)` **保持比 `e.name`** 不变（扁平键唯一，52 键无重名）；
    - 重写 `find_enum_qualified(const std::string &t)` 按以下顺序查找：
      1. `if (const auto *e = find_enum(t); e != nullptr) return e;`（裸扁平键直接命中）；
      2. 剥可选命名空间前缀：若 `t` 以 `"au::"` 开头取 `substr(4)`，若以 `"aurora::"` 开头取 `substr(8)`，得到 `s`（若无上述前缀则 `s = t`）；对 `s` 再执行一次 `if (const auto *e = find_enum(s); e != nullptr) return e;`（支持 `"au::Alignment"` → `"Alignment"`）；
      3. 遍历 `enums` 查找 `!e.cpp_name.empty() && e.cpp_name == s` 的第一项并返回（支持 `"webview::WebViewMode"`、`"au::webview::WebViewMode"`（剥后 `s` 同为 `"webview::WebViewMode"`）、`"net::http::Method"` 等裸枚举类型引用命中 `cpp_name`）；
      4. 若 `s` 含 `"::"`（形如 `<类型路径>::<成员>`）：取**最后一个** `"::"` 前的子串 `qual`（用 `rfind("::")`，不是 `head_segment`），先 `find_enum(qual)` 再按 `e.cpp_name == qual` 查 `enums`，命中即返回（支持 `"au::webview::WebViewMode::Snapshot"` → `s` 为 `"webview::WebViewMode::Snapshot"` → `qual` 为 `"webview::WebViewMode"` 命中 `cpp_name`；`"au::Alignment::Center"` → `qual` 为 `"Alignment"` 命中 `name`）；
      5. 最后回退 `return find_enum(head_segment(t));` 保留原有兜底兼容。
    - `is_known_ref(const std::string &t)` 改为 `return is_known_component(t) || find_enum_qualified(t) != nullptr;`（`find_enum_qualified` 已覆盖 `find_enum(t)` 与 `head_segment` 回退，原逻辑语义全保留并新增 `cpp_name` 匹配）。
    - `lsp_features.h` 的枚举类型补全：在 `au::` 后触发的枚举类型补全项中，`label` 与插入文本使用 `e.cpp_name.empty() ? e.name : e.cpp_name`——用户在编辑器已输入 `au::` 后再补全，插入 `"Alignment"` 得到 `au::Alignment`（扁平根枚举 `label` 仍为 `"Alignment"`，`itest_aurora_lsp.cpp` 现有 `has_item_kind(items, "Alignment", "Enum")` 断言不破），插入 `"webview::WebViewMode"` 得到 `au::webview::WebViewMode`（不再生成不存在的 `au::WebViewMode`）。非 `au::` 裸上下文中的枚举类型补全保持原有 `label` 规则不变。组件补全与 `Rewrite ...` code action 中的 `"au::"` 字符串属于组件重构逻辑，**保持原样不动**。
    - 成员补全、`validate_enum_values` 与枚举 hover：
      - `lsp_features.h` 中已有两处成员补全/校验调用 `schema.find_enum_qualified(ename)`，确保向回抓取 `ename` 时能抓完整限定名（若当前只抓了最后一个 `::` 前的单段标识符，`WebViewMode` 扁平键仍在 52 键内可命中；为支持任意非策展嵌套限定路径，扩展为向回跳过连续的 `标识符::` 段后传完整限定串给 `find_enum_qualified`）。
      - `validate_enum_values` 现状在文本中扫描每个 `"::"`，只向回抓连续 `is_ident_char` 得到 `ename`（如 `"au::net::http::Method::Delete"` 抓得 `"Method"`，碰巧 52 键里有 `"Method"`；但若子命名空间短名不在扁平键或发生歧义就会解析错类型）。改为：从当前 `"::"` 位置 `i` 向回扩展抓取完整限定标识符序列（每循环先跳一段 `is_ident_char` 得到末段，若再往前紧邻 `"::"` 则跨过该 `"::"` 继续向回抓上一段标识符），截出的完整串剥掉开头可选的 `"au::"`/`"aurora::"` 后作为 `ename` 调 `schema.find_enum_qualified(ename)`（对 `"au::webview::WebViewMode::Bogus"` 抓到 `"webview::WebViewMode"` 经 `cpp_name` 精确命中 `WebViewMode`）；`vname` 仍取当前 `"::"` 后的标识符，与 `en->values` 做精确比对，非法成员名报错逻辑不变。若遇到的是组件限定（如 `"au::Button::..."`），`find_enum_qualified` 返回 `nullptr` 照旧不报错。
      - 枚举 hover 的文本格式 `"**enum " + e->name + "**\nvalues: ..."` **保持不变**（`itest_aurora_lsp.cpp` 现有 `"enum Alignment"` 断言不破）。
  - `tests/integration/itest_aurora_lsp.cpp` **现有断言一行不改全部保留**，新增以下断言（成员名均已核实真实存在：`WebViewMode` 成员为 `Interactive`/`Snapshot`，`net::http::Method` 成员为 `Get`/`Head`/`Post`/`Put`/`Patch`/`Delete`）：
    1. 构造触发 `au::` 枚举补全的文档，断言存在 `label` 为 `"webview::WebViewMode"` 且 `kind` 为 `"Enum"` 的补全项，且不存在 `label` 等于 `"WebViewMode"` 且 `kind` 为 `"Enum"` 的补全项；断言枚举补全项列表不含 `"ColorPalette"`、含 `"CurveKind"` 且不含旧键 `"Curve"`；原有 `"Alignment"` 枚举补全断言继续通过。
    2. `schema.find_enum_qualified("au::webview::WebViewMode::Snapshot")` 非空且 `name == "WebViewMode"`；`schema.is_known_ref("au::webview::WebViewMode::Snapshot")` 为 `true`；`schema.find_enum_qualified("au::net::http::Method::Delete")` 非空且 `name == "Method"`。
    3. `validate_enum_values("au::webview::WebViewMode::Snapshot", schema)` 返回空 vector，`validate_enum_values("au::webview::WebViewMode::Bogus", schema)` 非空且消息含 `"Bogus"`；`validate_enum_values("au::net::http::Method::Delete", schema)` 为空、`validate_enum_values("au::net::http::Method::BogusMethod", schema)` 非空；原有 `validate_enum_values("au::Alignment::Sideways", ...)` 非空与 `"au::Alignment::BottomCenter"` 为空断言继续通过。
    4. 对 `au::webview::WebViewMode::` 后的成员补全断言含 `"Interactive"` 与 `"Snapshot"`（`kind == "EnumMember"`）。

- **`aurora_api.json` 刷新与 token 预算**：通过构建目标 `cmake --build build --target aurora_api_json`（`aurora_api_json` 目标定义在 `cmake/AuroraToolGenerators.cmake`）刷新 `props`/`enums`/`error_codes` 等段。顶层 `enums` 由 `api_schema.h`/`gen_api.cpp` 直接遍历 `known_enums()` 生成 `{name, values}`（前面已核实 `gen_api.cpp` 与 `api_schema.h` 无需改函数签名，也没有硬编码 `"Curve"`/`"ColorPalette"` 键名；若实施中 grep 到其它工具源硬编码 `"Curve"` 作为策展键名，同步改 `"CurveKind"`）。新增 `enum_cpp`、少量 `"flags": true`、基类 `overflow` 的 `enum` 列表与 `GeneralInvalidEnumValue` 会增加字节数，落地实测 `aurora_api.json` 字节数与 `tools/check/check_api_budget.py` 的 token 估算值，确认 `TOKEN_BUDGET = 75000` 达标、`check_gen_api_merge`、`check_api_schema_sync` 通过；`enum_cpp` 只在枚举属性（`enum_cpp` 非空）时输出，`flags` 只在 `true` 时输出，已是稀疏最小形态。

### 历史裁决取代、正式规格回写与体量基线纪律

- **取代的历史裁决与条款**（在相关规格段落注明「自本提案起被取代」并指向本提案需求 ID `SPEC.API.STRONG-TYPES.001` 与本目录提案，代码注释不写提案编号或目录短名）：
  - `codespec/CODING_STANDARDS.md` 旧枚举命名条款中「枚举成员不得以 `k` 为前缀」或与之冲突的条款说明：本库成员本为大驼峰 PascalCase，无 `k` 前缀问题，仅补齐「公开枚举成员必须满足 `^[A-Z][A-Za-z0-9]*$`（由 `check_naming_conventions` 对 `aurora_api.json` 校验，本批把 `KeyCode` 23 个 `KP_*` 成员改名 `Keypad*` 使全库 154 个公开枚举 0 例外）」与「公开 `enum class` 默认在定义处用 `AURORA_ENUM_STRINGIFY`（flags 用 `AURORA_ENUM_STRINGIFY_FLAGS`）登记 `EnumTraits`」；
  - `codespec/CODING_STANDARDS.md`「错误处理/容错约定」中 `props_io.h` 类 `json_to_*` 宽容回退旧裁决、`Error` 紧凑结构 64 字节旧上限：取代为统一 `from_string`（`Result<E>` + 零分配静态 hint）与属性写路径 `PropCodec::validate` 拒写诊断，尺寸上限改 72 字节；
  - `codespec/SPECIFICATIONS.md` 强类型与描述符 `enum_values`/`type` 约定、`ARCHITECTURE.md` 序列化往返与 `Error` 尺寸不变量、`04-widget.md` 属性编解码与 `props_io` 序列化契约、`08-tooling.md` 的 `codegen` 发射契约与 `known_enums`/LSP 契约、`ERROR_CATALOG.md`（由生成器自动再生成，不手改）：统一回写本批契约。

- **正式规格文档逐条精确回写**：
  - `codespec/SPECIFICATIONS.md`：版本章节按 `CHANGELOG.md` 顶部 `currentVersion` 当前值新增 12.5 节 alpha.13 破坏性摘要条目（枚举线名统一为成员名、`KeyCode` 23 个成员标识符改名、18 对 JSON 函数删除、4 个非模板 `to_string` 移除并改名 `domain_slug`/`kind_slug`/`severity_slug` 等、`WindowState`/`WindowMode` 非模板 `to_string` 删除并由泛型接管、`AssetKind`/`ValueKind` 的 `to_string` 改名为 `asset_kind_text`/`cli_value_kind_text`、text 溢出属性键改 `"text_overflow"`、`props[].type` 的 `overflow` 改 `"OverflowStrategy"`、`codegen` 默认前缀改 `aurora`、策展键 `Curve`→`CurveKind` 与删除 `ColorPalette`、严格模式注释口径修正等）；§5 扩展既有需求 ID **`SPEC.API.STRONG-TYPES.001`**（原为强类型 + 单位标注 + 编译期校验；现补入公开 `enum class` 在定义处登记 `EnumTraits`，泛型 `to_string`/`from_string` 唯一成员名解析契约，flags 字符串 `" | "` 与 JSON 数组双形态契约，枚举属性写路径只经 `validate` 拒写诊断，错误候选提示零堆分配，18 对枚举 JSON 转换函数与宽容回退移除，代码生成只认 schema 三键域且不猜类型）。`01-core.md`/`08-tooling.md`/`ARCHITECTURE.md` 对应需求/约束处交叉引用该 ID。
  - `codespec/ARCHITECTURE.md`：更新 `Error` 尺寸不变量为 `sizeof(Error) <= 72`（字段含 `static_hint_` 静态候选视图、`detail_` 懒分配不变、移动后源 `hint()` 为空）；更新错误处理与属性反序列化不变量（普通枚举成员名 `to_string`/`from_string`、flags 字符串与 JSON 数组分离、`prop_bare_checked` 统一走 `validate` 并经 `Diagnostics::degraded(const Error&, DiagnosticContext)` 保留 `ErrorCode` 与候选 hint、`KeyCode` 快捷键线名与成员名分离）；注明被取代旧裁决。
  - `codespec/CODING_STANDARDS.md`：枚举成员命名规则补全大驼峰且允许数字字母后缀（禁下划线，如 `Keypad0`、`D0`、`F12`、`H4`、`LTR`、`P3ColorSpace` 等既有合规名；`check_naming_conventions` 的 `PASCAL_RE` 以实际正则规则为准，文档描述与它一致）；`from_string`/`to_string` 命名空间归属（`aurora::` 泛型，调用方按需 `using aurora::to_string` 或限定调用）；禁止在枚举上再新增按枚举定制的非模板 `to_string` 或 `xxx_to_json`/`json_to_xxx`；静态提示与 `std::string_view` 生命周期纪律；`#include` 顺序与 `.clang-format`（120 列）、注释 `///` 规则按现行标准执行。
  - `codespec/specification/01-core.md`：`Error` 尺寸门禁改 72、静态候选 hint 优先级（`Detail::hint` → `static_hint_` → 表内 `hint_of` → 空）与移动后源 `hint()` 为空说明、`make_error_static_hint` 用法、新错误码 `GeneralInvalidEnumValue`、`Error::to_json` 的 `"code_enum"` 仍为枚举成员名而 `"severity"`/`"domain"`/`"kind"` 仍为 `domain_slug` 等给出的小写线名（两者来源分开表述）、`format_message` 零分配参数查找、`AURORA_ENUM_STRINGIFY` 与 `AURORA_ENUM_STRINGIFY_FLAGS` 用法（含子命名空间枚举与嵌套枚举完整作用域宏类型参数写法）、`aurora::JsonType`（原 `aurora::json::Type`）。
  - `codespec/specification/04-widget.md`：属性编解码改为 `EnumPropCodec<E>` 基座 + `AURORA_PROP_ENUM_CODEC`（22 个枚举特化分布写清），手写控件枚举属性（含基类 `overflow`）成员名读写与 `detail::read_enum_prop` 拒写诊断语义；flags 属性 JSON 数组形态与 `json_type: "array"`；`PropDescriptor` 新增 `enum_cpp`/`flags` 及稀疏输出规则；`Text` 的 `text_overflow` 键与 `Widget` 的 `overflow` 键解耦、`text_overflow` 的 `default`/`default_expr` 精确规则（未表态时 `default` 为 `"Clip"` 而非 `default_expr`）、`Drawer`/`Splitter`/`ToastHost`/`Stack`/`RichTextEdit`/`Dismissible` 描述行对齐说明、`ToastHost` 补齐 `deserialize_props`、`Drawer.side`/`RichTextEdit.direction` 旧值宽容回落废除。
  - `codespec/specification/08-tooling.md`：
    - `codegen` 只读 schema `enum`（`enum_values`）、`enum_cpp`、`flags` 三键生成枚举表达式（`type` 仅作扁平分类与可赋值性判断，不作枚举 C++ 类型名来源），精确成员名匹配、无忽略大小写、无旧数字/小写回译、无 `enum_type_for_key` 静态表，非法枚举值 `AURORA_LOG_WARN` 告警并省略该属性赋值；发射集合由输入快照键决定（无「默认值相等省略」逻辑）；`ns_prefix` 参数默认 `"aurora"`（输出 `aurora::...`），支持调用方传 `"au"`；props 行 `text_overflow`/`overflow` 各自精确映射 `TextOverflow` 与 `OverflowStrategy`；
    - `known_enums` 52 个策展键全部由 `EnumTraits` 派生（`CurveKind` 取代 `Curve`、删 `ColorPalette`、增 `OverflowStrategy`），新增 `known_enum_cpp_names()`；LSP `EnumSchema` 增加 `cpp_name`、`find_enum_qualified` 支持 `au::`/`aurora::` 与多级子命名空间限定解析、`au::` 后枚举类型补全用 `cpp_name`、`validate_enum_values` 抓完整限定链校验成员；
    - `GeneralInvalidEnumValue` 错误码说明、错误码由 CMake 模块单一真源生成（`tools/gen/gen_error_codes.cpp` 删除说明记入提案与 CHANGELOG，不写进 `08-tooling.md` 现行架构契约段落）；
    - `docs/` 与 `codespec/` 现状中没有名为 `SIZE_BUDGET` 的文件，也不存在 `cpp_p10`/`cpp_p90` 体量阈值基线；`08-tooling.md` 对应行号现为函数表而非体量阈值。因此不虚写、不新增不存在的体量基线，仅以门禁 `check_doc_budget` 与现有 `check_api_budget`（`TOKEN_BUDGET = 75000`）为体量判据；`Error` 尺寸仍由 `sizeof(Error) <= 72` 静态断言守住。
  - `codespec/ERROR_CATALOG.md`：由 CMake 生成器自动再生成（新增 `general-invalid-enum-value` 条目），不手工编辑。
  - `CHANGELOG.md`：在 `currentVersion`（`1.0.0-alpha.13`）的 `### Breaking Changes` 与 `### Added` / `### Fixed` 节用仓库现行中文详细风格逐条写全破坏性变更与迁移路径（含：154 个公开枚举新增 `to_string`/`from_string` 与 18 对 JSON 函数删除的替换写法、小写/kebab/`"700"` 旧线名迁移对照表要点、`KeyCode` 23 个 `KP_*` 标识符改 `Keypad*` 但 `key_name` 字符串不变说明、`ErrorCode`/`ErrorDomain`/`ErrorKind`/`ErrorSeverity` 的非模板 `to_string` 移除与 `domain_slug`/`kind_slug`/`severity_slug` 迁移、`WindowState`/`WindowMode`/`AssetKind`/`ValueKind` 四个改名对照、`aurora::json::Type`→`aurora::JsonType`、`Text` 的 `overflow()`/`set_overflow()`/属性键迁移到 `text_overflow()`/`set_text_overflow()`/`"text_overflow"`、基类 `overflow` 属性 JSON 值由小写改成员名、`props[].type` 对 `overflow` 由 `"string"` 改 `"OverflowStrategy"`、`codegen` 默认 `ns_prefix` 由 `"au"` 改 `"aurora"`、`known_enums` 键 `Curve`→`CurveKind` 与 `ColorPalette` 删除、`sizeof(Error)` 56→72）。`currentVersion` 保持不变（不借本提案改版本号字段）。

### 新门禁 `check_enum_traits_sync` 设计

新建静态脚本（短名 `check_enum_traits_sync.py`，完整待建路径见下方文本块）并注册为 CTest `check_enum_traits_sync` 与 `tools/check/declared_gates.txt`（受 `check_declared_gates` 校验，声明须真实注册进 CTest）：

```text
tools/check/check_enum_traits_sync.py
include/aurora/core/enum_traits.h
tests/unit/utest_enum_traits.cpp
```

脚本零第三方依赖（仅 Python 标准库），全部输出（`stdout`/`stderr`）纯 ASCII（违规标识符本身为 ASCII，若读到非 ASCII 文件内容用 `backslashreplace` 转义后输出），退出码非零即失败。检查规则如下（脚本内置 13 个非公开豁免项的精确限定名 + 豁免原因常量表，**不写开放式条件、不做可选放行**）：

1. **完整字符级词法与作用域/访问区扫描器（不用单行正则直接数枚举）**：先剥离 `//` 行注释与 `/* */` 块注释（保留换行符以维持大括号行位置语义，但比对时不依赖行号输出），再剥离 `"..."` 字符串字面量与 `'...'` 字符字面量内容（正确处理 `\"` 等转义）；随后做 `#ifdef`/`#ifndef`/`#if`/`#elif`/`#else`/`#endif` 栈追踪：对每个 `enum class` 记录它出现的 `#ifdef AURORA_BACKEND_GPU_WGPU` 等条件宏上下文（用于核对其登记宏在同一条件块内）与当前命名空间栈、类/结构体栈、当前类作用域访问标签栈（进入 `class` 默认 `private`、进入 `struct` 默认 `public`，遇到类内顶层分号前的 `public:`/`private:`/`protected:` 标签切换）。在 `include/` 全部 `.h`/`.hpp` 与 `src/` 手写源文件以及生成的 `include/aurora/core/error_codes.gen.h`（若 configure 已生成；未生成时按 `codespec/errors.toml` 已知 4 个生成枚举 `ErrorCode`/`ErrorDomain`/`ErrorKind`/`ErrorSeverity` 补核，生成物存在则以生成物文件枚举定义为准）中识别全部 `enum class Name`。
2. **总数对账（精确值硬断言，防漏扫多扫）**：断言词法扫描得到的 `enum class` 全集恰为 **167 个**（163 手写 + 4 生成）；其中属于 13 个豁免项的恰为 **13 个**，其余公开可登记集合恰为 **154 个**（150 手写 + 4 生成）。13 个豁免项集合与实际非公开集合双向差集必须都为空（少一个豁免说明私有枚举被改了可见性、多一个豁免说明新增了未登记公开枚举，两者都直接报错并列出类型限定名）。在 154 个公开枚举的每个定义处所属命名空间与同一条件编译块内，必须找到对应的 `AURORA_ENUM_STRINGIFY(<枚举名或类内嵌套限定名>, ...)`（非 flags）或 `AURORA_ENUM_STRINGIFY_FLAGS(...)`（flags）宏调用恰好一次；在豁免的 13 个类型上必须零 `EnumTraits` 特化/登记宏。
3. **宏实参顺序、作用域限定与成员表逐项一致**：解析每个 `enum class` 体内按声明顺序的枚举项名字列表（忽略 `= ...` 初始值表达式，正确处理嵌套括号内的逗号、位运算表达式）与对应登记宏第一参之后的可变参数列表（宏第一参为类型名，后续每项形如 `E::Member`）：断言 ① 参数个数严格相等（数量不一致同时由 `enum_traits.h` 的 `static_assert` 在编译期兜底）；② 宏第 `i` 项的限定前缀解析到该枚举类型（允许写 `Type::Member`、`aurora::...::Type::Member`、`Outer::Inner::Member` 等可编译限定形式，取其最后一段 `Member` 校验即可，完整类型一致性由 C++ 编译器类型检查保证），且第 `i` 个 `Member` 名**逐字等于枚举声明的第 `i` 个成员名**——这保证 `EnumTraits::entries()` 的顺序恒等于源码声明序（`to_string` 返回、flags 拼接顺序、`key_name` 无关性、`hint` 候选顺序全靠这一条锁死，防止手抄 `B, A` 顺序错位）。同时断言所有 150 手写 + 4 生成的公开枚举没有任何成员值重复导致 `to_string` 歧义到无法反映的项——单值枚举成员值可重复（`to_string` 返回第一个匹配声明序成员名），但门禁在文档中记录此规则并在 `utest_enum_traits` 固定全库单值枚举无别名值的现状或仅对冲突值白名单放行；更简单稳妥做法：门禁只校验名称列表一致与成员唯一性（名称天然唯一），单值重复值由 `utest_enum_traits` 全库往返抽样覆盖。为免误伤合法的同值别名，**门禁不强制非零值互不相同**，只强制成员名列表与声明序逐项相同；而 flags 额外强制「零值成员存在且名为 `None`、其余每个成员底层值为 `1 << n` 单比特位且互不重叠、无重复底层值」（因 C++20 静态脚本解析常量表达式求值对 `1U << 2U` 等简单移位/数值字面量可实现一个微型安全表达式求值器处理十进制/十六进制整数字面量、`U`/`UL` 后缀、`<<`、`|`，无法静态求值的 flags 初值表达式报错提示写成简单常量位表达式——已核实当前 4 个 flags 枚举全部初值都是 `0` 或 `1U << nU` 简单字面量，零静态求值困难）。
4. **三键域唯一性与重名规则**：① 全部 154 个公开枚举的相对 `aurora` 的 `cpp_qualifier()`（由命名空间栈+外层类栈+枚举短名拼出，如 `webview::WebViewMode`、`SvgShape::Kind`、`JsonType`、`SvgShape` 外的 `rhi::WgpuRhiOptions::Backend` 等）两两唯一（154 项集合大小断言 `== 154`）；② 脚本同时从 `known_enums.h` 解析 `add<...>("...")` 策展键断言策展键集合恰为 **52** 个且唯一，且 52 个策展键名都对应已登记的公开枚举 `short_name()`；③ `props.h` 中 `AURORA_PROP_ENUM_CODEC(...)` 调用恰为 **15** 个、`button.h` 恰为 2 个、`divider.h` 恰为 1 个、`web_view.h` 恰为 1 个、`drawer.h`/`splitter.h`/`toast.h` 各 1 个，共 **22** 个 `PropCodec` 枚举特化，其映射枚举的 `short_name()` 集合大小恰为 **22**（扁平 `props[].type` 在枚举属性域内无歧义）。`Kind`×5、`Operation`×2 的嵌套短名重名允许存在，因为它们不进 `known_enums`、不进 `PropCodec`。
5. **`KeyCode` 专项对账与旧符号清零**：
   - 校验 `KeyCode` 宏登记项数与成员数均为 **102** 且逐项声明序一致；`keycode.h` 中**零** `KP_` 前缀枚举成员（23 个已改 `Keypad*`）；`key_name_switch` 全部 `case KeyCode::<新名>:` 使用合法新成员名（无残留 `case KeyCode::KP_...`），且 `"0"`–`"9"`、`"KP_*"`、`"Enter"`、`"Space"` 等 `key_name` 返回字符串字面量集合与基线键名集一致（保证快捷键字符串未随枚举标识符漂移）；源码中若保留 `AURORA_KEY_NAME_TABLE_SIZE` 断言则核对 `key_name_switch` 的 `case` 数等于 102；
   - 全仓 `include/`、`src/`、`tools/`、`tests/`、`examples/`（排除变更提案目录 `codespec/changes/` 与 `CHANGELOG.md` 历史文本）扫描：18 对（36 个）被删 `*_to_json`/`json_to_*`/`mode_from_json` 函数名零声明零调用；`enum_type_for_key`/`emit_font_weight`/`emit_text_decoration`/`same_ignore_case`/`identifier_shaped` 在 `codegen.h` 零出现；`KeyCode` 的 `key_name_switch` 不再被 `EnumTraits` 特化或宏生成反向依赖；不存在已登记公开枚举的非模板 `to_string` 重载声明（`ErrorCode`/`ErrorDomain`/`ErrorKind`/`ErrorSeverity` 等已删位置复核）。

### 文件落点总表

- **新增**：`enum_traits.h`、`check_enum_traits_sync.py`、`utest_enum_traits.cpp`（路径见上一节文本块）。另在 `src/aurora/core/` 不新增 `.cpp`（`make_error_static_hint` 定义放进现有 `src/aurora/core/result.cpp`，`enum_traits.h` 全部模板/宏逻辑头内联）。若新增其它 `.cpp` 需刷新 CMake GLOB（`CONFIGURE_DEPENDS` 会自动感知），本批不新增源文件无需重跑 GLOB。
- **修改核心与错误码**（短名）：
  - `include/aurora/core/result.h`、`src/aurora/core/result.cpp`：`static_hint_` 字段与位置、`make_error_static_hint`、4 个特殊成员函数、`hint()` 优先级与移动源清空、`Error::to_json` 线名与成员名分离（`domain_slug`/`kind_slug`/`severity_slug`）。
  - `codespec/errors.toml`、`cmake/aurora_gen_error_codes.cmake`、`include/aurora/core/error_codes.gen.h`（构建生成）、`include/aurora/core/enum_traits.gen.h`（构建生成）、`codespec/ERROR_CATALOG.md`（生成）：新码 `GeneralInvalidEnumValue`、4 个非模板 `to_string` 移除并新增 `domain_slug`/`kind_slug`/`severity_slug`、4 个 `EnumTraits` 特化发射、`format_message` 零分配线性比较。
  - 删除死文件 `tools/gen/gen_error_codes.cpp`（现存文件，本批删除）。
  - `include/aurora/core/diagnostics.h`、`src/aurora/core/diagnostics.cpp`：`degraded(const Error&, DiagnosticContext = {})`、共享 context 应用辅助、严格模式过时注释修正（`StrictMode`/`on_strict_failure` 口径）。
  - `include/aurora/core/json.h` 与全仓 `json::Type` 引用处（含 `include/aurora/widget/props_io.h`、`src/`、`tests/` 等）：`json::Type` 改名 `aurora::JsonType` 并登记 `EnumTraits`。当 `src/aurora/core/json/value.cpp` 含该枚举引用时只做精确最小增量替换，完整保留工作区已有的 3 处未提交修改。
  - `include/aurora/core/enums.h`：`TextAlign`、`TextOverflow`、`OverflowStrategy`、`FontWeight`、`FontStyle`、`MainAxisSize`、`MainAxisAlignment`、`CrossAxisAlignment`、`BoxFit`、`StackFit`、`TextDecoration`（flags）等定义处登记 `EnumTraits`；`include/aurora/animation/easing.h` 登记 `CurveKind`；`include/aurora/window/window_state.h` 登记 `WindowState`/`WindowMode` 并删除同文件两个非模板 `to_string`（成员名与原返回串逐字一致，由泛型 `aurora::to_string` 接管，返回类型变 `std::string_view`、越界返回 `""`）。
- **修改事件、窗口、资产、值系统与存储**：
  - `include/aurora/event/keycode.h`：23 个 `KP_*` 标识符改 `Keypad*`、`key_name_switch` case 标签同步、`KeyCode` 102 项宏登记、声明序注释改写；
  - 上述 14 个 `KeyCode` 引用文件（`keycode.h` 加 `event/event.h` + 7 个平台映射/快捷键 `.cpp`/`.h` + 6 个 `utest_*.cpp`）做 23 个完整旧标识符整词替换；
  - `include/aurora/event/event.h`（`ModifierKey` flags 等）、`include/aurora/event/gesture.h`（`DragAxis`）；
  - `include/aurora/asset/manifest.h` 与 `src/aurora/asset/manifest.cpp`：删除 `namespace aurora::asset` 的非模板 `to_string(AssetKind)`，新增 `asset_kind_text(AssetKind) noexcept -> std::string_view`，并把 `src/aurora/asset/loader.cpp`（2 处错误参数 `"kind"`）、`src/aurora/asset/manager.cpp`（2 处：错误参数 `"kind"` 与缓存键拼接）、`src/aurora/asset/manifest.cpp`（清单 `"kind"` 写入）共 5 处调用点改为 `asset_kind_text`；
  - `include/aurora/cli/args.h` 与 `src/aurora/cli/args.cpp`：删除 `namespace aurora::cli` 的非模板 `to_string(ValueKind)`，新增 `cli_value_kind_text(ValueKind) noexcept -> std::string_view`，并把 `src/aurora/cli/args.cpp`（`"kind"` 参数构造 2 处、`value_kind_from_name` 内部比对）与 `src/aurora/cli/command.cpp`（3 处：`spec_invalid` 消息与 `schema_json` 两处）调用点改为 `cli_value_kind_text`；
  - `src/aurora/core/result.cpp`：`Error::to_json` 4 处线名与成员名分离——`code_enum` 用成员名（显式写 `aurora::to_string(code_enum)`），`severity`/`domain`/`kind` 分别改 `severity_slug(severity)`/`domain_slug(domain())`/`kind_slug(kind())`，序列化输出线名逐字不变。
- **修改全部公开枚举头与 13 豁免确认**：90 个手写头文件内的 150 个公开手写枚举在各自定义后加登记宏（非公开 13 个不加，且确保 `enum_traits.h` 可被各登记头包含——各公开枚举所在头自行 `#include "aurora/core/enum_traits.h"`，避免依赖调用方先包含）；15 个公开类内嵌套枚举的宏放在外层类闭合之后同名命名空间内；`rhi::WgpuRhiOptions::Backend`/`LinuxHost` 登记与枚举同处 `#ifdef AURORA_BACKEND_GPU_WGPU` 块内；13 个豁免类型所在文件不加宏但注释或门禁豁免表保持一致。
- **修改 widget / serialization / codegen / 工具 / LSP**：
  - `props.h`（`EnumPropCodec<E>` 新基座、`AURORA_PROP_ENUM_CODEC`、15 个枚举特化、删 `snap_alignment` 等旧函数指针绑定、`prop_entry` 填 `enum_cpp`/`flags`、`prop_bare_checked` 改 `Diagnostics::degraded(checked.error(), {.where = entry.name})`、include `alignment.h`/`gesture.h`/`enum_traits.h`）；
  - `props_io.h`（删 13 对枚举 JSON 函数、删 `validate_enum_string` 相关注释、非枚举 JSON 函数保留）；`descriptor.h`（`PropDescriptor` 末尾加 `enum_cpp`/`flags`）；`descriptor.cpp`（`descriptor_to_json` 稀疏写 `enum_cpp`/`flags`）；`serialization.cpp`（`layout_prop_type` 的 `overflow` 改 `"OverflowStrategy"`、`build_component_schema` 第二循环补 `overflow` 的 `enum`/`enum_cpp`）；
  - `widget.h`（include `diagnostics.h`/`enum_traits.h`、`detail::read_enum_prop`、`Widget` 的 `overflow` 读写改造）；
  - `button.h`（2 个枚举特化换宏、删 2 对函数、`ButtonVariant`/`ButtonSizeTier` 序列化与描述）、`divider.h`（1 个特化换宏、删 1 对函数、`Orientation` 序列化/读写与描述对齐成员名）、`web_view.h`（1 个特化换宏、删 `mode_to_json`/`mode_from_json`、`WebViewMode` 读写与描述对齐）；
  - `drawer.h`/`drawer.cpp`、`splitter.h`、`toast.h`、`stack.h`、`dismissible.h`（按手写收口各节精确改）、`rich_text_edit.cpp`（`direction` 三处对齐）、`text.h`/`text.cpp`（`text_overflow` 改名与撞键清理）；
  - `chart_common.h`/`chart_common.cpp`（或 `LegendPosition` 转换实际所在 `.cpp`）：删 `legend_position_to_json`/`json_to_legend_position`、`ChartLegendSpec` 改用 `aurora::to_string`/`from_string`；所有原调用这 18 对函数的控件 `.h`/`.cpp` 按迁移映射表改；
  - `codegen.h`（收敛 5 标识符与局部 `PropDescriptor` 加字段、`enum`/`enum_cpp`/`flags` 驱动发射、告警省略非法值、`ns_prefix` 默认 `"aurora"` 并透传替换全部 `"au::"`）；外部 5 个 `to_code` 调用文件核对无需改参数但核对测试期望；
  - `tools/include/known_enums.h`（52 策展键 `EnumTraits` 派生 + `known_enum_cpp_names`）、`tools/include/lsp_schema.h`、`tools/include/lsp_live_schema.h`、`tools/include/lsp_features.h`；若 `api_schema.h` 自行拼 props 字段则补 `enum_cpp`/`flags`；若 `tools/gen/gen_api.cpp` 有硬编码策展旧键则同步改。
- **修改测试与门禁注册**：
  - 新增 `utest_enum_traits.cpp`（`AURORA_TEST_CASE` 静态注册且套件名等于文件 stem `"utest_enum_traits"`，feature 宏未开启的枚举用 `AURORA_TEST_SKIP`）；
  - 修改 5 处 `sizeof(Error)` 64→72 位置中的 2 个测试文件（`utest_result.cpp`、`utest_diagnostics.cpp`），以及 `utest_error_codes.cpp`、`utest_diagnostics.cpp`（`domain_slug`/`kind_slug`/`severity_slug` 与错误码断言）、`utest_value.cpp`、`utest_props*.cpp`/`itest_prop_validation.cpp`/`itest_props_constraint.cpp`（`validate_enum_string` 移除与 `from_string`/`validate` 拒写诊断断言迁移）、手写 6 处控件序列化相关测试与 `Text` 相关测试、`itest_known_enums.cpp`、`itest_aurora_lsp.cpp`（只加不改旧断言）、`itest_to_code.cpp` 与 codegen 矩阵期望、`itest_api_json_integrity.cpp`（`props[].type` 解析断言与 `enum_cpp`/`flags` 校验）等；
  - `CMakeLists.txt`（注册新测试与 `check_enum_traits_sync` CTest 目标，遵循仓库既有 `utest_*`/`check_*` 注册模式）、`tools/check/declared_gates.txt`（新增 `check_enum_traits_sync` 行）；
  - `aurora_api.json` 由 `cmake --build build --target aurora_api_json` 生成刷新，不手改。
- **修改文档**：`codespec/SPECIFICATIONS.md`、`ARCHITECTURE.md`、`CODING_STANDARDS.md`、`codespec/specification/01-core.md`、`04-widget.md`、`08-tooling.md`、`codespec/errors.toml`（配置非文档但同批）、`codespec/ERROR_CATALOG.md`（生成）、`codespec/INDEX.json` 与根 `llms.txt`（只由 `python tools/gen/gen_codespec_index.py --write` 生成，不手改）、`CHANGELOG.md`。文档变更后按门禁要求跑 `gen_codespec_index.py --write`。
- **不改清单**：`third_party/` 零改动；13 个豁免私有/`detail` 枚举定义与访问级别不动；非枚举转换函数、领域函数（`key_name`/`key_code_from_name`/`early_view_to_string`/`guess_paragraph_direction`）保留；历史已归档/已提议的其它 `codespec/changes/*/proposal.md` 正文与历史 `CHANGELOG` 条目不回改；`src/aurora/core/json/value.cpp` 的用户既有未提交 3 处改动原样保留。

### 分层落地顺序

为让每一步都可编译验证、不把未定义符号留在中间提交点（内部按有序步骤推进，但不在代码、注释或 `codespec/` 写任何阶段编号字样），按以下依赖顺序连续实施：

1. **core 地基先行**：落 `enum_traits.h`；在 `errors.toml` 加 `GeneralInvalidEnumValue` 并同步改 `aurora_gen_error_codes.cmake`（4 个非模板 `to_string` → `domain_slug`/`kind_slug`/`severity_slug` + 4 个 `EnumTraits` 特化 + `format_message` 零分配），删 `tools/gen/gen_error_codes.cpp`；落 `Error::static_hint_`、`make_error_static_hint`、4 个特殊成员函数、`hint()` 优先级与 `to_json` 线名分离，同步 5 处 `sizeof(Error)` 门禁为 `<= 72`；落 `Diagnostics::degraded(const Error&, DiagnosticContext = {})` 与过时注释修正；`json::Type` 改 `aurora::JsonType`（最小增量保护 `value.cpp` 未提交改动）；`WindowState`/`WindowMode` 的非模板 `to_string` 删除并由泛型接管（成员名与原串一致）；`AssetKind`/`ValueKind` 改名为 `asset_kind_text`/`cli_value_kind_text` 并迁完 11 处调用点（asset 5 处、cli 6 处）。此步跑 `core` 相关单测与错误码相关门禁，确保 error `to_string` 引用零残留。
2. **全量枚举登记与 `KeyCode` 改名**：在 90 个手写头给 150 个手写公开枚举加 `AURORA_ENUM_STRINGIFY`/`AURORA_ENUM_STRINGIFY_FLAGS`（同头补 `#include "aurora/core/enum_traits.h"`，15 个嵌套枚举在类外命名空间放宏，2 个 wgpu 枚举放原条件编译块内，13 个豁免不加），生成头 4 个枚举由 CMake 模板发射特化；同时把 `KeyCode` 23 个 `KP_*` 改 `Keypad*` 并在 14 个引用文件做整词替换、补全 `KeyCode` 102 项登记宏、改写顺序注释。跑 `check_naming_conventions`（先刷 `aurora_api.json` 或在测试后跑）确认 `KP_*` 命名违规清零。
3. **属性编解码桥与手写控件收口**：改造 `props.h`（`EnumPropCodec<E>`、`AURORA_PROP_ENUM_CODEC`、22 个特化落位、`prop_entry` 新字段、`prop_bare_checked` 保留静态 hint 上报）、`widget.h`（`read_enum_prop` 与 `overflow` 成员名读写、`overflow_strategy(v)` setter 写回）、`include/aurora/widget/descriptor.h`、`src/aurora/widget/descriptor.cpp`、`serialization.cpp`（`overflow` 类型与第二循环 `enum`/`enum_cpp`）、`props_io.h`/`button.h`/`divider.h`/`web_view.h`/`chart_common.h`（删 18 对函数并迁全部调用点、`ChartLegendSpec` 收口）、6 处手写控件与 `Dismissible.axis` 行、`Text` 的 `text_overflow` 改名与撞键根治。同步迁移受影响的单测/集成测试断言（从宽容回退改为 `validate` 拒写诊断、`value_or` 显式容错、`"Clip"` 常量档 `default` 与 `"Visible"` 基类 `overflow` 分离断言等）。跑 `props`/`text`/`drawer`/`splitter`/`toast`/`stack`/`dismissible`/`rich_text_edit`/`serialization` 相关测试。
4. **工具链、`codegen` 与 LSP**：重写 `codegen.h`（删 5 标识符、局部 `PropDescriptor` 加 `enum_cpp`/`flags`、统一枚举/flags 发射与告警省略、`ns_prefix` 贯通默认 `"aurora"`），核对 5 个外部 `to_code` 调用文件并更新 codegen 产物期望测试；改造 `known_enums.h`（52 策展键 + `known_enum_cpp_names`）与 LSP 四文件，更新 `itest_known_enums.cpp`（`reg.size()==52`、`KeyCode` 102、`CurveKind`、无 `ColorPalette`、补 `OverflowStrategy`）并在 `itest_aurora_lsp.cpp` 只增不改追加限定名/补全断言；刷新 `aurora_api.json` 并跑 `check_api_budget`/`check_api_schema_sync`/`check_naming_conventions`。
5. **门禁、测试与文档收口**：落 `utest_enum_traits.cpp` 与 `check_enum_traits_sync.py`，在 `CMakeLists.txt` 与 `tools/check/declared_gates.txt` 注册门禁并确认 `check_declared_gates` 通过；跑相关测试与 §14.6 要求的全部静态门禁（见验收判据第 10 条）；回写 `SPECIFICATIONS.md`/`ARCHITECTURE.md`/`CODING_STANDARDS.md`/`01-core.md`/`04-widget.md`/`08-tooling.md`、`CHANGELOG.md`、生成 `ERROR_CATALOG.md` 与 `INDEX.json`/`llms.txt`；完整跑 `ctest --preset ninja-test` 全量测试与静态门禁（含增量 `lint`/`format-check`，`lint` 仅对本次改动文件以本地稳定 `--jobs 1` 口径运行）。用户已批准实施，全部验收通过后按 `codespec/ARCHITECTURE.md` §15 归档为「已归档」。

## 验收判据

1. **全量覆盖、三键域与豁免硬边界**：
   - `enum_traits.h` 中 4 个概念名精确为 `HasEnumTraits`、`StringifiableEnum`、`FlagsEnum`、`StringifiableOrFlagsEnum`；成员函数统一为 `EnumTraits<E>::is_flags()`（或对象 `EnumTraits<E>{}.is_flags()`，成员函数名 `is_flags`）。
   - 静态门禁断言全库 `enum class` 总数恰为 **167**（150 手写公开 + 4 生成公开 + 13 手写豁免）：公开 **154** 个全部有 `EnumTraits`（150 个经手写宏 + 4 个经 `aurora_gen_error_codes.cmake` 生成特化），13 个非公开豁免枚举（7 个 private 成员枚举 + 6 个 `detail` 命名空间枚举，以提案「全量登记范围与特例」表中的 13 个精确全限定名为准）**零 `EnumTraits` 特化**；豁免清单为精确集合等值比对，无任何开放式可选项。所有公开嵌套枚举的 `AURORA_ENUM_STRINGIFY` 宏位于外层类之外对应命名空间，编译通过（`check_doc_comments` 对它们输出 0 错误）。
   - 三键域规则成立：`cpp_qualifier()`（`EnumTraits::cpp_qualifier()`）在 154 个公开枚举上 154/154 唯一；`known_enums` 的 52 个策展键全部唯一且都映射到已登记公开枚举；`PropCodec` 的 22 个枚举特化其 `short_name()` 集合大小恰为 22（扁平 `type` 在属性枚举域内唯一解析，13 个豁免类型无 `PropCodec`）。`JsonType` 原名 `aurora::json::Type` 已彻底改名为 `aurora::JsonType` 且无旧别名，`ErrorCode` 等 4 个生成枚举成员均满足 `PASCAL_RE`。
   - `KeyCode` 共 102 个成员且 `EnumTraits<KeyCode>` 登记全部 102 项（声明序一致），23 个 `Keypad*` 新名替换全部完成、零 `KP_` 成员标识符残留，编译单元大小在 MSVC 传统预处理器 127 实参上限内（103 个实参）顺利通过；`key_name` 对全部 102 键的输出与改动前基线逐字节一致（含 `"0"`–`"9"`、`"KP_*"`、`"Enter"` 等），`key_code_from_name(key_name(k)).value_or(...)` 对除 `Unknown` 外的全部键回得 `k`，`from_string<KeyCode>("0")` 失败而 `from_string<KeyCode>("D0") == KeyCode::D0`、`from_string<KeyCode>("Keypad0")` 回对应键，`to_string(KeyCode::D0) == "D0"` 而 `key_name(KeyCode::D0) == "0"` 分工清晰。

2. **`Error` 尺寸基线 72 与零分配静态 hint 生命周期**：
   - 64 位目标下 `sizeof(Error) == 72`（原 56）且 `sizeof(Diagnostic) == sizeof(Error)` 成立；`ARCHITECTURE.md`、`01-core.md`、`08-tooling.md` 的 `sizeof(Error) <= 72` 与 `utest_result.cpp`、`utest_diagnostics.cpp` 中 2 处 `static_assert(sizeof(Error) <= 72, ...)` 共 5 处同步一致，无残留 `sizeof(Error) <= 64` 门禁；测试断言 `detail_` 未分配时 `from_string` 失败构造的 `Error` 本身满足零 `Detail` 堆分配、零 `std::string` 堆分配（如用仓库测试分配计数钩子或 `static_assert` + 自定义分配监测验证构造段零分配，并断言 `detail_` 为空可由 friend 测试或 `make_error` 对照行为核实）。
   - `make_error_static_hint(ErrorCode::GeneralInvalidEnumValue, enum_hint_view)` 返回对象的 `hint()` 精确等于静态候选缓冲文本（对 `FontWeight` 为 `"Expected one of: Thin, ExtraLight, Light, Normal, Medium, SemiBold, Bold, ExtraBold, Black"`），`to_json()` 的 `"hint"` 字段含该候选列表，而 `"code"` 为 `"general-invalid-enum-value"`。
   - 拷贝构造/拷贝赋值/移动构造/移动赋值后：副本与移动目标的 `hint()` 均保留该静态候选串；**移动后的源对象 `hint()` 返回空 `string_view`**（`static_hint_` 已重置为空、`has_code_` 已为 `false`、`code_enum` 已重置为 `GeneralUnknown`）。`detail_->hint`（经 `set_hint_override` 显式设置）优先级高于 `static_hint_`，高于表内 `hint_of`；表内直接 `make_error(ErrorCode::GeneralInvalidEnumValue)`（无静态 hint）回退到 `errors.toml` 表内 `hint` 文本。

3. **普通枚举与 flags 字符串语义精确符合契约**：
   - 普通枚举 `aurora::to_string(E)` 返回静态存储期 `string_view`（`constexpr`、`noexcept`、零分配，可编译期 `static_assert` 求值），对 `FontWeight::Normal` 返回 `"Normal"`、对越界强转值返回 `""`；`from_string<E>` 仅精确大小写敏感匹配成员名（`"Normal"` 成功，`"normal"`/`"NORMAL"`/`"700"`/`"normal "`/`""` 全部返回 `Result::ok() == false`、`error().code() == "general-invalid-enum-value"` 与静态候选 hint）。全库不存在已登记公开枚举的非模板 `to_string` 重载（无重载决议遮蔽），`ErrorCode`/`ErrorDomain`/`ErrorKind`/`ErrorSeverity` 旧非模板 `to_string` 已移除，替换为 `domain_slug`/`kind_slug`/`severity_slug`（仍返回原小写线名如 `"general"`/`"invalid"`/`"error"`，越界返回 `""`）与成员名泛型 `to_string`；`Error::to_json()` 的 `"code_enum"` 为成员名而 `"severity"`/`"domain"`/`"kind"` 保持小写线名不变；`WindowState`/`WindowMode` 由泛型 `to_string` 接管（返回 `"Visible"`/`"Occluded"`/`"Hidden"` 与 `"Normal"`/`"Maximized"`/`"Minimized"`/`"FullScreen"`，越界返回 `""`）；`AssetKind`/`ValueKind` 的领域线名函数为 `aurora::asset::asset_kind_text`（`"auto"`/`"image"`/`"svg"`/`"font"`/`"message-catalog"`/`"binary"`，越界返回 `""`）与 `aurora::cli::cli_value_kind_text`（`"bool"`/`"int"`/`"double"`/`"string"`/`"enum"`/`"length"`/`"color"`/`"log-level"`/`"duration"`，越界返回 `""`）；四者的泛型 `to_string` 均返回成员名。
   - 4 个 flags 枚举（`TextDecoration`、`ClipboardEventKind`、`AccessibilityAction`、`ModifierKey`）全部满足零值成员名为 `None` 且其余成员均为互不重叠单比特位：
     - `to_string(TextDecoration{0}) == "None"`；组合 `Underline | LineThrough` 的 `to_string` 精确为 `"Underline | LineThrough"`（声明序）；含未登记位时返回空 `std::string`。
     - `from_string<TextDecoration>("Underline | LineThrough")` 与带空格变体 `" Underline |  LineThrough "` 均成功并回同一组合值；`""`、`"   "`、`"|"`、`"Underline |"`、`"| Underline"`、`"Underline || LineThrough"`、`"None | Underline"`、`"Underline | None"`、`"Underline|Bogus"` 全部失败返回 `GeneralInvalidEnumValue`；`"Underline | Underline"` 幂等回 `Underline`。
     - `flags.from_string(to_string(v))` 对所有合法组合往返一致；`Result<E>` 的 `.ok()` 与 `.value_or(fallback)` 两种用法均通过编译与断言。

4. **属性写路径拒写诊断与 `Diagnostics` 双 `degraded` 契约**：
   - `PropCodec<E>`（22 个枚举特化）全部满足 `prop_codec_has_validate<...> == true`、`prop_codec_registered<...> == true`，只有 `to_json` 与 `validate`、无 `from_json`；`is_flags()`、`json_text()`（`TextDecoration` 为 `"array"`，其余枚举为 `"string"`）、`type_text()`（扁平短名）、`cpp_qualifier()`、`enum_names()` 返回值正确。
   - `TextDecoration` 的 `validate` 对 JSON 数组 `["Underline","LineThrough"]`、`["None"]` 成功，对 `[]`、`"Underline"`（非数组字符串）、`["Underline | LineThrough"]`、`["None","Underline"]`、`["Underline","None"]`、`["Bogus"]`、`[1]` 全部失败返回 `Result<TextDecoration>` 不 ok；普通枚举 `validate` 对 JSON 字符串 `"Bold"` 成功，对 `"700"`、`"bold"`、整数 `700` 全部失败。
   - `prop_bare_checked` 在枚举 `validate` 失败分支调用 `Diagnostics::degraded(checked.error(), {.where = entry.name})`（`.code` 不传，保留 `GeneralInvalidEnumValue`）并 `return std::nullopt`：集成测试用自定义 `Diagnostics` 日志/错误钩子捕获诊断记录，断言 `is_degraded` 为真、`code()` 为 `"general-invalid-enum-value"`、`where`（`location_where()` 或诊断 `where` 字段）等于属性键名、`hint()` 含该枚举候选成员名，且控件目标成员未被改写。
   - `Diagnostics::degraded(std::string_view, DiagnosticContext = {})` 与 `Diagnostics::degraded(const Error&, DiagnosticContext = {})` 两个重载同时存在，`degraded(err)`、`degraded(err, ctx)`、`degraded("msg")`、`degraded("msg", ctx)` 四种调用均无重载歧义编译通过；传 `context.code` 时 slug 命中映射到对应 `ErrorMeta` 的 `code_enum`/`severity` 并置 `has_code_`，slug 未命中走 `code_override`；`where` 深拷贝入目标 `Error`（传入 `std::string` 临时变量销毁后 `hint()`/`where` 不悬垂）；`StrictMode::On` 下两种 `degraded` 均经测试严格模式钩子捕获到 `on_strict_failure` 触发（测试不触发默认 `std::terminate`），`diagnostics.h` 与正式规格中过时「debug 下 AURORA_ASSERT」表述已全部清除。
   - `props_deserialize`（表驱动行）在属性 JSON 非法时拒写对应行并保持该行原值、其余合法行照常恢复（`Text` 的 `text_overflow` 行行为与此一致）；6 处手写控件枚举属性（含基类 `overflow`）经 `detail::read_enum_prop` 在键不存在时不写、非法值时 `Diagnostics::degraded` 保原值、合法成员名时正确写回（基类 `overflow` 写回调 `overflow_strategy(v)` 保留 `mark_needs_layout` 副作用）。

5. **6 处手写序列化（7 个键）与 `Dismissible` 描述行、Text 双键解耦**：
   - `Widget` 基类 `"overflow"` 的 `to_string` 写值为成员名（`"Visible"`/`"Hidden"`/`"Clip"`/`"Scroll"`），`from_string`/`read_enum_prop` 只收这 4 个精确成员名，小写 `"visible"`/`"hidden"` 拒收并保原值上报诊断。
   - `Drawer` `side` 写 `"Left"`/`"Right"` 且只读 `"Left"`/`"Right"`（`DrawerSide::Left`/`Right`）；`Splitter` `orientation` 写 `"Horizontal"`/`"Vertical"` 且只读 `"Horizontal"`/`"Vertical"`；`ToastHost` `position` 写 `"Bottom"`/`"Top"`，补齐的 `deserialize_props` 先调 `SingleChild::deserialize_props` 再经 `read_enum_prop` 正确恢复 `Bottom`/`Top`；`Stack` 的 `alignment` 和 `fit` 由整数序列化改为成员名序列化与读取（如 `"TopLeft"`/`"BottomCenter"`/`"Passthrough"`）；`RichTextEdit` `direction` 未表态时不写，表态后写 `"LTR"`/`"RTL"`，非字符串 JSON 也拒写诊断，描述行 `default_value` 已去引号改为 `"auto"`，schema 中为 `default_expr: "auto"` 且无 `default`。
   - 手写枚举行 schema 核对：`Drawer.side`、`Splitter.orientation`、`ToastHost.position`、`Stack.alignment`、`Stack.fit` 的 `default` 分别等于实测序列化成员名（`"Left"`/`"Horizontal"`/`"Bottom"`/`"TopLeft"`/`"Passthrough"`）、`type` 分别等于 `"DrawerSide"`/`"SplitterOrientation"`/`"ToastPosition"`/`"Alignment"`/`"StackFit"`、`enum` 与 `enum_cpp` 非空正确；`Dismissible.axis` 描述行 `type == "DragAxis"`、`default_expr == "Horizontal"`（无 `default`）、`enum` 非空、`enum_cpp == "DragAxis"`，且 `Dismissible` 不序列化 `axis`。
   - `Text` 默认构造未表态 `set_text_overflow` 时：默认 `Text` 的 `serialize_props` 结果只含基类 `"overflow": "Visible"` 而不含 `"text_overflow"`；其 schema 中 `"text_overflow"` 行含 `type == "TextOverflow"`、`default == "Clip"`（**无 `default_expr` 键**）、`enum_cpp == "TextOverflow"`、非空 `enum`；基类 `"overflow"` 行（与所有其它控件同一第二循环代码路径）含 `type == "OverflowStrategy"`、`default == "Visible"`、`enum == ["Visible","Hidden","Clip","Scroll"]`、`enum_cpp == "OverflowStrategy"`，且 `Text` schema 不再含键名为 `"overflow"` 的 `TextOverflow` 行。调用 `set_text_overflow(TextOverflow::Ellipsis)` 后 `serialize_props` 同时含 `"overflow"` 与 `"text_overflow"`，经 `deserialize_props` 恢复后 `overflow_strategy()` 与 `text_overflow()` 各自回到对应值互不覆盖。
   - 全库 `build_component_schema` 对 `TextDecoration` 行的 `json_type` 被擦除（与既有行为一致）、`flags` 键为 `true`（稀疏存在）、`json_text()` 为 `"array"` 仅体现在 `PropCodec`/`PropDescriptor.json_type`（非 `build_component_schema` 输出，后者擦 `json_type` 保持不变），其余非 flags 枚举属性 schema 不含 `"flags"` 键或按稀疏约定只在 `true` 时存在（`descriptor_to_json` 对 `flags == false` 不写键）。

6. **18 对（36 个）枚举 JSON 函数彻底删除与 `PropCodec` 归口**：
   - 18 对精确函数表中的 36 个函数（含 `props_io.h` 13 对、`button.h` 2 对、`divider.h` 1 对、`web_view.h` 的 `mode_to_json`/`mode_from_json`、`chart_common.h` 的 `legend_position_to_json`/`json_to_legend_position`）在 `include/` 与 `src/` 中声明与定义均为零，全仓无调用残留，无转发兼容包装、无 `[[deprecated]]`。非枚举转换函数（`length_to_json`、`color_to_json`、`edge_insets_to_json` 等）与 `key_name`/`key_code_from_name`/`early_view_to_string`/`guess_paragraph_direction` 保留原签名可用。
   - `PropCodec` 枚举特化总数恰为 **22**（`props.h` 15、`button.h` 2、`divider.h` 1、`web_view.h` 1、`drawer.h`/`splitter.h`/`toast.h` 各 1），全部由 `AURORA_PROP_ENUM_CODEC` 生成、继承 `detail::EnumPropCodec<E>`，`short_name()` 22 个互不相同；`PropCodec<IconSlot>` 等非枚举特化不受影响正常工作。
   - `ChartLegendSpec` 的 JSON 写侧输出 `LegendPosition` 成员名（如 `"Top"`），读侧经 `from_string<LegendPosition>` + 显式 `.value_or(LegendPosition::Top)` 处理局部容错，`LegendPosition` 已登记 `EnumTraits` 且无顶层 `PropCodec<LegendPosition>`。
   - `itest_prop_validation.cpp` 与 `itest_props_constraint.cpp` 中已不引用删除的 `validate_enum_string`（该符号在 `include/` 中零残留，若删定义则测试同步改用 `PropCodec::validate`/`from_string` 覆盖原约束断言），测试全绿。

7. **`codegen.h` 收敛、三键驱动与 `ns_prefix`**：
   - `enum_type_for_key`、`emit_font_weight`、`emit_text_decoration`、`same_ignore_case`、`identifier_shaped` 在 `codegen.h` 全文零出现；`codegen.h` 中已删 18 对函数引用为零；`PropDescriptor`（`codegen.h` 局部结构）含 `enum_values`/`enum_cpp`/`flags` 并从 schema `props[]` 解析。
   - 对普通枚举属性传入精确成员名（如 `TextAlign` 的 `"Center"`、`FontWeight` 的 `"Bold"`、含子命名空间枚举类型）生成的 C++ 表达式精确为 `<ns_prefix>::<enum_cpp>::<成员名>`；传入 `"700"`、`"bold"`、`"left"`、旧小写名或列表外值、`TextDecoration` 传 `[]`/`["None","Underline"]`/`["Underline | LineThrough"]`/`"Underline"` 时均触发 `AURORA_LOG_WARN` 告警并**省略该属性赋值**（生成文本不含该属性赋值片段且不产生残缺语法）。`TextDecoration` 传 `["Underline","LineThrough"]` 生成 `...::Underline | ...::LineThrough` 合法表达式。
   - `codegen` 不再有任何枚举类型猜测表或大小写改写；`fit`/`alignment`/`orientation` 等键由各行真实 `type`/`enum`/`enum_cpp` 驱动，`text_overflow` 映射到 `aurora::TextOverflow`、基类 `overflow` 映射到 `aurora::OverflowStrategy`（`Stack` 的 `fit` 与 `Text` 的 `text_overflow` 同 schema 中 `fit`/`text_overflow` 行一致，无历史合成键 `stack_fit`/`box_fit`/`overflow_strategy` 依赖）。
   - 默认 `to_code(w)` 输出统一带 `aurora::` 前缀（不含 `au::`），显式传 `ns_prefix = "au"` 时输出统一 `au::` 前缀，显式传 `ns_prefix = "my_ns"` 时输出中不含任何 `au::` 或硬编码 `aurora::` 前缀；5 个外部调用文件（`aurora_mcp.cpp`、`aurora_cli.cpp`、`gen_codegen_matrix.cpp`、`inspector_server.cpp`、`inspector_api.cpp`）编译通过，`itest_to_code.cpp`、codegen 矩阵与 inspector 产物期望同步更新并通过（LSP 测试中的源码输入 `"au::..."` 未被误改）。

8. **`known_enums` 52 策展键与 `aurora_api.json` 完整一致、预算达标**：
   - `known_enums()` 返回 map 大小恒为 **52**，每个键都是 `EnumTraits` 派生的真实公开枚举 `short_name()`：包含全部 22 个 `PropCodec` 枚举短名、含 `"CurveKind"` 与 `"JsonType"` 与 `"OverflowStrategy"`、**不含** `"Curve"` 与 `"ColorPalette"`；`"CurveKind"` 的 15 个值与 `CurveKind` 成员列表完全一致（含 `EaseInOutCubic`），`"KeyCode"` 恰有 102 个值（含 `"D0"`、`"Insert"`、`"KeypadInsert"`，不含 `"Digit0"`），`"OverflowStrategy"` 为 `{"Visible","Hidden","Clip","Scroll"}`。
   - 新增 `known_enum_cpp_names()` 返回 `std::map<std::string, std::string>`，键集合与 `known_enums()` 完全相同（52 个），每个值为对应 `EnumTraits` 的 `cpp_qualifier()`；其中恰有 19 个键的值不等于键名（`"webview::WebViewMode"`、`net::` 11 个、`net::http::` 7 个），其余 33 个与键名相等。值列表零手抄、无函数级可变 `static` 缓存初始化器。
   - `itest_known_enums.cpp` 已删除 `AURORA_WHITE`/`AURORA_TRANSPARENT` 锚点、收紧 `reg.size() == 52`、`KeyCode` 数量改 102、`Curve` 改 `CurveKind`、断言不含 `ColorPalette` 并补 `OverflowStrategy`；`known_enums_cover_all_enum_typed_props` 不改 `is_non_enumerable_type` 仍全绿（所有非豁免枚举属性 `type` 均在 52 键内）。
   - 刷新 `aurora_api.json` 后：`enums` 顶层数组与 `known_enums()` 键集一致（52 项，无 `ColorPalette`/`Curve`，有 `CurveKind`/`OverflowStrategy`，`KeyCode` 102 项且全部符合 `PASCAL_RE`）；含枚举行属性的 `props[].enum` 非空且与对应 `EnumTraits` 单成员名列表一致（`TextDecoration` 的 `enum` 为其 4 个单成员名、`flags == true`、`json_type` 若可见在 `PropDescriptor` 层为 `"array"`），`enum_cpp` 非空且为合法 C++ 限定名（与 `cpp_qualifier()` 一致），非枚举属性的 `props[]` 不含 `enum_cpp` 且不含 `flags` 或 `flags` 不为真。`aurora_api.json` 通过 `aurora_api_json` 目标生成且生成后重跑无 diff（幂等），`check_api_schema_sync`、`check_gen_api_merge`、`check_naming_conventions` 全过，`check_api_budget` 实测 token 估算不超过 `TOKEN_BUDGET = 75000`。

9. **LSP 限定名与策展键行为正确且既有测试零回归**：
   - `EnumSchema` 含 `cpp_name` 字段且 `lsp_live_schema.h` 已从 `known_enum_cpp_names()` 填值；`find_enum_qualified` 对 `"Alignment"`、`"au::Alignment"`、`"webview::WebViewMode"`、`"au::webview::WebViewMode"`、`"au::webview::WebViewMode::Snapshot"`、`"net::http::Method"`、`"au::net::http::Method::Delete"` 均非空并返回正确 `EnumSchema`。
   - `au::` 后枚举补全含 `label == "Alignment"`、`label == "CurveKind"`、`label == "webview::WebViewMode"` 的 `Enum` 项，不含 `ColorPalette` 和旧 `Curve` 键；`au::Alignment::` 成员补全含 `"BottomCenter"`（沿用原测试）；`au::webview::WebViewMode::` 成员补全含 `"Interactive"` 与 `"Snapshot"`。
   - `validate_enum_values` 对 `"au::Alignment::BottomCenter"`、`"au::webview::WebViewMode::Snapshot"`、`"au::net::http::Method::Delete"` 返回空错误列表；对 `"au::Alignment::Sideways"`、`"au::webview::WebViewMode::Bogus"`、`"au::net::http::Method::BogusMethod"` 返回非空错误列表且消息含非法成员名。`is_known_ref("au::webview::WebViewMode::Snapshot")` 为真；hover 文本仍含 `"enum Alignment"`；`itest_aurora_lsp.cpp` **原有全部断言未删改**且与新增断言一起 100% 通过。

10. **全量测试、测试值打印与静态门禁全绿**：
    - `utest_enum_traits.cpp` 按仓库测试规范编写（一个源文件对应套件名等于文件 stem、`AURORA_TEST_CASE` 静态注册、条件编译枚举特性宏未开处用 `AURORA_TEST_SKIP`、覆盖宏登记、`static_assert` 概念/返回类型/编译期 `to_string`、普通与 flags 正反例与边界、13 豁免类型不可 `to_string` 用 `requires` 表达式断言 `!HasEnumTraits`、15 个嵌套枚举含 2 个 wgpu 条件宏守卫往返、`KeyCode` 102 往返与快捷键线名分离、`JsonType` 等），全绿通过。
    - `tests/framework/value_print.h` 的 `enum_text<E>` 对具备 `EnumTraits` 的枚举改用 `EnumTraits<E>::entries()` 按值匹配并打印 `<短名>::<成员名>`（如 `FontWeight::Bold` 打印 `"FontWeight::Bold"`，保留类型短名前缀），越界值回退 `<短名>(<数值>)`，不再按 `known_enums()` 数值下标索引、不再依赖底层值连续；`tests/framework/test_selftest.cpp` 中原期望 `"FontWeight(700)"` 的断言同步更新为 `"FontWeight::Bold"`，新增越界值与 `CurveKind` 打印断言后通过。
    - 新增 CTest 目标 `check_enum_traits_sync` 注册进 `CMakeLists.txt` 与 `tools/check/declared_gates.txt` 并通过 `check_declared_gates`；`check_enum_traits_sync.py` 自身可独立运行，退出码 0、输出纯 ASCII（违规路径故意构造在临时副本上能按预期非零报错）。
    - 在配置生成器后执行：`cmake --build build --target aurora_api_json` 与 `python tools/gen/gen_codespec_index.py --write` 生成文件幂等无残留 diff；以下静态门禁全部通过：`check_api_schema_sync`、`check_naming_conventions`、`check_api_budget`、`check_doc_comments`（全库 `///` 规则，宏定义与类内嵌套枚举宏落点零报错）、`check_core_layer_boundary`、`check_arch_module_map`、`check_umbrella_header`（伞头 `aurora.h` 含 `enum_traits.h`——把 `enum_traits.h` 加入伞头 `include/aurora/aurora.h` 导出，由门禁验证通过）、`check_pimpl_isolation`、`check_codespec_xref`、`check_code_doc_sync`、`check_change_proposals`、`check_codespec_index`、`check_doc_budget`、`check_declared_gates`、`check_manual_test_format`、`check_platform_macros`（若改后端条件分支则含此项）、`format-check`（`.clang-format` 120 列）与改动文件 `clang-tidy`（本地以 `--jobs 1` 口径运行确保结果稳定，无新增告警）。
    - `ctest --preset ninja-test` 全量测试与全部静态门禁 100% 通过，0 失败。

11. **规格、CHANGELOG 与体量纪律闭环**：
    - `SPECIFICATIONS.md` 含需求 ID `SPEC.API.STRONG-TYPES.001` 与版本节本批破坏性变更摘要；`ARCHITECTURE.md`、`CODING_STANDARDS.md`、`01-core.md`、`04-widget.md`、`08-tooling.md` 已按「回写落点」和「历史裁决取代、正式规格回写」节逐条回写（含 `Error` 72 字节上限、静态候选 hint 优先级与移动源为空、成员名线格式、flags 双形态、`PropCodec` 22 特化与 `validate` 拒写、`text_overflow` 键解耦与未表态 `default: "Clip"` 规则、`codegen` 三键 `enum`/`enum_cpp`/`flags` 驱动与无默认值省略事实、`ns_prefix` 默认 `"aurora"`、`known_enums` 52 策展键与 LSP `cpp_name`、18 对函数删除、错误码线名 `domain_slug`/`kind_slug`/`severity_slug`），被取代旧裁决已注明取代关系；代码注释与 `codespec/` 正文不含提案编号、不含提案目录短名、不含任何阶段或步骤式编号字样、不含裸行号引用或本机绝对路径。
    - `CHANGELOG.md` 在 `1.0.0-alpha.13` 下完整列出全部破坏性变更（含本提案「文件落点总表」列出的全部 Breaking 项与 `KeyCode` 成员改名但快捷键字符串不变的区分）与精确迁移路径，`currentVersion` 未改动。`ERROR_CATALOG.md` 含 `general-invalid-enum-value` 条目且为生成器输出。
    - 仓库不存在 `SIZE_BUDGET` 或 `cpp_p10`/`cpp_p90` 阈值基线，`08-tooling.md` 未伪造此类基线；体量由 `check_doc_budget` 与 `check_api_budget`（`TOKEN_BUDGET = 75000`）把关，`Error` 尺寸由 `sizeof(Error) <= 72` 断言锁定；`from_string` 普通枚举线性表查找在成员数几十规模下为纯内存比较，失败路径经静态 hint 零堆分配。

12. **工作区安全与仓库纪律**：
    - `third_party/` 零改动；根目录只保留既有允许文件，无临时脚本、无 `.draft.md`、无绝对路径硬编码（通过 `check_no_hardcoded_paths`）。
    - `src/aurora/core/json/value.cpp` 若被触碰只做精确标识符最小替换，工作区原有的 3 处未提交改动（移除 `<cmath>`、`platform.h` 行的 `// NOLINT`、模板 `read_impl` 末尾补 `return std::nullopt;`）逐字节保留，`git diff` 可证；本提案相关改动未经用户确认不擅自 `git commit` 或 `git push`。

## 回写落点

- `codespec/SPECIFICATIONS.md`（§5 扩展 `SPEC.API.STRONG-TYPES.001`、§12.5 版本破坏性变更条目）
- `codespec/ARCHITECTURE.md`（Error 布局 72 字节上限、静态候选 hint 生命周期、属性校验与拒写诊断不变量、错误处理旧裁决取代说明）
- `codespec/CODING_STANDARDS.md`（公开枚举命名规则、枚举定义处登记 `EnumTraits` 规范、禁用非模板 `to_string` 与枚举 JSON 专用函数对、`string_view` 静态生命周期纪律）
- `codespec/specification/01-core.md`（Error 72 字节门禁、静态 hint 工厂与优先级、`GeneralInvalidEnumValue`、`make_error_static_hint`、`Error::to_json` 字段线名与成员名分离、`JsonType` 改名、`EnumTraits` 与登记宏使用指南）
- `codespec/specification/04-widget.md`（`EnumPropCodec` 与 `AURORA_PROP_ENUM_CODEC`、22 个 `PropCodec` 枚举特化、`PropDescriptor` 的 `enum_cpp`/`flags` 稀疏输出、手写枚举属性成员名读写与 `detail::read_enum_prop`、`Text` 的 `text_overflow` 解耦与 `default: "Clip"` 规则、`ToastHost` 反序列化补齐、18 对枚举 JSON 函数删除迁移）
- `codespec/specification/03-layout-render.md`（删除跨控件枚举依赖 props_io.h 逐枚举 JSON 函数的旧口径，改为 `EnumTraits` 与 `PropCodec` 投影及 `known_enums` 派生口径）
- `codespec/specification/05-event-navigation.md`（`ModifierKey` flags 契约与 `KeyCode` 字符串化分工：`key_code_from_name` 拒 `"Unknown"`、`from_string<KeyCode>` 收 `"Unknown"`）
- `codespec/specification/08-tooling.md`（codegen 由 schema `enum`/`enum_cpp`/`flags` 驱动、非法值告警省略、发射集合由快照键决定、`ns_prefix` 默认 `"aurora"`；`known_enums` 52 策展键与 `known_enum_cpp_names`；LSP `EnumSchema::cpp_name` 与限定名解析；`Error::to_json` 成员名与线名分离）
- 仓库根 CHANGELOG.md（1.0.0-alpha.13 Breaking Changes / Added / Fixed 及完整迁移说明，含 `KeyCode` 成员名与 `key_name` 线名分工、`Error` 56→72 字节与 `domain_slug` 等改名对照）
- `llms.txt` 与 `codespec/INDEX.json`（运行 `python tools/gen/gen_codespec_index.py --write` 自动再生成，不手工编辑）

以上所有文档、生成物与测试与代码实现同批落地；提案已获批并完成实施，验收通过后按 `codespec/ARCHITECTURE.md` §15 流程归档为「已归档」。
