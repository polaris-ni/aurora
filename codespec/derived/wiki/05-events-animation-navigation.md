# 事件、焦点、动画与导航

> 衍生物（LLM 编译层）· 非契约 · 快照 2026-12-30 · 权威来源见文末

## 1 事件模型

- 事件沿控件树从命中目标向上冒泡；`Widget::on_pointer_event` 写 `e.handled = true` 即停止冒泡，纯展示控件不拦截以放行父级点击。
- **命中测试用局部坐标**：以 `Rect{Point{0,0}, bounds.size}.contains(local)` 判定，而非直接对 bounds 判定；命中几何与绘制同源。
- 事件是同步派发，全部发生在主线程；键盘 / 文本输入 / IME 组合走独立路径，不经命中链。
- 平台后端把原生事件（Win32 / X11 / Wayland / macOS / WASM / Headless）翻译为统一的指针、滚轮、触控、键盘、文本与文件拖放事件。

## 2 焦点与手势

- 焦点在独立焦点树中维护，键盘遍历顺序与命中测试无关；可见性与可聚焦性由控件状态决定。
- 手势识别（点击、双击、长按、拖拽、滑动等）在事件流之上分层，识别器可声明参与程度；滚动与惯性滑动由 `Scroll` 及手势层协作。

## 3 动画

- 时间轴驱动器是 `Animator`：按帧推进动画控制器，把帧步长折算为动效步长。
- **dt 单一漏斗**：帧步长到动画步长的折算只经 `scaled_frame_dt`（或 `Animator::scale_frame_dt`）一次；下游求解器（`ScrollGlide`、`SpringSimulation`、`AnimationController`）保持纯时序、不感知倍率，避免倍率平方。
- `PlaybackMode::Repeat` 只改变「到达端点之后怎么办」，不改单次播放的进度方程、曲线、终值；`on_completed` 仍只在终态帧触发一次。
- `reduce_motion` 优先于循环：无障碍档单帧落到目标端点即止。
- 空闲帧不产生常驻帧：控制器不置脏、绑定不写回、`has_active()` 转假。

## 4 导航

- 页面栈位于 `navigation/`：push / pop / replace 与转场动画由导航器管理；页面生命周期与状态作用域（`Provider` 等）跟随导航栈。
- 导航与状态、动画解耦：页面切换由状态驱动，转场由动画层求值，不改变 widget 协议。

## 5 权威来源

- [`05-event-navigation.md`](../../specification/05-event-navigation.md)：事件模型、命中测试、焦点、手势、动画、页面栈。
- [`ARCHITECTURE.md`](../../ARCHITECTURE.md) §7 事件与命中测试、§11 设计不变量（命中测试局部坐标、事件冒泡协议、动画 dt 漏斗）。
- [`04-widget.md`](../../specification/04-widget.md)：控件事件虚接口契约。
