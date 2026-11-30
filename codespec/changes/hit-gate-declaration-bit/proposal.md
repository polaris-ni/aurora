# CHG-142 命中下降闸的子树申报位快路径

| 字段 | 值 |
|:---|:---|
| 变更编号 | CHG-142 |
| 提出日期 | 2026-11-29 |
| 当前状态 | 已归档 |
| 关联需求 | 无 |
| 影响面 | `include/aurora/widget/widget.h`（新增一枚 public 非虚入口 + 一枚 protected virtual，`Container` / `SingleChild` / `LeafWidget` 各增一处覆写）、`src/aurora/widget/widget.cpp`（聚合入口的早退）、`aurora_api.json`、`tests/unit/utest_containers.cpp` |
| 前置 | CHG-138（文本命中扫描的循环不变量外提） |

## 动机

`hit_test_x1000`（1920×1080@1.0，20×10 卡片表的中心点命中）实测 0.59 ms/千次。库外探针把同一棵树的命中拆开：整次命中 588 µs，而「对 20 个不含该点的兄弟行各问一次 `covers_extra_hit_box`」单独就要 542 µs（根节点整棵子树扫描 527 µs），即 **92% 的命中成本花在追加命中盒的聚合下降**，真正下沉到最深控件只占零头。

成本结构：`Container::on_hit_test_chain` 对每个 `cb.contains` 为假的子节点都问一次 `child.widget().covers_extra_hit_box(...)`；该入口按契约递归整个子树（自身申报 ∪ 逐子折算递归），每层每个节点至少 3 次虚调用（`extra_hit_box` / `covers_descendant_extra_hit_box` / `child_nodes`）加一次 `optional<Rect>` 构造。全库只有三处覆写 `extra_hit_box`（`Dropdown` / `MenuBar` / `TitleBar`），而一张普通的卡片表里**一个都没有**——绝大部分扫描注定全假。

## 变更内容

1. `Widget` 新增 public 非虚入口 `may_declare_extra_hit_box() -> bool`，转发到 protected virtual `may_declare_extra_hit_box_at()`；缺省 **`true`**，即不覆写者行为逐位不变。
2. `LeafWidget` 覆写为 `false`：叶控件无子树，库内 22 个叶控件类型均不申报追加盒。
3. `Container` / `SingleChild` 覆写为「任一直接子节点可能申报」的聚合（不缓存，逐次扫描；正确性不受子表增删影响）。
4. `Widget::covers_extra_hit_box` 开头加早退：`may_declare_extra_hit_box_at()` 为假时整段返回 `false`，不再问自身申报、也不再递归。
5. 契约写进 `extra_hit_box` / `may_declare_extra_hit_box` 的注释：**自行覆写 `extra_hit_box` 的类必须把本入口覆写为 `true`**（`LeafWidget` 派生亦然），返回 `false` 是「本子树永远不会有追加盒」的断言。

## 验收判据

1. 逐位一致：全部 golden 不变；`utest_containers` / `utest_dropdown` / `utest_menu_bar` / `utest_title_bar` / `utest_lazy_list` / `utest_scroll` / `utest_popup` 全绿。
2. 语义：新增单测——叶控件与「只含叶控件的容器」申报位为 `false`；含申报型子树的容器为 `true`；该子树内的追加命中盒在祖先链上仍可点。
3. 性能：同机同构建交错 A/B，`hit_test_x1000` 三档下降；`tree_full_redraw` / `tree_dirty_one_chip` 不劣化。
4. 门禁：`aurora_api_json` 刷新后 `check_api_schema_sync`、`check_doc_comments`、`check_api_budget`、`check_naming_conventions` 全绿；`ctest --preset ninja-test` 全绿；`format-check` 0 差异；改动 TU 的 `lint` 0 告警。

## 回写落点

- `codespec/specification/04-widget.md` §2.3 回调表：补 `may_declare_extra_hit_box` 行与覆写契约。
- `codespec/specification/05-event-navigation.md` §3.2.2：补下降闸的申报位快路径与其保守性前提。
- `codespec/specification/03-layout-render.md` §8.1：补实测数字与否证边界（申报位不缓存）。
- `codespec/ARCHITECTURE.md` §10.5：补同主题约束。

## 实施记录

已归档。落地内容与实测：

- 新增 `Widget::may_declare_extra_hit_box()`（public 非虚）→ protected virtual `may_declare_extra_hit_box_at()`（缺省 `true`）；`LeafWidget` 恒 `false`，`Container` / `SingleChild` 按任一直接子节点聚合；`covers_extra_hit_box` 开头早退。
- 聚合值不缓存：`children_` 是 protected 成员，派生容器的直接增删点（构造、整体换子、虚拟化回收）收不全；漏失效只会在新增申报型子节点后留下陈旧 `false`，属最坏的静默失败。现算的量级与被省掉的递归同阶，仍是净收益。
- 新增单测 `utest_containers.may_declare_extra_hit_box_aggregates_subtree`：叶 / 只含叶的 `Row` 为 `false`，含覆盖绘制探针的 `Row` 与根 `Column` 为 `true`，且探针布局盒左侧 5px 的点仍命中到探针；不含申报型子树的兄弟行同距离点整条链为空。
- 同机同构建交错 A/B（各跑三次取最小值；Release，MinGW GCC，`simd_level=2`）：

| 场景 | 1.0 缩放 | 1.5 缩放 | 2.0 缩放 |
|:---|:---|:---|:---|
| `hit_test_x1000` 1920×1080 | 0.562 → 0.332 ms | 0.561 → 0.319 ms | 0.563 → 0.330 ms |
| `hit_test_x1000` 1280×720 | 0.575 → 0.333 ms | 0.566 → 0.315 ms | 0.584 → 0.303 ms |
| `hit_test_x1000` 2560×1440 | 0.541 → 0.337 ms | 0.563 → 0.326 ms | 0.569 → 0.320 ms |

- 降幅 -38%～-48%；`tree_full_redraw` 与 `tree_dirty_one_chip` 在噪声内（逐轮中位数差约 1%，绘制路径不经过本闸）。
- 库外探针的归因读数（改动前 1920×1080@1.0 同树）：整次命中 588 µs，20 个兄弟行的聚合 542 µs（92%），根节点整棵子树扫描 527 µs。
- 门禁：`ctest --preset ninja-test` 489/489 全绿；`format-check` 0 差异；`widget.cpp` clang-tidy 0 告警；`aurora_api.json` 无差异（生成器只收录控件 / 属性 / 事件面，不收录成员函数）。

