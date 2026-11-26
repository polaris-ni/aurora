# CHG-099 非恒等变换离屏缓冲与修饰链分派的每帧固定开销收敛

| 字段 | 值 |
|:---|:---|
| 变更编号 | CHG-099 |
| 提出日期 | 2026-11-26 |
| 当前状态 | 已归档 |
| 关联需求 | 无 |
| 影响面 | `src/aurora/widget/widget.cpp`（`Widget::render_into` 的非恒等矩阵分支：离屏 `Painter` 的申请与归还）、`include/aurora/modifier/modifier.h` 与 `src/aurora/modifier/modifier.cpp`（`Modifier::transform` / `Modifier::paint_boxes` 的节点分派缓存，**仅新增私有成员**）。公共 API 结构与 `aurora_api.json` 无差异 |

## 动机

主帧路径上有两处与窗口内容无关、随控件数与图层深度线性放大的**每次调用固定开销**，本机实测（Release `-O3`，MinGW GCC，同机同构建）：

1. **非恒等变换的离屏缓冲每帧重新分配。** `Widget::render_into` 对每个带旋转 / 缩放的控件新建一次 `Painter sub`，再由 `begin` 分配整块像素缓冲。`std::vector` 的 `assign` 同时承担「分配」与「首次触页」两项成本，后者在 1~2MB 以上陡增（页错误）。同一缓冲尺寸下的两种口径：

   | 离屏缓冲 | 新建 + `begin` | 复用 + `begin` |
   |:---|:---|:---|
   | 234 KB | 3.4 µs | 3.3 µs |
   | 937 KB | 16.3 µs | 15.4 µs |
   | 2.0 MB | 411 µs | 44 µs |
   | 3.6 MB | 767 µs | 85 µs |
   | 8.1 MB | 1613 µs | 189 µs |

   即 2MB 档以上每帧多付约 0.7~1.4 ms；页面错误单独计费（malloc + 首次触页基线约 130~180 µs/MB）与上表的差值同量级。

2. **修饰链解释逐节点 `dynamic_cast`。** `Modifier::transform` 对链上每个节点依次尝试 6 个 `dynamic_cast`，实测 5 节点链 **304 ns/次**（空链 3.9 ns，折合约 60 ns/节点，代价主要在 RTTI 遍历）。该函数每个控件每帧至少被调用两次（`Widget::paint` 判 DL 可缓存、`Widget::render_into` 取变换信息），300 控件约 182 µs/帧。`Modifier::paint_boxes` 额外 **172 ns/次 + 恒定 1 次堆分配**（`boxes.reserve(nodes_.size())`），而绝大多数链上没有 `AlignNode` / `OffsetNode`，返回值恒为空。

边界：`BlurNode` 的临时缓冲实测仅 78 ns，不在本案范围。

## 变更内容

1. `Widget::render_into` 的非恒等分支：离屏 `Painter` 改从线程局部的 LIFO 复用池借出 / 归还（RAII 租借对象），`begin` 仍按原语义整块清零（不清零会让透明区域合成出上帧残影）。池容量设上限，超出即析构，避免长尾保留过多大缓冲。录制态的 `composite(std::move(sub), ...)` 会接管像素缓冲，此路径归还后缓冲为空，下次 `begin` 照常重新分配——与改动前等价，不额外引入拷贝。

2. `Modifier` 增加**私有**的节点分派缓存：按链序缓存「语义类型 + 节点指针」，`nodes_.size()` 与逐项指针比对校验，链原地变更或新增节点后自动重建。`transform()` 与 `paint_boxes()` 改为按缓存类型 `static_cast` 分派，不再逐节点 `dynamic_cast`；无盒收缩节点时 `paint_boxes` 直接返回空表（不再 `reserve`）。`TransformInfo` 的语义（累加次序、`hit_size` 只被 `AlignNode` 收缩、`Padding` 不收缩）逐条不变。

3. 不改变公共 API 签名、枚举与 `aurora_api.json`；缓存成员全部私有，`Modifier` 的拷贝 / 移动仍共享同一批 `shared_ptr` 节点，拷贝后的缓存对新链同样有效（校验可自证）。

## 验收判据

1. 像素一致性：`ctest --preset ninja-test` 全绿；`utest_modifier` / `utest_modifier_transform` / `utest_modifier_paint` / `utest_widget` / `utest_offscreen` 与既有 golden 场景逐位 0 差异。离屏缓冲复用只影响分配时机，不得改变任何像素。

2. 语义等价：`paint_boxes` 的「无收缩节点返回空表」、`TransformInfo::hit_size` 仅被 `AlignNode` 收缩、`Padding` / `PaddingEdges` 不收缩三条由既有用例守护；缓存校验失效（链追加节点）须由新增单测覆盖——同一 `Modifier` 在 `transform()` 之后追加 `AlignNode`，再一次 `transform()` 必须看到新节点。

3. 分配可计数：`paint_boxes` 在无收缩节点的链上堆分配次数由 1 降为 0（以库外探针计数 `operator new`，见实施记录）；测试侧只断言语义与缓存重建，不引入全局分配钩子（该基建已移出，见 CHG-079）。

4. 性能：同机同构建记录改动前后 `TransformInfo` 单次耗时、`paint_boxes` 单次耗时与分配次数、以及离屏合成场景的整帧均值；只接受实测改善，`perf_gates.json` 阈值不因本案收紧。

5. 门禁：`aurora_api.json` 无差异；`check_api_schema_sync`、`check_naming_conventions`、`check_api_budget`、`check_doc_comments`、`format-check` 通过（`lint` 只跑改动文件）。

## 回写落点

- `codespec/specification/07-environment-modifier.md` §7.3 / §7.4：补「修饰链分派缓存」与「无收缩节点早退」的实现约束，明确语义不变量不变。
- `codespec/ARCHITECTURE.md` §10.5：补「离屏合成缓冲按嵌套深度复用、容量有上限」与「修饰链解释不得逐节点 RTTI」两条热路径约束。

## 实施记录

落地内容（像素与 `TransformInfo` 语义逐位不变，由既有用例守护）：

- `Widget::render_into` 非恒等分支改 `OffscreenPainterLease`（函数内 `thread_local` 的 `unique_ptr<Painter>` LIFO 池，容量上限 2）；`begin` 保持整块清零，归还前复位全局透明度。录制态 `composite(Painter&&, ...)` 仍接管像素，该路径下次 `begin` 重新分配（与改动前等价）。
- `Modifier` 新增私有分派缓存（`TransformOp` 按 `nodes_` 同下标存放「语义类型 + 节点指针」）与 `ensure_transform_ops()`：链长 + 逐项指针校验，`transform()` / `paint_boxes()` 改 `static_cast` 分派；`paint_boxes` 无收缩节点时不再 `reserve`。
- 新增单测（`utest_modifier`）：`transform_info_rebuilds_cached_dispatch_after_in_place_append` 与 `paint_boxes_rebuilds_cached_dispatch_after_in_place_align_append`——先在单节点链上跑一次解释让缓存落定，再经 `.then()` 就地追加节点，断言第二次解释看到新节点。

反证实测（同机 Release `-O3`，MinGW GCC，探针在库外，未入库）：

- `transform()` 5 节点链：304 ns → 12.7~35 ns（同码多轮波动区间，约 8~24 倍）。
- `paint_boxes()` 无收缩 5 节点链：172 ns + 每次 1 次堆分配 → 4.7 ns + 0 次分配；含 Align / Offset 的链：172 → 30.8 ns（返回值仍是 `std::vector`，1 次分配不变）。
- 离屏缓冲（机制级，池命中即复用行）：2.0MB 411 → 44 µs，3.6MB 767 → 85 µs，8.1MB 1613 → 189 µs。
- 端到端参照：640×360 @ scale 2 的单个旋转控件整帧 paint 仍约 11.5 ms，其中离屏合成 `composite_pixels` 占绝大部分，本案只削掉其分配段约 0.7 ms；合成内核本身不在本案范围。

需独立提案的遗留项：离屏合成的逐像素矩阵求逆 / 采样是同一场景的下一主项，改动涉及 `composite_pixels` 的取样路径与逐位判据，另案处理。
