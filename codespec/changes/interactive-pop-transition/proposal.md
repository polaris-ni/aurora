# CHG-099 交互式返回转场：手势跟手、松手裁决与内置左缘手势

| 字段 | 值 |
|:---|:---|
| 变更编号 | CHG-099 |
| 提出日期 | 2026-11-27 |
| 当前状态 | 已归档 |
| 关联需求 | 无 |
| 影响面 | `include/aurora/navigation/navigator_host.h`（新增三段式交互入口与内置左缘手势，`on_paint` 的收尾判定改为双向、`rebuild_display` 的取页来源分流、程序化换页入口先中断会话）、`tests/unit/utest_navigator_host.cpp`（新增七例：跟手提交、取消回退、在途拒绝、程序化中断、带内接管、拖拽提交、纵向不劫持）、`codespec/specification/05-event-navigation.md` §7.1 末句与新增 §7.5、根目录变更记录 Unreleased Added 一条。不改 `AnimationController` / `Animator` / `TransitionLayer` / `Navigator` 的公开面，不改 `RouteTransition` 字段。 |

## 动机

1. **原语齐备但导航层零接线。** 规格 §7.1 末句此前自认「可中断 / 交互式转场所需的原语已在动画层就位……属导航层接线」——`AnimationController::set_progress` 的定位语义、外部脏位当帧写回、`stop` / `reverse` / `forward(-1)` 的中断续播都有单测（`utest_animator`、`utest_gesture` 的 `drag_recognizer_positions_bound_progress_then_playback_takes_over`），但 `NavigatorHost::begin_transition` 只会「进度置 0 → 绑定 0→1 补间 → 立刻 forward」，没有任何入口能让外部把进度停在中途。用户能看见的只有「点了就自己播完」，没有「拖到一半松手」这种交互。
2. **「何时交还控制权」这条契约缺位。** 直接暴露 `set_progress` 并不够：还需要回答三件事——跟手期间要不要套曲线、松手后从哪继续、取消时栈是否已经动过。三条都答错都能跑出「看起来能用」的假象（例如先落栈再反向播放，取消后栈里已经少了一页）。
3. **边缘返回是这类转场的标准驱动，也是唯一能把它验证到底的方式。** 没有内置驱动时，即便补了 API，也没有任何调用方，缺口仍属「未被使用的能力」。

## 变更内容

`NavigatorHost`（`navigation/navigator_host.h`）补三段式交互入口与一套缺省关闭的左缘手势驱动：`on_paint` 的收尾判定改为双向（完成判 1、取消判 0），`rebuild_display` 的取页来源在跟手期改取下层页，五个程序化换页入口在首行中断会话。动画层（`AnimationController` / `Animator` / `SpringAnimation`）与合成层（`TransitionLayer`）零改动——本次只补导航层接线。

### 三段式契约（`begin_interactive_pop` / `set_interactive_progress` / `finish_interactive_pop`）

- **装载不落栈**：`begin` 取栈顶为离场页、`stack()[depth-2]` 为下层页，装合成层并停在进度 0。栈不动，故取消路径不留「退了又推回」的痕迹，以栈变化为信号的消费者（埋点、去重）看不到假事件。
- **跟手 1:1、不经曲线**：`set_interactive_progress` 直写 `progress` 信号源。跟手是直接操作，缓动只在收尾段生效；此时控制器不处于播放态，`Animator::has_active()` 为假，帧由指针事件驱动，不额外常驻帧循环。
- **松手裁决**：进度 ≥ 阈值（缺省 0.5）或离手速度 ≥ 甩动判据（缺省 600 逻辑 dp/s），二者取一即判完成。速度按「本事件位移 / 固定 60Hz 采样假设」估计，与 `DragToDismiss` 同口径。
- **提交即落栈**：`commit = true` 当场 `pop()`，深度立即减一；剩余行程由收尾动画补完，不依赖后续帧。
- **收尾按剩余行程建模**：补间重建为「当前进度 → 端点」，曲线只作用于剩余行程，时长按剩余比例折算。
- **中途换页先中断**：五个换页入口在入口处丢弃交互层并清标记，避免两条转场争同一条 `progress`。
- **在途拒绝再入**：已有转场（含交互态自身）或栈内不足两页时 `begin` 返回 false。

### 内置左缘手势（`set_edge_swipe_back_enabled`，缺省关闭）

- 左缘 `band_dp`（缺省 20 逻辑 dp）带内的按下由宿主接管命中链，带外照常下降。
- 超 `DragRecognizer::slop` 瞬间锁轴：纵向就地放弃，横向且向右才进入交互态；进度 = 位移 / 宿主宽度。
- 触摸经 `TouchDispatcher` 合成的鼠标流走同一入口，不另开触摸通道。
- 已知取舍：带内按下被接管后，同一次手势内的纵向拖动不转交页面（指针捕获已落在宿主）。
- `reduce_motion`：跟手不干预；收尾段由 `AnimationController::tick` 的短路统一落端点。

## 验收判据

- 跟手期 `set_interactive_progress(0.5)` 后进度为 0.5、栈深未变、合成层在场且左右半区像素按返回方向分布；绘制一帧不自行收层。
- `finish_interactive_pop(true)` 后栈深立即减一；`Animator` 推进后进度到 1、合成层被丢弃、像素回到下层页。
- `finish_interactive_pop(false)` 后栈深不变、栈顶仍是离场页；`Animator` 推进后进度回 0、合成层丢弃、像素仍是当前页。
- 仅根页、自动转场在途、交互态自身再入三种情形 `begin` 均返回 false。
- 交互态中程序化 `push` 后交互标记清除、栈按压栈语义前进、展示层回到单页。
- 手势关闭时左缘命中链下降给页面；开启后带内链长 1 且节点为宿主，带外仍下降。
- 带内水平右拖 70% → 进度 0.7，松手后落栈；纵向拖动不进入交互态、深度不变。
- 全量构建、`utest_navigator_host` 全绿、增量 clang-tidy 零 finding、格式与文档门禁全绿。

## 回写落点

- `codespec/specification/05-event-navigation.md` §7.1 末句：由「未兑现项属导航层接线」改为已接线并指向 §7.5。
- 同文件新增 §7.5「交互式返回与边缘手势」：三段式契约、收尾建模、中断与再入规则、内置手势的带宽/阈值/甩动判据与已知取舍。
- 根目录变更记录 Unreleased 的 Added 节记一条。
- 本提案在判据齐备后流转至已归档。

## 实施记录（2026-11-27）

- `NavigatorHost` 新增 `begin_interactive_pop` / `set_interactive_progress` / `finish_interactive_pop` / `is_interactive_transition` 与 `set_edge_swipe_back_enabled` / `edge_swipe_back_enabled` / `set_edge_swipe_commit_threshold`；常量 `AURORA_EDGE_SWIPE_BAND_DP = 20`、`AURORA_EDGE_SWIPE_FLING_DP_PER_S = 600`。三段式全部内联在类内（本头是 header-only 形态的 widget 声明，公开入口须自带函数体）。
- 状态机在 `transitioning_` 之外新增 `interactive_`（跟手中）与 `settling_cancel_`（收尾方向为取消）；`on_paint` 的收尾判定改为「非跟手 + 到达本方向端点」，取消方向判 `progress <= 0`。跟手期即便是 0 或 1 也不收层——松手裁决才是唯一出口。
- 新增成员 `interactive_new_` 缓存下层页：跟手期下层页尚未成为栈顶，`rebuild_display` 按 `interactive_` 分流取页，提交后回到 `current_root()`（同一 `Node`）。
- 收尾复用 `Animator::remove` + `bind` 的既有换绑手法（`ctrl_` 地址恒不变），补间为 `Tween{from, end, curve}`、时长为 `duration * 剩余比例`。
- 内置手势在 `on_hit_test` / `on_hit_test_chain` 里按 `edge_swipe_claims` 接管带内命中（返回 `[this]`，与 `Splitter` 分隔条同写法），在 `on_pointer_event` 里按 `DragRecognizer` 的轴锁与 slop 推进：Press 记录是否在带内（用派发器已折算好的 `local_position`），Move 首次超 slop 且水平向右时 `begin`，Release 裁决。
- 五个换页入口在函数首行调用 `abort_interactive()`；`abort_interactive` 与收尾共用 `drop_transition_layer()`，后者只清状态不重建展示，由调用方各自的 `rebuild_display` 收口。
- 测试新增七例（见判据），全部经公开 API 与 `EventDispatcher` 真实派发路径驱动；像素断言用 `SolidBox` 纯色页避免字体依赖。
- 变异自证（两处同时注入，定位靠失败点区分）：`rebuild_display` 的取页回退成恒取 `current_root()` → `interactive_pop_tracks_finger_and_commits` 转红（跟手期两页同为离场页，左半区不再是下层页颜色）；`on_hit_test_chain` 去掉带内接管 → `edge_swipe_claims_band_only_when_enabled` 转红（链长与节点不符）。复原后 24/24 回绿。
- 验证：`aurora_test_runner` 目标全量构建通过；`utest_navigator_host` 24/24（含新增 7 例），`utest_navigator` / `utest_transition_layer` / `utest_hero` / `utest_gesture` / `utest_animator` 全绿；增量 clang-tidy 1 个 TU 零 finding；`format-check` 1373 文件全 conforming；提案 / 引用 / 同步 / API 契约 / 注释 / 非 ASCII 字面量六项门禁全绿。全量 4952 例中 9 例红，逐条比对均为存量环境项（`utest_coroutine` 超时 4 例、`utest_drag_payload` 缺后端 2 例、`utest_inspector_server` 路由表、`utest_net_engine` 能力查询、`itest_api_json_integrity` 快照失配），与本批无交集。
