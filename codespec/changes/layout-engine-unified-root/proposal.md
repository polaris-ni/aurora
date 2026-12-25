# CHG-183 LayoutEngine 三入口统一接受 Node / Widget 根并补齐 [[nodiscard]]

| 字段 | 值 |
| :--- | :--- |
| 变更编号 | CHG-183 |
| 提出日期 | 2026-12-25 |
| 当前状态 | 已归档 |
| 关联需求 | 无 |
| 影响面 | `include/aurora/layout/layout_engine.h`（三入口统一为 Node / Widget 双形态重载：`layout` 增 `Node&`，`layout_to_box` / `build_box` 增 `Widget&`；返回盒的两个入口补 `[[nodiscard]]`）、`include/aurora/layout/flex_layouter.h`（`FlexLayouter::layout` 补 `[[nodiscard]]`）、`tests/unit/utest_layout_engine.cpp`（补双形态等价性用例）、`codespec/specification/03-layout-render.md`（§7.1 入口小节同步） |

## 动机

1. **三入口参数形态不一**：`LayoutEngine::layout` 收 `Widget&`，`layout_to_box` 收 `Node&`，`build_box` 收 `const Node&`。库消费者对同一布局引擎需要记三套根对象形态，且无法直接把 `Widget&` 交给盒产出入口或用 `Node&` 直接触发布局。
2. **不破坏既有调用面**：仓内测试有大量 `LayoutEngine::layout(widget, ...)` 调用点，根 `Widget` 对象常由栈持有；`Node` 以 `shared_ptr<Widget>` 拥有控件，无法零成本从栈上 `Widget&` 构造。因此不采用全量改收 Node 的破坏性统一，而是让三个入口都同时接受 `Node` 与 `Widget` 两种根形态。
3. **丢弃返回值必为缺陷**：`FlexLayouter::layout` 返回含子项 rect 序列的 `FlexLayout`，`layout_to_box` / `build_box` 返回整棵几何树；调用后丢弃结果不产生任何副作用（或等于未完成收集），补 `[[nodiscard]]` 使误用编译期告警，与 `do_measure` / `do_baseline` 既有风格一致。

## 变更内容

1. **`LayoutEngine::layout` 增 `Node&` 重载**：委托 `root.widget().layout(constraints, ctx)`，与 `Widget&` 重载同语义。
2. **`LayoutEngine::layout_to_box` 增 `Widget&` 重载**：先执行布局，再由 `build_box(const Widget&)` 收集几何；根盒 `rect` 原点固定 `(0,0)`、尺寸取布局后的 `size()`。
3. **`LayoutEngine::build_box` 增 `const Widget&` 重载**：根盒 `rect` 原点 `(0,0)`、尺寸取当前 `size()`，子盒仍按 `child_nodes()` 序递归读取 Node 几何。
4. **`[[nodiscard]]`**：`layout_to_box`（两重载）与 `build_box`（两重载）及 `FlexLayouter::layout` 全部补标。
5. **不做**：不改变 `Node` 所有权模型、不新增隐式 `Widget → Node` 转换、不迁移既有 `Widget&` 调用点；不给 void 的 `layout` 加重载歧义行为。

## 验收判据

1. `aurora_test_runner` 构建通过；`utest_layout_engine`、`utest_layout_box`、`utest_flex_layouter`、`utest_flex`、`utest_containers` 全绿。
2. 新增用例覆盖：`layout(Node&)` 与 `layout(Widget&)` 落定同一子盒几何；`layout_to_box(Widget&)` 根盒 `(0,0)` + 布局尺寸且子盒与 `layout_to_box(Node&)` 树形一致；`build_box(const Widget&)` 与 `build_box(const Node&)` 逐盒等价。
3. `check_doc_comments`、`check_codespec_xref`、`check_code_doc_sync`、`check_api_budget`、`check_api_schema_sync`、`clang-format` 对改动文件零 findings。

## 回写落点

- `codespec/specification/03-layout-render.md`（§7.1 `LayoutEngine` / `LayoutBox` 入口说明同步双形态重载与根盒原点口径）
