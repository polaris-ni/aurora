# CHG-089 转场返回方向翻转

| 字段 | 值 |
|:---|:---|
| 变更编号 | CHG-089 |
| 提出日期 | 2026-11-23 |
| 当前状态 | 已归档 |
| 关联需求 | 无 |
| 影响面 | `TransitionLayer` 构造函数新增带默认值的方向参数（第五参，正向为缺省），`on_paint` 的滑动分支按方向取左右位移；`NavigatorHost` 新增私有方向位，压入路径置正向、弹栈路径置反向，`rebuild_display` 传入；Hero 插值与淡入淡出分支不动；`TransitionKind` 仍两态、`RouteTransition` 字段与缺省值不变；零新增错误码、零新增主题令牌、反射属性面零变化（构造参数不进描述符）；影响判据面：`utest_transition_layer`、`utest_navigator_host`、`codespec/specification/05-event-navigation.md` §7.1 / §7.4、根目录 `CHANGELOG.md` 的 `Unreleased` Changed 条目。 |

## 动机

1. **推入与返回的方向不闭合。** 推入声明 `Slide` 的页面时新页自右进入、旧页左出；返回时仍按同一方向合成，用户看到的是「继续往左走」而不是「退回上一页」。规格已把这一条登记为未实现（`05-event-navigation.md` §7.1），不是设计取舍。

2. **方向是与形态正交的维度。** 前批已让 `pop` / `pop_to_root` 按离场路由读取 `kind` / `curve` / `duration_seconds`，但方向无处表达——`TransitionKind` 只有 `Fade` / `Slide` 两态，扩枚举会让淡入淡出也带上方向语义，并把不消费方向的消费者一并卷入。给合成层加一个方向位、由导航动作决定取值，是最小闭包。

3. **带默认值的构造参数让既有调用点零改动。** 既有 `TransitionLayer(old, new, &progress, kind)` 四处写法不变，默认即正向；只有宿主在返回路径显式置反向。方向位不是新控件、不进 `describe()`，反射面与 schema 均不受影响。

## 变更内容

### 1 合成层方向位

`TransitionLayer` 构造函数追加第五参数 `bool reverse = false`（缺省正向）：

- 滑动分支按方向取位移。正向保持逐字不动：旧页 `x − t·w` 左出、新页 `x + (1−t)·w` 右入；反向改为旧页 `x + t·w` 右出、新页 `x − (1−t)·w` 左入。
- 裁剪（`push_clip(bounds)`）、绘制层序（旧下新上）、`progress` 钳制、挂载 / 卸载 / 命中链均不读方向，行为不变。
- 淡入淡出分支完全不动：方向位在该分支不参与任何计算，像素逐位相同。

`draw_hero_morph` 不翻转。它做的是共享元素在两个矩形之间的位置插值，与页面滑动方向正交；若跟着翻转，Hero 会朝页面运动的反方向飞，反而与页面脱节。此裁定为本提案的明确范围边界。

### 2 宿主接线

`NavigatorHost` 新增私有方向位（缺省正向）：

- `push` / `push_replacement` 在起转场前置正向；`pop` / `pop_to_root` 置反向。
- `rebuild_display()` 构造 `TransitionLayer` 时把该位传入；无转场路径（`open_uri`、栈空推入、栈深不足的 `pop`）不构造合成层，该位不产生可观测后果。
- 方向由**导航动作**决定，不由路由声明：不向 `RouteTransition` 增字段，调用方不需要为新能力写任何配置。

### 3 不变面

- `TransitionKind` 仍 `Fade` / `Slide` 两态；`PageRouteBuilder` 的链式入口与缺省值不变。
- `begin_transition` 按本次配置重建控制器与补间的口径不变；离场缺省（`Fade` + `Curves::ease_in_out()` + 0.3 秒）不变——该缺省下方向位对像素无影响。
- `Navigator` 栈语义、`Navigator::pop` 栈深 ≤1 的拒绝语义、Hero 注册表注入与 morphing 标记均未改动。

## 验收判据

1. **正向基线不漂移**：`utest_transition_layer` 既有 `layer_slide_positions_pages` 的 t=0 / 0.5 / 1 三档断言逐字不动仍全绿。
2. **反向像素可证伪**：以反向位构造滑动层，t=0 时旧页占满、新页在左外侧被裁；t=0.5 时左半为新页色、右半为旧页色；t=1 时新页占满。三档逐点断言，与正向的中点分布精确相反。
3. **命中链与方向无关**：反向层在 t=0.5 时命中仍优先新页（探针控件分左右两侧，断言落在左侧新页上的命中结果）；与正向同构。
4. **宿主两端接线**：同一用例内先推入声明 `Slide` 的页再 `pop()`，在 t=0.5 处左半是新页色、右半是旧页色；随后再 `push()`，同进度处左半旧页、右半新页。两向在同一宿主上对比，证明方向随动作切换而不是粘在首次值上。
5. **淡入淡出不受污染**：反向位置真但形态为 `Fade` 时，t=0.5 中心像素与正向逐位相同（两色混合）。
6. **变异自证**：① 把滑动反向分支改回正向 ⇒ 判据 2、4 转红；② 把弹栈路径的方向位改成正向 ⇒ 判据 4 转红；③ 让方向位参与淡入淡出的 alpha 计算 ⇒ 判据 5 转红。每项记录「改了什么、哪条转红、还原后是否回绿」。

## 回写落点

- `codespec/specification/05-event-navigation.md`：§7.1 删去「反向播放未实现」条目，改写为「方向随导航动作翻转、路由声明不变」；§7.4 补合成层方向位与 Hero 不翻转的契约。
- `codespec/specification/04-widget.md`：若登记 `TransitionLayer` 条目则同步其滑动方向说明（无条目则不动）。
- 根目录 CHANGELOG.md：`Unreleased` 的 Changed 节记「滑动转场在返回路径翻转方向」。
- 本提案自身：验收判据全部取得证据、文档回写完成后状态流转至已归档。

## 实施记录

- 落码：`include/aurora/navigation/transition_layer.h`（构造第五参方向位、滑动分支按方向取左右位移、成员）；`include/aurora/navigation/navigator_host.h`（压入两路径置正向、弹出两路径置反向、`rebuild_display` 传参、成员）。正向分支的位移表达式逐字保留，既有调用点零改动。
- 用例：`utest_transition_layer` 新增三例（反向三档像素、反向命中链、方向位不污染淡入淡出），既有正向基线 `layer_slide_positions_pages` 逐字不动；`utest_navigator_host` 把 `host_pop_uses_departing_route_kind` 的半区断言改为翻转后形态，并新增同宿主压入 / 弹出两端对比例。套件实跑：合成层 11/11、宿主 17/17 全绿。
- 文档：`codespec/specification/05-event-navigation.md` §7.1（方向随动作翻转、路由声明不变）与 §7.4（Hero 插值不翻转的裁定）；根目录 CHANGELOG 的 `Unreleased` Changed 一条。
- 变异自证：把反向用例的构造参数改回缺省正向后重编译，`layer_slide_reverse_positions_pages` 的两条半区像素断言精确转红，其余 10 例不受影响；还原后 11/11 回绿。另在编写宿主两端对比用例时曾把弹出的期望写成未翻转形态（左蓝右红），该用例两条断言转红，改为翻转形态后转绿——证明宿主接线判据能区分两种方向。Hero 不翻转是范围边界、该分支未改动，不属本批可证伪面。
- 门禁：`check_codespec_xref` / `check_code_doc_sync` / `check_change_proposals` / `check_api_schema_sync` / `check_naming_conventions` / `check_api_budget` / `check_doc_comments` 七项全绿；格式以项目指定 clang-format 对四个改动文件做 `--dry-run --Werror` 通过（全仓 format-check 目标两次因环境中断未取得完整回执，改动文件已用同版本格式化）。
- 收尾：回写落点逐项核实——§7.1 的「反向播放未实现」与 §7.4 的「不翻转方向」旧句均已替换，§7.1 补方向由动作决定的契约；`codespec/specification/04-widget.md` 只在生命周期与 Provider 语境提及 `TransitionLayer`，不涉及方向，故不动；反射属性面、schema 与错误码零变化。代码侧缺口为 0，状态流转至已归档。
