# CHG-100 AT-SPI 关系集投影 LABELLED_BY

| 字段 | 值 |
|:---|:---|
| 变更编号 | CHG-100 |
| 提出日期 | 2026-11-27 |
| 当前状态 | 已归档 |
| 关联需求 | 无 |
| 影响面 | `src/aurora/window/detail/atspi_protocol.h`（新增 `RelationType` 枚举、`AtspiRelationRow` 值形态与 `AtspiModel::relations`）、`atspi_protocol.cpp`（关系折算）、`atspi_bridge.cpp`（`GetRelationSet` 落线）、`atspi_bridge.h`（空位申报改写）、`tests/unit/utest_atspi_protocol.cpp`（新增两例）、`tools/verify/atspi_live_probe.cpp`（真机验收项 `relation-labelled-by` 与夹具）、`codespec/specification/01-core.md` §7.2、`06-app-platform.md` §6.4、`codespec/GUIDELINE.md` §37.2、根目录变更记录 Unreleased Added 一条。不改公开 API。 |

## 动机

1. **规格自认的最后一处 a11y 关系缺口。** `set_labelled_by` 的引用式标签关联在 Windows UIA（`UIA_LabeledByPropertyId`）与浏览器 ARIA（`aria-labelledby`）两桥都已投影，只有 Linux AT-SPI 的 `GetRelationSet` 恒回空表。读屏在 Linux 上能念出正确的名字（名字在语义树内已解析），但拿不到「由 … 标注」这条可导航关系——用户无法从输入框跳回它的标签。
2. **空表之外还有一处错误签名。** 既有实现是 `reply_empty_typed(m, "(ua(ii))")`，而 AT-SPI 的关系集是 `a(ua(so))`（元素 = 关系类型 `u` + 目标对象引用数组 `a(so)`）。`(ii)` 与 `(so)` 不是同一签名，一旦填进真实内容，客户端会按 `(ii)` 解析并判错。本次一并订正。
3. **关系与名字必须同源。** 语义树已把「引用未命中 / 目标无名 / 成环」三种降级在 `apply_labelled_by_relations` 里归零 `labelled_by_id`。关系投影必须直接消费这一字段，而不是重新解析控件上的键——否则会出现「名字保留了旧名，关系却声称指向某个目标」的分叉。

## 变更内容

### 折算层（`atspi_protocol.h` / `atspi_protocol.cpp`）

- 新增 `atspi::RelationType` 序号镜像（`relation_label_for = 1`、`relation_labelled_by = 2`），与 `Role` / `State` / `CoordType` 同族：底层 `std::uint32_t`、刻意 unscoped，便于与上游 `ATSPI_RELATION_*` 直接互转。
- 新增 `AtspiRelationRow`（`type` + `targets`），与 `AtspiActionRow` / `AtspiCacheRow` 同层，是「中立值形态」而不是落线细节。
- 新增 `AtspiModel::relations(id)`：读 `node(id)->node.labelled_by_id`，非零时再取 `ref_of` 得对象引用。
  - 合成 App / Frame 节点与未声明关系的节点返回空表（`node()` 对合成 id 本就返回 `nullptr`）。
  - **目标被 AT-SPI 树裁剪**（`!is_control && !is_content` 的装饰节点出存活表）时 `ref_of` 返回 null 引用，此时整条关系不投影：投影成「指向 null path 的关系」会被 libatspi 当成坏链静默丢弃，不如不投影。
  - 这条裁剪判据是语义树层管不到的：裁剪发生在 AT-SPI 折算，`labelled_by_id` 仍指向一个合法的语义 id。

### 桥层（`atspi_bridge.cpp`）

- `dispatch_node` 的 `GetRelationSet` 分支改为调 `reply_relation_set`。
- 新增 `reply_relation_set`：写 `a(ua(so))`——数组元素签名 `(ua(so))`，每行开 struct（`AURORA_TY_STRUCT`），先 `put_uint` 关系类型，再开 `(so)` 数组逐项 `put_so`。空表照常写空数组（「有关系集接口但为空」不是错误）。struct 打不开时跳过该行而非半途退出——已开数组必须保持合法。
- 头注（`atspi_bridge.h`）空位清单去掉关系集，改为前向已投影 / 反向未投影，并说明与 Name 跟随共用 `labelled_by_id` 这一判据。
- 影响面表里 `atspi_bridge.h` 指的是这份内部头注申报的改写，属实现文件注释，不是对外契约变更。

### 真机判据（`tools/verify/atspi_live_probe.cpp`）

- 场景加一个 caption 夹具：`Text{订单总额}` 声明 `set_stable_key("sum-caption")`，entry 调 `set_labelled_by("sum-caption")`。
- 客户端新增 `relation-labelled-by` 项：`Atspi.Accessible.get_relation_set(entry)` 里取 `LABELLED_BY` 的目标，断言其 Name 为「订单总额」。类型序号缺省退回 `2`（GI 枚举名缺失时不该把用例判成 pass）。
- 代价：entry 的 Name 跟随成「订单总额」（引用式关联的最高优先级），故 entry 只按角色查找、不断言名字。

## 验收判据

- `relations()` 对声明了 `labelled_by_id` 的节点回一条 `LABELLED_BY`，目标引用为 `(:1.42, <目标对象路径>)`，且目标路径不等于自身路径。
- 未声明关系、合成 App / Frame、未知 id 四种输入一律空表。
- 目标被裁剪出存活表时整条关系为空；同一快照把 `labelled_by_id` 改指存活节点后关系照常投影（证明空表来自裁剪判据，不是夹具没装配）。
- 变异自证：撤掉 `target.is_null()` 判据 → `model_relation_set_drops_unresolvable_target` 转红；关系类型改成 `LABEL_FOR` → `model_relation_set_projects_labelled_by` 转红。
- 真机（WSLg 桌面会话）：`aurora_verify_atspi` 的 `relation-labelled-by` 为 pass。
- 全量构建、`utest_atspi_protocol` 全绿、增量 clang-tidy 零 finding、格式与文档门禁全绿。

## 回写落点

- `codespec/specification/01-core.md` §7.2：把「关系对象只在两桥投影、Linux 仍申报为空」改为三桥均已投影，并写明前向/反向口径与裁剪差异。
- `codespec/specification/06-app-platform.md` §6.4：线格式契约补 `GetRelationSet` 的 `a(ua(so))` 与当前投影范围，把关系集从空位清单移出。
- `codespec/GUIDELINE.md` §37.2：⑤ 由「Linux 名字照样跟随但 `GetRelationSet` 仍为空」改为已投影。
- `codespec/specification/08-tooling.md` §7.5：探针条目补 `GetRelationSet` 检查面与新增验收项。
- 根目录变更记录 Unreleased 的 Added 节记一条。
- 本提案在判据齐备后流转至已归档。

## 实施记录（2026-11-27）

- 枚举放在 `State` 与 `CoordType` 之间，注释写明「本桥目前只投影前向，反关系须全树反查，属独立增量」。
- `relations()` 不重复解析 `labelled_by` 键：语义树的三条降级（未命中 / 目标无名 / 成环）已把 `labelled_by_id` 归零，此处只补一道 AT-SPI 裁剪判据。
- 落线沿用 `append_cache_row` 的 struct 写法（`iter_open_container(&arr, AURORA_TY_STRUCT, nullptr, &st)`，返回 0 = 失败）；数组元素签名必须给 `(ua(so))` 而不是 `ua(so)`——`GetChildren` / `Cache.GetItems` 的既有注释也记着同一坑（元素签名须带外层括号）。
- 变异自证两处同时注入，定位靠失败点区分：撤裁剪判据 → `drops_unresolvable_target` 在第 636 行转红（`model.relations(21).empty()`）；把类型改成 `relation_label_for` → `projects_labelled_by` 在第 607 行转红（`rows[0].type`）。复原后 18/18 回绿。
- 验证：WSL 侧 `build-wgpu-wsl`（X11 ON，真编 `atspi_bridge.cpp`）`ninja aurora` 与 `aurora_test_runner` 均通过——本机 `build/` 是 Windows，AT-SPI TU 被平台宏挡住不编译，不能用来复核；`utest_atspi_protocol` 18/18（新增 2 例）。真机探针项本机无桌面会话，未实跑，判据按客户端脚本形态与既有 `entry-text` / `static-found` 同路径编写。
- 待人工执行：`aurora_verify_atspi`（需 WSLg 或桌面会话 + python3-gi + atspi typelib），确认 `relation-labelled-by` 为 pass。
