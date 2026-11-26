# CHG-096 转场类型增 Cupertino 视差推入

| 字段 | 值 |
|:---|:---|
| 变更编号 | CHG-096 |
| 提出日期 | 2026-11-26 |
| 当前状态 | 已归档 |
| 关联需求 | 无 |
| 影响面 | `include/aurora/navigation/route.h` 的 `TransitionKind` 增一枚 `Cupertino`；`include/aurora/navigation/transition_layer.h` 的 `on_paint` 按类型分档（新增视差位移 + 下层页压暗 + 返回时层序翻转）；`codespec/specification/05-event-navigation.md` §7.1 的转场类型现状；根目录变更记录 Unreleased Added 一条；单测扩在既有同源文件 `tests/unit/utest_transition_layer.cpp`。不改 `RouteTransition` 字段与缺省值、不改方向位语义、不改 `NavigatorHost` 接线、不改 `Fade` / `Slide` 的像素结果。 |

## 动机

1. **跨平台外壳的主流动效缺一档。** `TransitionKind` 只有 `Fade` 与 `Slide`：前者无方向感，后者整幅对开、两页互不遮挡。iOS 导航栈的压入是「新页整幅盖上来、旧页只退三成并变暗」——层级感与返回手势的视觉预期都由这个视差比例承载，用 `Slide` 顶替会得到完全不同的观感（两页对开、无遮挡、无压暗）。规格 §7.1 现文明写「`TransitionKind` 目前只有 `Fade` / `Slide` 两态」，本批补上第三种。
2. **改动面收敛在合成层一处。** 转场类型只参与 `TransitionLayer::on_paint` 的几何与压暗计算，`RouteTransition` / `PageRouteBuilder` / `NavigatorHost` 的接线无需变动，方向位沿用既有「动作决定方向」的口径。动画层原语（`set_progress` / 分段曲线 / `SpringAnimation`）已就位，不依赖新的动画能力。

## 变更内容

### 1 枚举增一档

`TransitionKind` 增 `Cupertino`：新页整幅右入，旧页只左移 `0.3 ×` 层宽并随进度压暗；返回（方向位为真）时反向——离场页右出、下层页从 `-0.3 ×` 层宽回到原位并由暗转亮。

### 2 合成公式

- 视差比例与最大压暗量收敛为类内常量（`AURORA_CUPERTINO_PARALLAX = 0.3`、`AURORA_CUPERTINO_DIM = 0.12`），不散落在绘制代码里。
- 压暗实现为在**下层页**矩形上叠一层黑色半透明（`Color{0,0,0,α}`，α 由进度线性插值到 `0.12 × 255`）；不做缩放、不改子控件透明度，故纯软件光栅下无额外离屏合成。
- **层序按方向翻转**：`Fade` / `Slide` 与 `Cupertino` 压入都是新页在上；`Cupertino` 返回时离场页在上、下层页先画。原因在于视差使两页产生重叠区（压入时 0.7~1.0 层宽，返回时 0~0.3 层宽），若沿用「新页后画」的固定次序，返回过程中下层页会盖住离场页。
- 两页绘制次序因此不再固定，Hero 的捕获态（Source / Target）改由单页绘制辅助在画每一页前就地置位，采集结果与次序无关；`draw_hero_morph` 仍在两页画完之后叠加。

### 3 不变面

`Fade` / `Slide` 的像素结果逐位不变（同一组偏移公式与透明度公式）；`RouteTransition` 的字段、缺省值与 `PageRouteBuilder` 的链式接口不变；方向位仍由导航动作决定、路由声明不增字段；命中链仍取新页优先再回退旧页（既有口径，`Slide` 同样如此，本批不扩大改动面）。

## 验收判据

1. **压入像素**：`Cupertino` 正向 t=0 旧页占满；t=0.5 右半被新页覆盖、左半为压暗后的旧页（红通道下降且绿蓝仍为 0）；t=1 新页占满。
2. **返回像素与层序**：`Cupertino` 反向 t=0 离场页占满；t=0.5 左侧露出压暗的下层页、重叠区（50~85dp）仍是离场页颜色（层序若反该处会被下层页覆盖）；t=1 下层页占满且压暗归零。
3. **既有形态不回退**：`layer_fade_*` / `layer_slide_*` / `layer_reverse_flag_does_not_affect_fade` / Hero 配对用例全绿。
4. **变异自证**：把返回路径的层序改回「新页后画」，判据 2 的重叠区断言必须转红；恢复后回绿。
5. 格式 dry-run、文档三项门禁、增量 clang-tidy 改动 TU 零 finding。

## 回写落点

- `codespec/specification/05-event-navigation.md` §7.1：把「`TransitionKind` 目前只有 `Fade` / `Slide` 两态」改写为三态并各给一句形态说明；若该节另有转场类型清单，同步补 `Cupertino`。
- 根目录变更记录 Unreleased 的 Added 节记一条。
- 本提案在判据齐备后流转至已归档。

## 实施记录（2026-11-26）

- `TransitionKind` 增 `Cupertino`，注释写明「新页整幅右入、旧页只左移三成并逐帧压暗，返回时反向」。
- `TransitionLayer::on_paint` 重构为「先算两页矩形与压暗量 → 单页绘制辅助按需切捕获态并叠暗层 → 按层序调用」：`Slide` 的偏移公式与 `Fade` 的透明度公式逐字保留；`Cupertino` 用类内常量 `AURORA_CUPERTINO_PARALLAX = 0.3` 与 `AURORA_CUPERTINO_DIM = 0.12`。
- 层序按方向翻转（`new_on_top = kind_ != Cupertino || !reverse_`），Hero 的 Source / Target 捕获态改由单页辅助在画每一页前就地置位，采集结果与绘制次序解耦。
- 判据证据：`utest_transition_layer` 13/13（新增压入与返回两例，既有 Fade / Slide / Hero 用例全部保持绿）。
- 变异自证：把层序固定为「新页在上」后，返回用例在 t=0 与 t=0.5 的重叠区断言同时转红（`get_pixel(25)` 与 `get_pixel(75)` 都不再是离场页颜色）；恢复后回绿。
- 回写：`05-event-navigation.md` §7.1 的转场类型段改三态并写明层序差异；Unreleased `Added` 一条。未改 `RouteTransition` / `PageRouteBuilder` / `NavigatorHost`。
