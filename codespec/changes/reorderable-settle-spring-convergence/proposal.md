# CHG-095 ReorderableList 落位弹簧收口到 SpringAnimation

| 字段 | 值 |
|:---|:---|
| 变更编号 | CHG-095 |
| 提出日期 | 2026-11-26 |
| 当前状态 | 已归档 |
| 关联需求 | 无 |
| 影响面 | `include/aurora/widget/reorderable_list.h`：`drag_follow_` 由 `float` 改为 `State<double>` 句柄，私有 `spring_active_` / `settle_t_` / `tick_settle` 三件套换成 `SpringAnimation` 成员；`codespec/specification/04-widget.md` §3.4 的落位动画行改口径；根目录变更记录 Unreleased Changed 一条。不改构造签名、不改 `drag_follow()` / `is_settling()` / `set_spring()` 等公开访问器语义，不改拖拽与键盘两条换位通道。 |

## 动机

1. **全仓最后一处同构私有弹簧。** 动画引擎把「累积模拟时间 → 求值 → `is_settled` 定格 → 停帧」上提为公共原语 `SpringAnimation`（`include/aurora/animation/spring.h`）后，`DragToDismiss` 已收口复用；穷举复核确认 `SpringSimulation` 在 `spring.h` 之外只剩 `ReorderableList` 一处直用（`spring_active_` + `settle_t_` + `tick_settle`），收敛判定与停帧纪律在仓内仍有两份手写实现。
2. **阻塞点是值汇而非弹簧本身。** 该控件落位写普通成员 `drag_follow_` 并靠重排绘制生效，而 `SpringAnimation` 的写回目标是 `State<double>`。先前的动画能力提案把这一项划为「另开提案裁决」的收口边界，本提案即该裁决的落点。

## 裁决与依据

**取「给控件加 `State<double>` 句柄」。**

- 仓内已有同层同类先例：`DragToDismiss` 的成员布局就是 `State<double> progress_{0.0};` 紧跟 `SpringAnimation spring_anim_{progress_};`，本项按同一范式落码，全仓弹簧驱动归一到一种写回模型，不引入第二种构造形态。
- 无新增公共 API：`State<double>` 是既有类型，`SpringAnimation` 是既有原语；对外访问器 `drag_follow()` 继续返回 `float`（内部取 `.get()`），调用方零改动。
- 不选「给原语加回调式值汇」：该形态为一个消费者扩公共面，且 `animate_to` 需要读起点值，读写两端都要 sink，会把「弹簧即插到 State」的第一读感拆成两套。
- 进入响应式图的代价可界：该句柄**不进** `collect_signals`（数据源 `items_` 仍是唯一发布源），故没有订阅者、不触发重建；每帧一次 `State::set` 的发布成本是一次共享载荷赋值与等值去重比较。本提案以「拖拽期间子项对象地址不变」与「`item_count()` 稳定」两条件钉住「不触发重建」。

## 变更内容

### 1 值汇改为 State 句柄

`drag_follow_` 由 `float` 改为 `State<double> drag_follow_{0.0}`。所有读点改 `.get()`（`drag_follow()` 访问器、`item_rect`、`drag_follow_offset`、`update_drag` 的速度差分与中心计算、`tick_auto_scroll` 的屏幕位置守恒），所有写点改 `.set(...)`（起拖归零、跟手推进、自动滚边补偿、提交清零）。

### 2 收口到公共弹簧驱动

删去 `std::optional<SpringSimulation> spring_active_`、`double settle_t_` 与 `tick_settle(dt)`，改为成员 `SpringAnimation spring_anim_{drag_follow_}`：

- 松手：`spring_anim_.animate_to(target, spring_, velocity)`，状态置 `Settling`；起点仍是 `drag_follow_` 当前值，初速度沿用帧间差分估计并夹在既有上界内。
- 每帧：`spring_anim_.tick(raw_dt)`；返回后以 `is_running()` 判定格（与 `DragToDismiss::tick` 同一观测形态），定格即 `commit_drop()`。
- 收敛判定与定格写终值由原语统一提供，`on_settled` 不再另挂回调（避免在 `advance` 内重入本控件的状态清理）。

### 3 保留的两条既有语义

- **`reduce_motion` 同步落位**：`end_drag` 仍在起播前短路（`current_accessibility_settings().reduce_motion` 为真或位移小于阈值时直接写目标并 `commit_drop`），松手当帧即完成，不产生「先进 Settling 再于下一帧定格」的一帧延迟；落位动画中途开启无障碍时由 `SpringAnimation` 的逐帧短路接管。
- **冻结帧不标脏**：`on_tick` 仍先用 `scaled_frame_dt(raw)` 作「本帧是否推进」的谓词，`<= 0` 即返回（不 tick、不写值、不标脏、不请求帧）；随后把**裸** dt 交给 `spring_anim_.tick`，折算只在原语内发生一次，不构成第二重缩放。

### 4 不变面

不改 `reorder(from, to)` 的插入位语义与数据契约，不改让位位移、命中链屏蔽、自动滚边的几何口径，不改键盘重排路径，不改 `SpringAnimation` / `SpringSimulation` 的公共契约，不改其余任何控件。

## 验收判据

1. **结构收敛**：`ReorderableList` 类体内出现 `SpringAnimation` / `spring_anim_` / `animate_to` / `is_running`，且不再出现 `SpringSimulation` / `is_settled` / `settle_t` / `spring_active_`（符号级核对，读头文件文本）。
2. **落位行为不回退**：`settle_animation_approaches_slot_without_jump` 全绿（逐帧逼近、提交后无跳变）；`drag_reorders_item_and_shields_child_pointer_events` / `plain_items_support_whole_item_drag` / `clickable_item_body_does_not_start_drag_but_handle_band_does` 全绿。
3. **无障碍与缩放纪律不回退**：`reduce_motion_commits_without_frame_animation`（松手即落位、中途开启下一帧落定）、`settle_spring_frame_count_halves_with_time_scale`（2.0 倍率帧数折半）、`frozen_time_scale_pauses_settle_without_frame_requests_and_thaw_resumes`（冻结不请求重绘、解冻续跑）全绿。
4. **不触发重建**：拖拽多帧后子项对象地址与 `item_count()` 不变（`drag_follow_` 不入信号采集面）。
5. **变异自证**：把 `end_drag` 的起播改回「直接写目标 + 提交」（跳过弹簧）后，判据 2 的「逐帧逼近」断言必须转红；恢复后回绿。
6. 格式 dry-run、文档三项门禁、增量 clang-tidy 改动 TU 零 finding。

## 回写落点

- `codespec/specification/04-widget.md` §3.4：落位动画行补「落位位移是 `State<double>`、弹簧驱动复用公共 `SpringAnimation`」的口径，保留「`reduce_motion` 直接落位 / 自驱动 `tick_gestures`」两句。
- 根目录变更记录 Unreleased 的 Changed 节记一条。
- 本提案在判据齐备后流转至已归档。

## 实施记录（2026-11-26）

- 值汇按裁决取 `State<double>`：`drag_follow_` 改句柄，读点一律 `static_cast<float>(drag_follow_.get())`、写点 `drag_follow_.set(...)`；公开访问器 `drag_follow()` 仍返回 `float`。
- 私有三件套删除：`spring_active_` / `settle_t_` / `tick_settle` 移除，成员换成 `SpringAnimation spring_anim_{drag_follow_}`；松手 `animate_to(target, spring_, velocity)`，每帧 `spring_anim_.tick(raw_dt)` 后以 `is_running()` 判格并 `commit_drop()`（与 `DragToDismiss::tick` 同一观测形态，不挂 `on_settled` 以免在 `advance` 内重入状态清理）。
- 冻结纪律保留且不构成第二重缩放：`on_tick` 先用 `scaled_frame_dt(raw)` 作谓词，`<= 0` 直接返回；随后把**裸** dt 交 `SpringAnimation::tick`，折算只在原语内发生一次。
- 判据证据：`utest_reorderable_list` 26/26、`itest_reorder` 2/2、`utest_gesture` 21/21、`utest_spring` 14/14 全绿；新增符号级用例钉住类体内 `SpringAnimation` / `spring_anim_` / `animate_to` / `is_running` 在场且 `SpringSimulation` / `is_settled` / `settle_t` / `spring_active_` 消失，新增「拖拽期子项地址与数据不变」用例钉住不触发重建。
- 变异自证：把 `end_drag` 的起播换成「直接写目标 + 提交」后，`settle_animation_approaches_slot_without_jump` 在 `is_settling` 处转红（确认逐帧弹簧是判据依赖）；恢复后回绿。
- 回写：`04-widget.md` §3.4 落位动画行、`05-event-navigation.md` §6.2 的 dt 漏斗清单（`ReorderableList` 落位弹簧改注「经 `SpringAnimation` 自驱」，原文引用的 `tick_settle` 已不存在）、Unreleased `Changed` 一条。`include/` 公共类布局改动（新增 `State` 与 `SpringAnimation` 成员、删除两成员）属内部实现细节，无签名变化。
