# CHG-098 Canvas 尺寸属性的序列化投影与往返

| 字段 | 值 |
|:---|:---|
| 变更编号 | CHG-098 |
| 提出日期 | 2026-11-26 |
| 当前状态 | 已归档 |
| 关联需求 | 无 |
| 影响面 | `include/aurora/widget/canvas.h`（`serialize_props` 覆写自有尺寸、新增 `deserialize_props` 覆写、类注释的 `Rebuildable` 口径）、`tests/unit/utest_canvas.cpp`（往返用例去掉基类限定名绕行）、`codespec/specification/04-widget.md` §3.5 的 `Canvas` 行、根目录变更记录 Unreleased Fixed 一条。不改 `Canvas` 的公开 setter 签名与布局算法，不改基类 `Widget::serialize_props` / `deserialize_props`，不改工厂注册（重建仍对 Canvas 关闭）。 |

## 动机

1. **同一控件有两个尺寸真源，快照读错了那一个。** `Canvas` 覆写 `width(Length)` / `height(Length)` 只写自己的私有成员，`on_layout` 读的也是这一套；而 `serialize_props` 只调基类实现，基类写的是基类 `width_` / `height_`——后者从未被 Canvas 的 setter 改过，恒为 `auto`。结果是「结构快照里 Canvas 的尺寸恒为 `auto`，而布局盒按另一份值算」，属静默失真：读 JSON 的一方无法从快照判断画布真实大小。
2. **往返契约在 Canvas 上不成立。** 全库控件的 `serialize_props` 与 `deserialize_props` 成对，测试普遍以「设值 → 序列化 → 反序列化 → 布局」验证。Canvas 没有 `deserialize_props` 覆写，即便手写 JSON 也不会落进私有成员，故这条契约对它只有一半。
3. **类注释与工厂注册相反。** `canvas.h` 的头注写 `Rebuildable: yes, via from_json`，而 `src/aurora/widget/serialization.cpp` 把 `Canvas` 登记为「已知类型但不可从静态 JSON 重建」（绘制回调不可序列化，`make("Canvas", ...)` 直接返回 `GeneralNotSupported`）。同类控件（`Repeater` / `ReorderableList` / `Dismissible`）的头注都写 `Rebuildable: no（原因）`，Canvas 这一句是漏改。
4. **测试当前在绕过缺陷而非验证它。** `utest_canvas.cpp` 的往返用例用 `src.Widget::width(px(120))` 限定名调用基类 setter，只为让基类的序列化路径有值可读；这等于把「经 Canvas setter 设的尺寸进不了 JSON」写进了测试的前提，缺陷因此不会被任何判据拦住。

## 变更内容

1. `Canvas::serialize_props` 在调用基类之后覆写 `width` / `height` 两键为 Canvas 私有成员的值。同键覆盖由 `Json::Value::set` 的语义保证（覆盖值、保留首次插入位置），故键序与全库其它控件一致，JSON 里不会出现重复键。`note` 键保留（声明绘制回调不可序列化）。
2. 新增 `Canvas::deserialize_props`：先调基类恢复通用属性，再把 `width` / `height` 读回 Canvas 私有成员。缺键保留现值，与基类的「缺键 = 未声明」口径一致。
3. 头注 `Rebuildable` 改为 `no（绘制回调不可序列化；工厂注册为已知类型并报 GeneralNotSupported）`，与 `serialization.cpp` 的登记对齐。
4. 测试去掉基类限定名，改用 Canvas setter 设值后断言 JSON 实值；再加往返断言（反序列化后布局尺寸等于设值）。补一条键唯一性断言，钉住「覆盖而非并存」这一点。

## 验收判据

- `Canvas(200, 100, fn)` 的 `serialize_props` 输出 `width` / `height` 为对应定长值（而非 `auto`）。
- `serialize_props → deserialize_props → LayoutEngine::layout` 得到的布局盒等于设值（190x70 之类非默认值亦成立）。
- 输出 JSON 中 `width` / `height` 各只出现一次，且仍位于基类首次插入的位置（键序不变）。
- 工厂 `from_json` 对 `Canvas` 仍报 `GeneralNotSupported`——重建关闭的口径不因本批改变。
- 改动 TU 通过 `-fsyntax-only`、全量构建、`utest_canvas` 全绿、增量 clang-tidy 零 finding、格式与三项文档门禁全绿。

## 回写落点

- `codespec/specification/04-widget.md` §3.5 的 `Canvas` 行：补「尺寸键序列化取自有成员、往返成立；绘制回调不可序列化，故不可从静态 JSON 重建」。
- 根目录变更记录 Unreleased 的 Fixed 节记一条：Canvas 经 setter 设置的尺寸此前不进结构快照。
- 本提案在判据齐备后流转至已归档。

## 实施记录（2026-11-26）

- `Canvas::serialize_props` 在基类之后覆写 `width` / `height`：`Json::Value::set` 对同键是「覆盖值 + 保留首次插入位」（`src/aurora/core/json/value.cpp`），故快照里每键只出现一次、键序与全库一致；`note` 键保留。尺寸经 `length_to_json` 编码，定长仍为 `["px", v]`。
- 新增 `Canvas::deserialize_props`：先调基类恢复通用属性，再把两键经 `json_to_length` 写回 Canvas 自有成员；缺键保留现值，与基类「缺键 = 未声明」同口径。静态重建本身仍对 Canvas 关闭（`src/aurora/widget/serialization.cpp` 的 `reg_error`），本覆写只服务属性往返契约，头注已写明这一点。
- 类头注 `Rebuildable` 由 `yes, via from_json` 改为 `no（绘制回调不可序列化；工厂注册为已知类型并报 GeneralNotSupported）`，与 `serialization.cpp` 的登记对齐；同类控件（`Repeater` / `ReorderableList` / `Dismissible`）早就是这个口径。
- 测试改为经虚分派设值（`src.width(px(120))`），断言：两键解码回 `LengthKind::Fixed` 且值 120 / 60；`props.size() == 5`（基类四键 + `note`，钉住「覆盖而非并存」）；反序列化后布局盒 120x60。文件头补 `props_io.h` 与 `require_child`。
- 变异自证：删掉 `serialize_props` 里两行覆盖（`width` / `height`）后重建，`utest_canvas` 从 6/6 变为 5 通过 / 1 失败，失败点正是两键回落为 `auto`（布局 100x100）与往返尺寸不符；恢复后重建 6/6 回绿。
- 验证：`aurora` + `aurora_test_runner` 全量构建——首轮 `--parallel 2` 在 88/90 撞 `cc1plus.exe: out of memory`（环境内存压力，非代码错误），改 `--parallel 1` 续建 2 个 TU + 链接通过；单测 `utest_canvas` 6/6、`utest_serialization` 10/10、`utest_descriptor` 7/7、`itest_default_construct` 5/5；增量 clang-tidy 1 个 TU 零 finding；`clang-format --dry-run -Werror` 两文件通过；三项文档门禁全绿。
