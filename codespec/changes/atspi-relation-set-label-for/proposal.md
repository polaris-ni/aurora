# CHG-102 AT-SPI 关系集投影 LABEL_FOR

| 字段 | 值 |
|:---|:---|
| 变更编号 | CHG-102 |
| 提出日期 | 2026-11-27 |
| 当前状态 | 已归档 |
| 关联需求 | 无 |
| 影响面 | `src/aurora/window/detail/atspi_protocol.h`（反向索引成员与 `relations()` 契约）、`atspi_protocol.cpp`（`sync` 建索引、关系集两向投影）、`atspi_bridge.h`（内部头注的空位申报）、`tests/unit/utest_atspi_protocol.cpp`（新增三例、补一例断言）、`tools/verify/atspi_live_probe.cpp`（新增真机验收项 `relation-label-for`）、`codespec/specification/01-core.md` §7.2、`06-app-platform.md` §6.4、`codespec/GUIDELINE.md` §37.2、根目录变更记录 Unreleased 的 Added 一条。不改公开 API、不改线格式。 |

## 动机

1. **反关系是读屏导航的另一半。** 前向 `LABELLED_BY` 让客户端从输入框跳回它的标签；反向 `LABEL_FOR` 让客户端从标签列出所有以它为标签的控件（表单里的「这个说明属于哪些输入项」）。前者已投影，后者仍是空位。
2. **反关系无法从单节点字段读出。** `labelled_by_id` 只存在于引用方，目标节点上没有任何「谁以我为标签」的字段。要回答「谁以我为目标」必须全树反查；若放在查询时逐节点扫，每次 `GetRelationSet` 都是 O(n)，且客户端遍历整棵树时退化成 O(n²)。
3. **前一笔提案已把它列为独立增量。** `codespec/changes/atspi-relation-set-labelled-by/proposal.md` 明确记录反向未投影及其原因，本笔按该边界补齐，不重开前向语义。

## 变更内容

### 折算层（`atspi_protocol.h` / `atspi_protocol.cpp`）

- `AtspiModel` 新增 `labelled_by_rev_`：`目标 id → 引用方 id 表`（先序、确定序）。在 `sync` 重建存活表时一并重建：只收存活节点作引用方，目标一侧是否存活留给查询时的 `ref_of` 判。查询侧因此是 O(1)，不引入全树扫描。
- `relations(id)` 改为返回两向行表，按关系类型升序（反向 `LABEL_FOR` = 1 在前，前向 `LABELLED_BY` = 2 在后）——顺序漂移会让按索引读行的客户端取错关系。
  - 反向：查 `labelled_by_rev_[id]`，逐引用方取 `ref_of`，空引用剔除；全被剔除则不出行。一条关系可带多个目标（多个控件共用同一标签），按 AT-SPI 口径聚成一行多目标，不是「每对一行」。
  - 前向：仍直接读语义树解析结果 `labelled_by_id`，不重新解析控件上的键，保留「目标未入树 / 目标无名 / 成环」三种降级。
  - 两向共用同一条裁剪判据：被 AT-SPI 树裁掉的装饰节点（`!is_control && !is_content`）没有对象路径，涉及它的那一侧整条不投影，避免客户端拿到坏链。
  - 合成 App / Frame 与未知 id 仍返回空表（「有关系集接口但为空」不是错误）。

### 桥层（`atspi_bridge.h`）

- 内部头注的空位清单删去 `LABEL_FOR`，改写为两向都投影并说明反向索引随快照同步重建。纯注释改动，线格式 `a(ua(so))` 与 `reply_relation_set` 实现不动。

### 真机判据（`tools/verify/atspi_live_probe.cpp`）

- 新增 `relation-label-for` 验收项：在 caption 上取 `GetRelationSet` 的 `LABEL_FOR`（类型 1），断言目标里含 `Role.ENTRY`。断言角色而不是名字——引用式关联下 entry 的 Name 已跟随 caption，按名字分不开两侧。GI 枚举名缺失时退回协议值 `1`，与前向的「退回 2」同口径。

## 验收判据

- 目标节点回一条 `LABEL_FOR`，目标引用指向引用方（不是自身），且 bus 为 `env.self_bus`。
- 两个控件共用同一标签时聚成一行两个目标，顺序为快照先序。
- 中间节点同时是「别人的标签」与「有标签的控件」时回两行，类型为 `LABEL_FOR`、`LABELLED_BY`（升序）。
- 引用方被裁剪出存活表时反向整条不投影；同一快照把 `is_control` 改回 true 后照常投影（证明空表来自裁剪判据，不是夹具没装配）。
- 变异自证：禁用反向分支 → 四条关系用例转红；复原后全绿。
- 全量构建、`utest_atspi_protocol` 全绿、增量 clang-tidy 零 finding、格式与文档门禁全绿。
- 真机（WSLg 桌面会话）：`aurora_verify_atspi` 的 `relation-label-for` 为 pass。

## 回写落点

- `codespec/specification/01-core.md` §7.2：三桥投影口径从「前向已投影、反向属独立增量」改为两向均已投影，并写明反向索引与裁剪对称口径。
- `codespec/specification/06-app-platform.md` §6.4：线格式契约段把 `LABEL_FOR` 从空位清单移出，写明两向与行序。
- `codespec/GUIDELINE.md` §37.2：⑤ 的 Linux 投影描述改为两向，去掉「反向未投影」。
- 根目录变更记录 Unreleased 的 Added 节记一条。
- 本提案在判据齐备后流转至已归档。

## 实施记录（2026-11-27）

- 索引建在 `sync` 而不是查询时：查询侧 O(1)，且快照切换时随存活表一起原子重建，不会读到上一帧的引用关系。
- `relations()` 只做「取引用 + 过滤空引用」，不重复实现位比较或名字匹配；前向的真值源仍是语义树的 `labelled_by_id`。
- 行序固定在 `label_for`(1) → `labelled_by`(2)，由代码书写顺序保证，并由 `model_relation_set_orders_label_for_before_labelled_by` 钉死。
- 变异自证：把反向分支条件临时改成 `false && ...` → `projects_labelled_by` / `projects_label_for` / `orders_label_for_before_labelled_by` / `drops_trimmed_referencing_node` 四条转红；复原后 21/21 回绿。
- 验证：WSL `build-wgpu-wsl`（X11 ON，AT-SPI 真编）`ninja aurora` 通过；`utest_atspi_protocol` 21/21（新增 3 例、补 1 例断言）。Windows `build/` 的平台宏挡住 AT-SPI TU，不能用来复核。
- 待人工执行：`aurora_verify_atspi`（需 WSLg 或桌面会话 + python3-gi + atspi typelib），确认 `relation-label-for` 为 pass；本机无桌面会话，该项只到脚本形态与既有 `relation-labelled-by` 同路径。
