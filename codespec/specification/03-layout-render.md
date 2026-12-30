# 布局与渲染（layout / render / image / media）

> 覆盖 `include/aurora/layout/`、`render/`、`image/`、`media/`（`render/` 顶层 16 个头，另有 `render/detail/` 下 4 个头——`gamma_lut.h`、`gpu_layer.h`、`paint_timing.h`、`painter_simd.h`——与 `render/rhi/` 下 5 个头——`rhi_backend.h`、`software_rhi.h`、`gpu_gl_rhi.h`、`rhi_frame_sink.h`、`wgpu_rhi.h`——合计 25）。
> 布局协议以 `src/aurora/layout/flex_layouter.cpp` 的 `FlexLayouter::layout` 与 `include/aurora/widget/grid.h` 的 `Grid::on_layout` **实现为准**。
> 基础类型 `Point` / `Size` / `Rect` / `EdgeInsets` / `Length` / `Constraints` 定义见 [`01-core.md`](01-core.md#2-几何与尺寸意图) §2，本文只写其布局语义。

---

## 1 模块范围

| 关注点 | 头文件 |
|:---|:---|
| 布局求解 | `layout/`（`FlexLayouter`、`Grid` 等） |
| 软件栅格绘制 | `render/painter.h`、`render/font_engine.h`、`render/display_list.h` |
| 离屏与快照 | `render/offscreen.h`、`window/surface.h`（`HeadlessSurface`；实现落位 `src/aurora/window/headless_surface.cpp`，`Surface` 默认 `wait_events` / `save_snapshot` 落位 `src/aurora/window/surface_defaults.cpp`，公共头零 `<thread>` / `render/png.h` 依赖） |
| 增量渲染与缓存 | `render/dirty_region.h`、`render/snapshot_diff.h`、`render/image_cache.h`（职责见 §8.4） |
| 显示列表 | `render/display_list.h`（唯一绘制指令源，见 §8.6） |
| RHI 后端抽象 | `render/rhi/rhi_backend.h`、`render/rhi/software_rhi.h`、`render/rhi/gpu_gl_rhi.h`、`render/rhi/rhi_frame_sink.h`（回放目标，见 §8.6 / §8.7） |
| 图像编解码 | `image/image_codec.h` |
| 媒体播放 | `media/`（`video_player.h`、`video_controls.h`、`video_source.h`、`image_sequence_source.h`） |

---

## 2 布局协议

### 2.1 范围与不变量

协议覆盖 **Flex 与 Grid** 两类布局的确定性几何求解；`Stack` 等绝对与叠放布局不在本协议的心算范围内。

**约束传递不变量**：父约束逐轴满足 `min ≤ max`；子节点返回的尺寸必须落在 `[min, max]` 内。布局与控件测量判断单轴是否有界时，一律用 `Size::has_finite_width()` / `Size::has_finite_height()` 判对应轴，禁止拿两轴 `is_finite()` 做单轴回退——一轴有限（如宽 800）、另一轴无界或 NaN 时，有限轴必须原样保留，只对无界轴套用回退值。

`padding` / `margin` 由 `Modifier` 层在测量前后施加，**不在本协议约束传递的求解范围内**；容器主轴尺寸 = Σ子尺寸 + gap，**无隐式边距合并**。

### 2.2 Length 四态的约束求解

| `LengthKind` | 语义 | 约束求解 |
|:---|:---|:---|
| `WrapContent` | 内容自适应 | 传给子项的 `max` = 父剩余空间，子项按内容返回尺寸 |
| `Expand` | 撑满父级 | `min = max = parentSize` |
| `Fixed` | 固定像素 | `min = max = Length::value` |
| `Fraction` | 父级比例 | `min = max = parent × Length::value`，`value ∈ [0,1]` |

四态是**四个无参枚举值**，尺寸数值存放在 `Length::value` 字段中（[`01-core.md`](01-core.md#22-length尺寸意图) §2.2）。

### 2.3 两阶段布局协议

所有容器布局遵循 **measure → place** 两阶段。

**阶段一 Measure**：对每个子节点施加约束 `cc`，子节点返回 `Size ∈ cc`。父约束到子约束的传递逐轴进行（下以主轴为例；交叉轴同理，但 `cc.min.cross` 取父 `min_cross` 而非强制归零）：

```text
cc.min.main  = 0                          // 主轴 min 归零（内容自适应起点）
cc.min.cross = parent.min.cross
cc.max.main  = parent.max.main - used     // 父剩余主轴空间
cc.max.cross = parent.max.cross
cc.loose.main = true                      // 非加权子项：主轴上限是「按需剩余空间」
cc.loose.cross = parent.loose.cross       // 交叉轴继承父级供给性质
```

`Constraints::loose_width` / `loose_height` 标注各轴上限的**供给性质**（对标 Flutter `RenderFlex` 的 `asFlexChild`）：`true` = 只是剩余可用空间的上限，父级并不承诺这块空间，故「占满该轴」的填充类修饰（`Align` 展开）必须跳过它——否则一个居中请求就会吞掉同轴兄弟的空间；`false` = 父级既定槽位，可安全展开。`flex` 权重子项的主轴上限是按权重分配到的既定槽位，两轴均不标 loose。纯几何填充（`fill_max_*`）仍按 `max` 取值，不受该标记影响。嵌套容器沿**同一绝对轴**向下传递该标记。

**阶段二 Place**：根据测量结果和对齐参数计算每个子节点的 `Rect{origin, size}` 并写入 `bounds`。容器自身尺寸 = `constrain(内容总尺寸)`，子节点位置 = 前导间距 + 累计偏移。

---

## 3 Flex 分配算法（FlexLayouter）

### 3.1 参数

```cpp
struct Flex {
    FlexDirection direction;         // Row | Column | RowReverse | ColumnReverse
    MainAxisAlignment main_axis;     // Start | Center | End | SpaceBetween | SpaceAround | SpaceEvenly
    CrossAxisAlignment cross_axis;   // Start（默认）| Center | End | Stretch | Baseline
    float gap;                       // 相邻子项间距（像素），默认 0；负值静默钳为 0
    MainAxisSize main_axis_size;     // Min（默认）| Max
    bool rtl = false;                // 书写方向镜像（RTL）；由 Row/Column 按 Directionality 注入，见 §3.7
};
```

> 默认值差异：`cross_axis` 默认 `Start`（Flutter `CrossAxisAlignment` 默认 `Center`）。这是刻意 divergence，头文件已明示默认值。

### 3.2 符号定义

| 符号 | 含义 |
|:---|:---|
| `P_main` | 父约束主轴最大值 |
| `P_min_main` | 父约束主轴最小值 |
| `P_cross` | 父约束交叉轴最大值 |
| `P_min_cross` | 父约束交叉轴最小值 |
| `n` | 子项数量 |
| `flex_i` | 第 `i` 子项的 flex 权重（`≥ 0`） |
| `gap` | 相邻子项间距 |
| `total_gap` | `(n > 1) ? (n-1) × gap : 0` |
| `Σ_flex` | 所有 `flex_i > 0` 子项的权重之和 |

### 3.3 阶段一 A：测量非 flex 子项

对每个 `!(flex_i > 0 && P_main < ∞)` 的子项（`flex_i == 0`，或主轴无限时的全部子项——权重分配需有限主轴）：

```text
cc.main.min  = 0
cc.main.max  = max(0, P_main - used_main)
cc.cross.min = P_min_cross
cc.cross.max = P_cross
size_i = measure(cc)
used_main += size_i.main
max_cross = max(max_cross, size_i.cross)
```

### 3.4 阶段一 B：flex 子项分配

仅当 `P_main < ∞` 且 `Σ_flex > 0` 时执行：

```text
free    = max(0, P_main - used_main - total_gap)
alloc_i = free × flex_i / Σ_flex

cc.main.min  = alloc_i
cc.main.max  = alloc_i
cc.cross.min = P_min_cross
cc.cross.max = P_cross
size_i = measure(cc)
used_main += size_i.main   // 取实测尺寸：内容溢出槽位时（回压 max 不做）以实现为准
max_cross = max(max_cross, size_i.cross)
```

`alloc_i` 是 flex 子项的**既定槽位**：主轴 `min == max == alloc_i`（与 Flutter `RenderFlex` 对 flex 子项施加的 tight 主轴约束同构），子项在该轴上就是占满槽位，不允许缩回内容尺寸。只钉 `max` 会让「按内容测量、不读 `min` 的叶子」（比如 `Text`）返回更小的值，而定位 pass 用的是返回尺寸——槽位空出的宽度不会被后继兄弟占用，兄弟 `rect` 全部前移：`Row{定宽侧栏, expand 条目区, 定宽详情}` 里条目区只占内容宽、详情被挤到侧栏右边并与之重叠（运行表现是「详情面板整块不出现」）；纵向同构的表现是 `expand` 内容区不撑满、底部栏停在内容末尾。

这条 tight 约束的落地需要两侧配合：`FlexLayouter` 下发 `min == max == alloc_i`；`Widget::layout` 对**未声明显式尺寸的轴**（`LengthKind::WrapContent`）把自己 `on_layout` 的返回尺寸抬到修饰链内侧约束的 `min` 地板（回压 `max` 不做——内容大于约束是既有的溢出语义，`OverflowStrategy::Scroll` / `Clip` 依赖它拿到真实内容尺寸）。显式盒（`Modifier::size` / `Length::fixed` 等）已经在修饰链内侧写好 `min == max`，显式值仍优先。

`Spacer` 即按本阶段分配：它把 `expand` 语义落成自身修饰链上的 `Modifier::expand(1.0)` 权重（权重不进 props 序列化，故由构造与 `deserialize_props` 同步维护），因此分配量是**扣除全部兄弟（含其后的）基准尺寸**后的剩余空间——`Top / Spacer / Bottom` 三段不会把末位子项挤出容器。父级主轴无限（如 `Scroll` 的内容轴）时本阶段不执行，`Spacer` 取 0。

### 3.4.1 容器轴向归属

`Flex::direction` 不在 `Column` / `Row` 的属性面里：轴向由控件类型固定（`Column` 恒纵向、`Row` 恒横向），既不序列化也不进自描述。属性对象只剩 `main_axis_alignment` / `cross_axis_alignment` / `main_axis_size` / `gap` 四行，`Flex` 由容器在布局期按读件现组（轴向按自身类型落 `Column` / `Row`）；**反向排布是控件级开关** `set_reverse(bool = true)` / `reverse()`，同样不进属性表、不序列化，落 `ColumnReverse` / `RowReverse`。反向排布的通用语义见 §3.7。

### 3.5 容器尺寸

```text
used_main += total_gap

if main_axis_size == Max && P_main < ∞:
    container_main = P_main
else:
    container_main = clamp(used_main, P_min_main, P_main)

free_space     = max(0, container_main - used_main)
container_cross = clamp(max_cross, P_min_cross, P_cross)
```

**`MainAxisSize` 语义**：默认 `Min` 取内容尺寸，对齐仅在父约束强制更大时产生可见自由空间；`Max` 撑满父级可用主轴空间；无限主轴约束（`P_main = ∞`）下 `Max` 退化为内容尺寸。

### 3.6 主轴对齐

| `MainAxisAlignment` | `leading` | `between` |
|:---|:---|:---|
| `Start` | `0` | `0` |
| `Center` | `free_space / 2` | `0` |
| `End` | `free_space` | `0` |
| `SpaceBetween` | `0` | `free_space / (n - 1)`（`n > 1`） |
| `SpaceAround` | `free_space / n / 2` | `free_space / n` |
| `SpaceEvenly` | `free_space / (n + 1)` | `free_space / (n + 1)` |

### 3.7 阶段二：定位

```text
pos = leading
for i in 0..n:
    if i > 0: pos += gap
    origin.main  = pos
    origin.cross = 按 cross_axis 计算（§3.8）
    pos += size_i.main + between
```

反向布局（`RowReverse` / `ColumnReverse`）对每个子项沿主轴镜像：

```text
origin.main = container_main - (origin.main + size.main)
```

反向一律使用 `FlexDirection` 的 `Reverse` 取值表达。注意 RTL 镜像（`Flex::rtl`，见 §3.1）是**另一套并存机制**：它由 Row/Column 按 `Directionality` 注入，在定位完成后对最终 rect 做整体水平镜像，不依赖 `Reverse` 取值，与 `Reverse` 可叠加生效（详见 `FlexLayouter::layout`）。

### 3.8 交叉轴对齐

| `CrossAxisAlignment` | `cross_pos` | `cross_size` |
|:---|:---|:---|
| `Start` | `0` | `size_i.cross` |
| `Center` | `(container_cross - size_i.cross) / 2` | `size_i.cross` |
| `End` | `container_cross - size_i.cross` | `size_i.cross` |
| `Stretch` | `0` | `container_cross`（强制拉伸填满） |
| `Baseline` | `max_above - b_i` | `size_i.cross`（不拉伸） |

> 注：上述 `cross_pos` 计算后还经 `std::max(cross_pos, 0.0F)` 下界钳制，结果为负时取 0（见 `FlexLayouter::cross_axis_align_pass`）。

> **`Center` / `End` 的可达性（实测结论）**：§2.3 的约束传递把 `cc.min.cross = parent.min.cross`，故**显式定尺寸容器**（如 `Modifier::size(280, 80)` 的 `Row`）内的子项交叉轴尺寸被父 min 撑到 `container_cross`，此时 `cross_pos = (container_cross - size_i.cross) / 2 = 0`——公式仍成立，但 `Center` / `End` 与 `Start` 的**视觉结果相同**（内容在自身拉伸盒内按默认基线绘制）。要让交叉轴居中真正可见，须给子项自身显式交叉轴尺寸（`Modifier::size` / `height`）或改用 `Baseline`。该行为是设计使然，不是派发缺陷。

**`Stretch` 语义**：子项交叉轴尺寸被强制设为 `container_cross`，无论其内容尺寸。若 `container_cross` 由 `P_min_cross` 撑大（如父 `min.width = 80`），子项也被拉伸到该值；子项同时受自身 `width` / `height` 等显式约束夹取。

**`Baseline` 语义**（仅水平主轴 / `Row` 有意义）：各子项按**首行文本基线**共线——图标与不同字号文字同行、按钮与说明文字混排时，视觉下沿不再参差。

- `b_i` 是子项「布局盒顶 → 首行基线」的距离：`Widget::baseline_distance(ctx)` 给出**内容盒**内距离（含控件自身内边距与垂直居中偏移），容器再补入 `Modifier::transform(size).translation.y`（`Modifier::padding` / Align 造成的内容盒位移）。
- **无基线子项**（钩子返回 `nullopt`，如图标）按 CSS 规则以**自身交叉轴底边**为合成基线参与，不报错、不崩溃；基线一律夹取到 `[0, size_i.cross]`。
- 容器交叉轴 = `max(b_i) + max(size_i.cross - b_i)`（记作 `max_above` / `max_below`），再夹入父约束；**全部子项无基线**时退化为 `End` 语义。
- 纵向主轴（`Column`）的交叉轴是水平的，基线无意义 ⇒ 按 `Start` 处理，并发出一次降级诊断（`Diagnostics::degraded`，每控件实例一次，不逐帧刷屏）。
- 该取值经属性 `cross_axis_alignment` 以成员名往返；反序列化走 `PropCodec<CrossAxisAlignment>::validate`，未知或旧小写取值拒写并上报 `Diagnostics::degraded`，控件保持回落点 `Start` 而非把非法值写入。
- 钩子返回值**不做整像素 snap**：容器按 `max_above - b_i` 定位后，绘制侧 `pen_y = floor(top + ascent + 0.5)` 中的 ascent 与之相消，各子项实绘基线像素一致。

---

## 4 Grid 布局算法

### 4.1 参数

```text
columns: int   = 1     // columns_row()，常量档，下界 1
gap:     float = 4.0   // gap_row()，常量档，下界 0（px）
```

两枚参数即 `widget/grid.h` 里 `GridProps` 权威表的两行（属性单一声明形态，见 [`04-widget.md` §2.5](04-widget.md#25-双模-api-与-props-约定)）；布局入口按 `max(1, columns)` 保底，负间距由反序列化通道按描述不变量拒写。

### 4.2 算法

设 `cols = max(1, columns)`，`n = children.size()`，`rows = ceil(n / cols)`。

**列宽计算**：

```text
if P_main < ∞（宽度受限）:
    cell_w = max(0, (P_max.width - gap × (cols - 1)) / cols)   // 所有列等宽
else:
    列宽由内容决定（取该列最宽子项）
```

**测量**：对每个子项施加约束 `cc.max = (cell_w, +∞)` 或 `(+∞, +∞)`。

**行列尺寸**：

```text
col_w[c] = max(sizes[i].width)  for i % cols == c
row_h[r] = max(sizes[i].height) for i / cols == r
```

**容器尺寸**：

```text
total_w = Σ col_w[c] + gap × (cols - 1)
total_h = Σ row_h[r] + gap × (rows - 1)
return constrain(Size{total_w, total_h})
```

**定位**（行优先）：

```text
x = 0
for col in 0..cols:
    y = 0
    for row in 0..rows:
        idx = row × cols + col
        if idx < n:
            bounds[idx] = Rect{Point(x, y), sizes[idx]}
        y += row_h[row] + gap
    x += col_w[col] + gap
```

---

## 5 布局缓存与溢出策略

### 5.1 缓存一致性不变量

- **缓存键**：`Constraints` 逐字段相等（`min.w, min.h, max.w, max.h`，含供给标记 `loose_width, loose_height`）。
- **不变量**：若约束未变（`Constraints::operator==` 为真），布局结果不重算。
- **意义**：避免无效 re-layout，保证帧循环复杂度与脏节点数成正比。
- **失效范围是两条口径，不是一个**：`needs_layout_`（脏子树定位）只置到第一个重排边界为止；**布局缓存失效必须一路到根**（`Widget::invalidate_layout_ancestors`）。原因在整树重排分支：它只调根侧 `layout`、下探完全依赖「缓存有效 ⇒ 该子树无脏」的短路，若边界自身标脏时把祖先缓存留在旧值，这次重排就在中间某个 boundary 处被截断——本控件 `on_layout` 整帧不执行，同一帧已登记的 `dirty_boundaries_` 又被 `Window::run_layout` 收尾清空，请求彻底丢失（症状：数据已变、界面等下一次无关交互才刷新）。广度只到祖先链、不触后代：祖先重跑自己的 `on_layout`，兄弟分支仍靠缓存短路。

> 布局父链必须闭合：凡在 `on_layout` 中把子节点登记为布局父（`set_layout_parent`）的容器，必须完整登记全部子节点，否则脏标记无法上溯，缓存永不失效。

> **闭合的另一半：父链不得被静默抹断。** 上溯（`mark_needs_layout_impl` → `request_frame` → 根侧 `on_subtree_dirty`）与布局 / Display List 缓存向上失效都沿 `layout_parent_` 单链进行，链上任一环失效都是**静默**的：无日志、无断言（`StrictMode` 在本仓多数构建档关闭），症状是「改了状态屏幕不动」。两条前提必须同时成立：
> - **登记**（本节）：父容器的 `layout()` 入口为全部子节点登记父链。父链由构造保证（`Widget::layout` 的嵌套栈自动登记），历史上 `NavigatorHost` 漏登记过一次。
> - **不抹断**（见 [`04-widget.md` §2.3](04-widget.md#23-生命周期与虚拟回调)「布局父链的生命周期契约」）：`Node::~Node` **不**清 `layout_parent_`——它是可共享句柄，拷贝 / 临时 / `std::move` 后旧对象析构时控件仍在世、仍挂在那一只父下面，无条件清即断链。真摘除与父先亡一律由**父侧**清零（`detach_child_layout_parent` / `detach_all_children_layout_parent`），并在清「子节点活在容器之外」的父指针时发 `AURORA_LOG_WARN`，使**真断链**对消费方可见；而「子节点随容器正常销毁」这一档静默处理、不发 WARN（否则正常树销毁逐子刷屏，真断链会被噪声淹没——分档判别见 [`04-widget.md` §2.3](04-widget.md#23-生命周期与虚拟回调)）。
>
> 断链属**编程错误**而非受支持形态：它与「忘记标脏」症状相同（都表现为改了状态屏幕不动），故必须靠上述 WARN 把两者区分开，否则无从排查。

**缓存失效只有向上一个通道，环境注入换值须由注入点显式发起向下清零。** 上述不变量的直接推论是：脏标记与缓存失效都沿 `layout_parent_` 上溯，**不存在**从祖先向子树的失效传播。这对普通状态变更是对的——读环境值的控件在自身 `on_layout` 里取值，父链重排即逐节点重算；但环境**注入点**（`Environment` 的构建方，如 `LocaleProvider` / `Window` 的根注入）本身通常不渲染任何文本，它换值时若后代全部命中「约束未变且未脏」的短路，新值就永远进不了子树的解析。故口径为：

- **注入方负责向下清零**：`Widget::invalidate_subtree_caches()` 递归清本控件及全部后代的布局缓存与 Display List 缓存，是这条通道的唯一公共入口。
- **换值那一帧跑一次**：代价 `O(子树)`，只在值真变的那一帧发生（信号驱动，非每帧），下一帧起缓存按新值重新物化。
- **消费方无需感知**：控件照旧在 `on_layout` / `on_paint` 就地读 `BuildContext::environment<T>()`，不要求关闭 `can_cache_layout()`——后者是「同一控件每帧重算」的另一种口径，代价常驻，不该用于换档这类低频事件。

> i18n 的具体落地（locale 换档 → 文案重解析）见 [`07-environment-modifier.md` §6.5](07-environment-modifier.md#65-locale-的帧级注入)；信号驱动的触发点见 `include/aurora/widget/provider.h` 的 `on_signal_dirty()` 覆写与 `include/aurora/window/window.h` 的 `set_locale` 待处理标记。

### 5.2 溢出策略

| `OverflowStrategy` | 语义 |
|:---|:---|
| `Visible` | 子内容溢出容器边界仍可见（默认） |
| `Hidden` | 溢出部分裁剪（不绘制），不参与命中测试 |
| `Clip` | 同 `Hidden`，但保留命中测试事件穿透 |
| `Scroll` | 溢出部分可滚动：认领滚轮的容器以 `scroll_content_height()` 为内容高，按「内容高 − 视口高」夹取偏移并平移绘制内容，两端夹止，未吸收余量经 `ScrollEvent::remaining_y` 上冒；内容不高出容器时不产生位移（视觉等同 `Hidden`）。轻量滚动不建离屏缓冲，重内容请用 `Scroll` 组件 |

溢出策略**不影响布局尺寸计算**：容器尺寸始终由约束决定，溢出策略仅影响渲染裁剪与事件处理。

### 5.3 浮层相对锚点与离屏放置

`Popup::open_anchored(anchor, edge, offset)` 在调用时刻取锚点控件 `window_bounds()` 的**值快照**求全局起点（未布局时 `window_bounds()` 为 `nullopt`，退化为零盒且不翻不夹），不持有锚点指针，故锚点随后销毁也不会悬垂；`window_bounds()` 另有 `has_measured_` 区分「从未布局」。放置边界取 `BuildContext` 注入的 `MediaQuery` 视口：布局期按优先方向放，越界则上下翻转并夹取到视口内；无 `MediaQuery` 注入时退化为不翻不夹。锚点关系只影响本次打开时的坐标求值，不逐帧跟随，避免「打开时算全局坐标」与「布局期翻转」互相覆盖；序列化只写 `anchor_x` / `anchor_y`，锚点关系不入 JSON。`open_at` / `open_anchored` 统一经 `resolve_focus_manager(*this)` 取宿主管理器并压入焦点作用域，`push_scope` 自动把焦点移入子树内首个可聚焦控件；方向键迁移复用既有 `FocusDirection` / `move_focus`，不新增派发主链。

---

## 6 心算流程与示例

### 6.1 心算流程

给定父约束 + Flex/Grid 参数 + 子项列表：

1. 确定方向：Row → 主轴水平，Column → 主轴垂直。
2. 测量非 flex 子项（主轴无限时包含 flex 子项）：在剩余空间约束下获取内容尺寸。
3. 计算 flex 剩余：`free = P_main - used - total_gap`。
4. 分配 flex：`alloc_i = free × flex_i / Σ_flex`。
5. 容器主轴：`Min → clamp(used, P_min, P_max)`；`Max → P_main`。
6. 自由空间：`free_space = container_main - used`。
7. 主轴对齐：查 §3.6 得 `leading` / `between`。
8. 交叉轴：查 §3.8 得 `cross_pos` / `cross_size`（注意 `Stretch`）。
9. 定位：`pos = leading`，逐子项累加 `size + gap + between`。
10. 反向：若 Reverse，镜像主轴位置。

### 6.2 示例

| # | 条件 | 输出 |
|:---|:---|:---|
| 1 | 父 `max=100×100`，`Row/Start/Start`，A/B/C 均 `20×10`，`flex=0` | 容器 `60×10`；A.x=0, B.x=20, C.x=40 |
| 2 | 父 `max=100×100`，`Row/Start/Start`，A/B 均 `flex=1`、内容 `0×10` | `free=100`，`alloc=50` 各；容器 `100×10`；A.x=0, B.x=50 |
| 3 | 父 `max=100×100`，A `flex=0` 内容 `20×10`，B/C `flex=1` | `free=80`，`alloc=40` 各；容器 `100×10`；A.x=0, B.x=20, C.x=60 |
| 4 | 父 `min=100×0`/`max=100×100`，`Row/Center/Start`，A/B `20×10` | `container=100`，`free_space=60`，`leading=30`；A.x=30, B.x=50 |
| 5 | 父 `min=100×0`/`max=100×100`，`Row/SpaceBetween`，A/B/C `20×10` | `between=20`；A.x=0, B.x=40, C.x=80 |
| 6 | 父 `min=80×0`/`max=80×200`，`Column/Start/Stretch`，A/B `20×30` | `container_cross=80`，Stretch 拉伸；容器 `80×60`；A=`Rect{(0,0),80×30}`，B=`Rect{(0,30),80×30}` |
| 7 | 父 `max=100×100`，`Row/Start/Start`，`gap=10`，A `flex=0` `20×10`，B/C `flex=1` | `total_gap=20`，`free=60`，`alloc=30` 各；容器 `100×10`；A.x=0, B.x=30, C.x=70 |
| 8 | 父 `max=100×200`，`Grid{columns=2, gap=4}`，4 个子项各 `30×20` | `cell_w=48`，`col_w=[30,30]`，`row_h=[20,20]`；容器 `64×44`；child[0]=`(0,0)`，child[1]=`(34,0)`，child[2]=`(0,24)`，child[3]=`(34,24)` |

---

## 7 布局引擎 API

### 7.1 入口

- `Constraints`：父对子的尺寸约束；子必须 `constrain()` 回落到约束内。
- `Length`：强类型尺寸。`Length::fixed(px)` / `wrap()` / `expand()` / `ratio(f)`，等价工厂 `au::px(v)` / `au::percent(f)` / `au::fill()` / `au::auto_length()`。
- `EdgeInsets`：边距与内边距。
- `Alignment`：`TopLeft` `TopCenter` `TopRight` `CenterLeft` `Center` `CenterRight` `BottomLeft` `BottomCenter` `BottomRight`（`widget/alignment.h`）。
- `Flex` / `FlexLayouter`：两遍求解（先宽后高），方向与对齐语义见 §3。
- `LayoutEngine` / `LayoutBox`（`layout/layout_engine.h`、`layout/layout_box.h`）：静态布局入口，三入口均同时接受 `Node&` 与 `Widget&` 两种根形态（统一入口形态、不破坏既有调用点）。`LayoutEngine::layout(root, const Constraints&, const BuildContext& = {})` 驱动 `Widget::layout` 两阶段布局，结果写入各 widget 的 `bounds` / `size`；`LayoutEngine::layout_to_box(root, const Constraints&, ...)` 布局后一次性产出 `LayoutBox` 树（每盒含 `rect` + `children`；`Node` 根的 `rect` 取 `bounds()`，`Widget` 根的 `rect` 原点固定 `(0,0)`、尺寸取布局后的 `size()`；`constraints` 字段预留，当前不入盒），供命中测试、调试快照与无头渲染复用；`LayoutEngine::build_box(root)` 仅从已布局的树收集几何，不施加约束（`Widget` 根同口径取原点 `(0,0)` + 当前 `size()`）。`FlexLayouter::layout`、`layout_to_box`、`build_box` 返回值均为 `[[nodiscard]]`。

```cpp
au::Text a{ au::TextProps().set_content("A") };
au::Text b{ au::TextProps().set_content("B") };
b.width(au::px(120)); // 宽度意图走 Widget::width(Length)，返回 Widget&（引用，供原地链式），不可 std::move 其结果塞进 Node
auto row = au::Row({ au::Node{ std::move(a) }, au::Node{ std::move(b) } },
                   au::RowProps().set_gap(8.0F));  // 子节点是构造首参，属性走链式写件
row.modifier = au::Modifier{}.padding(8);
```

布局是 `layout(tree, viewport) -> boxes` 的纯函数：父宽 = Σ子宽 + 间距（无隐式边距合并）；百分比参照父 **content** 宽度；窗口 resize 仅重算布局、不改变语义。

### 7.2 Column / Row 的对齐 API

`Column` / `Row` 的四行属性（`main_axis_alignment` / `cross_axis_alignment` / `main_axis_size` / `gap`）承载 `Flex` 的全部可配置面，布局期由容器现组本地 `Flex` 交给 `FlexLayouter`；控件面保留链式 setter（返回控件引用）：

```cpp
au::Column{}
    .set_main_axis_alignment(au::MainAxisAlignment::Center)     // 主轴居中
    .set_cross_axis_alignment(au::CrossAxisAlignment::Stretch)  // 交叉轴拉伸填满
    .set_main_axis_size(au::MainAxisSize::Max)                  // 撑满父级主轴 → 对齐可见
    .set_gap(8.0F);
```

四行均为**属性表内的固有属性**，随 `Column` / `Row` 序列化（键 `main_axis_alignment` / `cross_axis_alignment` / `main_axis_size` / `gap`），可经 `to_json` / `from_json` / `diff` / `apply_patch` 往返；反向排布 `set_reverse` 是控件级开关、不序列化（§3.4.1）。

### 7.3 共享枚举

跨控件共享枚举统一定义于 `core/enums.h`（及其定义头），在定义处经 `AURORA_ENUM_STRINGIFY` / `AURORA_ENUM_STRINGIFY_FLAGS` 登记 `EnumTraits`；控件序列化统一使用成员名 `aurora::to_string` / `from_string` 与 `PropCodec<E>` 投影，不再经 `props_io.h` 的逐枚举 `*_to_json` / `json_to_*` 函数。工具链 `known_enums`（`tools/include/known_enums.h`，52 个策展键）与 `known_enum_cpp_names()` 全部由 `EnumTraits` 派生，供 `aurora_api.json`、LSP 与代码生成工具消费。

| 枚举 | 取值 | 用途 |
|:---|:---|:---|
| `TextAlign` | `Left` `Right` `Center` `Start` `End` `Justify` | `Text` / `RichText` 文本对齐。`Justify` 仅对多行文本的非末行按词均分铺满整行宽度；单行等同 `Left` |
| `TextOverflow` | `Clip` `Ellipsis` `Fade` | 超出 `max_lines` 时的处理。`Fade` 在 `Painter` 不支持时降级为 `Clip` |
| `FontWeight` | `Thin(100)` `ExtraLight(200)` `Light(300)` `Normal(400)` `Medium(500)` `SemiBold(600)` `Bold(700)` `ExtraBold(800)` `Black(900)` | 字重，数值即 Flutter 同名词重；`Font::weight`、`TextProps::set_font_weight`、`ButtonProps::set_font_weight` 与公共字体查询的 `weight` 参数一律使用本枚举（默认 `Normal`） |
| `FontStyle` | `Normal` `Italic` | 字形风格。`Italic` 经 FreeType `FT_Set_Transform` 仿斜（跨平台一致，见 §8.2） |
| `TextDecoration` | `None` `Underline` `Overline` `LineThrough`（可按位 `\|` 组合） | 文本装饰线 |
| `MainAxisSize` | 语义见 §3.1 / §3.5 | `Column` / `Row` 主轴尺寸策略 |
| `MainAxisAlignment` | 取值见 §3.1，公式见 §3.6 | `Column` / `Row` 主轴对齐 |
| `CrossAxisAlignment` | 取值见 §3.1，公式见 §3.8 | `Column` / `Row` 交叉轴对齐 |
| `FlexDirection` | `Row` `Column` `RowReverse` `ColumnReverse` | 仅 `Flex` / `FlexLayouter` 内部使用：轴向由 `Column` / `Row` 控件类型固定，反向由控件级 `set_reverse` 开关表达（§3.4.1），不序列化、不进 `known_enums` / `aurora_api.json` |
| `StackFit` | `Loose` `Expand` `Passthrough` | `Stack` 子项尺寸拟合 |
| `BoxFit` | `Fill` `Contain` `Cover` `FitWidth` `FitHeight` `None` `ScaleDown` | `ImageView` 图片缩放拟合 |

### 7.4 二层属性划分

控件可配置性由两层构成：

- **固有属性**（`XxxProps` 字段）描述控件自身身份，随控件序列化、可被 Inspector 枚举。
- **`Modifier`** 承载跨切面、可叠加、可响应式换源的通用装饰（padding / background / border / align / opacity / rotate / scale / transform / clickable）；链本身是只读句柄 `ReadOnlyState<Modifier>`，换源走 `Widget::set_modifier_source(...)`。

两者重叠的能力（如 `padding` / `corner_radius` / `background_color`）以**控件固有属性优先**；`Modifier` 同类项保留用于「给任意控件套一层」的跨切面场景。绘制时 `Modifier` 在外、固有属性在内。

---

## 8 渲染核心

### 8.1 Painter

`Painter`（`render/painter.h`）是**软件栅格**绘制内核，跨平台零依赖，不使用 GPU。

**帧缓冲与状态**

| 方法 | 说明 |
|:---|:---|
| `begin(width, height)` | 开始一帧：默认把整块物理缓冲重置为全零基底 |
| `width()` / `height()` / `data()` | 缓冲尺寸与像素数据 |
| `get_pixel(x, y)` | 读像素 |
| `set_alpha(double)` / `global_alpha()` | 全局透明度 |

**帧基底契约**：全零基底是默认语义，脏区重绘依赖它。后端在 `begin` 之后**立即**以不透明底色
（alpha = 255）铺满整块缓冲时，可经内部通道跳过这次整缓冲清零——被跳过的写入随后会被底色逐字节覆盖，
故不改变任何可见像素，也不引入「未覆盖区域保留上帧像素」的新语义。以下情况一律回落清零：缓冲尺寸变化、
首次分配、`set_scale` 变更后的首帧、显示列表录制态（此时底色只入命令流、不落像素），以及底色半透明
或未铺满整块缓冲。该通道不改变公共 API，也不对调用方暴露新参数。

**圆角裁剪下的填充**：`fill_rect` 遇到圆角裁剪（或全局透明度 < 1）时走慢路径，逐行先用 `rounded_full_x_range`
求出覆盖度恒为 1 的列区间，区间内整段混合、圆弧过渡列逐像素求 coverage。过渡列的迭代域先与「coverage > 0 的
支持区间」（同一函数的 `t = +0.5`，即 `d < 0.5` 的列，逐裁剪取交并外扩 1 像素）求交：区间外 coverage 乘积必为 0、
写入本就是空操作，故收缩后逐位不变；全覆写区间为空的退化行（圆弧顶 / 底行的长弦）按下文「退化行的弦中段」
口径整段混合，不再整行逐像素。边界取整用等价整数换算（向零截断后按
差值补一），不在每行热路径上走 `std::ceil` / `std::floor`。区间内若源色不透明
（`c.a == 255` 且全局透明度 1），混合退化为覆写——`linear_to_srgb(srgb_to_linear(v))` 对 8 位分量恒等，
故整段直接写入与逐像素 `set_pixel` 的 `a == 255` 分支逐字节相同；半透明源仍走 `blend_linear_region` 的
伽马混合，表达式不变。`fill_rounded_rect` 即 `push_clip_rounded` + `fill_rect` + `pop_clip` 的组合，同受此口径约束。

**圆角裁剪下的渐变**：`draw_linear_gradient` / `draw_radial_gradient` 的圆角裁剪感知路径与填充同构——逐行求
覆盖度恒为 1 的列区间（`rounded_full_x_range` 的 `t = -0.5`，硬边裁剪为 0），区间内批量写入，圆弧过渡列逐像素
`set_pixel`。过渡列的迭代域同样先与「coverage > 0 的支持区间」（同一函数的 `t = +0.5`，逐裁剪取交并外扩
1 像素）求交：`shrink_to_clips` 只把行迭代域收进裁剪矩形，而大半径圆角裁剪的每行全覆写界会再内缩上百列，
故该收缩对整屏渐变 + 胶囊 / 圆形裁剪（光晕、圆角卡片背景）收益最明显；区间外 coverage 乘积必为 0、写入本身
就是空操作，故逐位不变。行内 `t` 单调时的分段批量推进、`t` 的钳位与插值表达式均不受影响。内区逐像素写入前
的 alpha 量化在 `global_alpha == 1` 时走恒等（`quantize_global_alpha(a, 1.0) == a`），不再每像素调
`std::lround`；其余取值仍走同一唯一口径函数，写入字节不变。径向分段路径中 `t >= 1` 的钳位平台颜色恒为尾色
（`span.sample` 的早退），而 `t` 在该半边关于 x 单调，故平台只可能是整段到半边端点（右半）或从起点起的一段
前缀（左半）：前者直接写到行尾，后者按 `|x − cx| = sqrt(r² − py²)` 解析估计边界、再用同一谓词收敛，整段
常色写入；两者与逐像素 `sample` + `a == 255` 写出口径逐字节一致。

**扫描线内核自填整行**：两色标快路径与分段 run 都按「向量宽度整数倍」成组落笔，余数（0～宽度−1 个像素）不再交给调用方逐个标量补：每组只依赖本组首列 x，故可把尾段起点前移（宽度−余数）、以重叠整组重写同值（幂等），内核恒返回 n；不足一组时内核内部回落标量黄金。多色标径向每行有多个短 run，逐 run 的标量尾（每像素一次 sqrt、除法与三通道量化）曾是分段路径相对两色标快路径的主要残差，改为重叠整组后 1920×1080 的多色标径向 1.71 → 1.46 ms。调用方据返回计数继续标量补齐的分支必须保留守卫，但正常情况下其计数恒等于 n。

**字形批量混合的端点口径**：`blend_subpixel_span` 在源不透明（全局透明度 1 且源色 alpha 255）时，覆盖率字节
为 0 的像素跳过 RGB 写入（`linear_to_srgb ∘ srgb_to_linear` 对 8 位分量恒等，结果即目标像素本身），A 通道
按路径保持原口径——矩形裁剪路径零覆盖不写，圆角裁剪路径写 255；覆盖率三通道全 255 的像素直接覆写源色与
A = 255（满覆盖下线性光插值精确等于源色）。其余像素与源半透明时仍走完整 gamma-correct source-over，
表达式与取整口径不变。逐像素 `blend_subpixel` 不读源色 alpha（子像素文字的既有口径），故以上退化只以
源不透明为前提，基准比对用例也据此选用不透明源 + `set_alpha` 覆盖半透明权重。

**透明 / 半透明目标上的直 alpha 落墨**：`blend_subpixel` / `blend_subpixel_block`（含彩色位图入口 `blend_color_block`）、
`set_pixel`（快路径与圆角慢路径）、`fill_rect`（快路径半透明分支与圆角慢路径的全覆写 / 退化行弦段 / 圆弧过渡带）、
`fill_opaque_span` 的半透明回退（`draw_line` / `stroke_polyline` / `fill_sector` / `stroke_arc` 核心段）与
`composite_pixels`（含一般仿射内联分支）在目标像素 A < 255 时按直 alpha 语义落墨：

- **dst A == 0**（`begin` 清零基底 / `clear_rect` 后的未绘制区，典型为 Scroll 滑动窗口等离屏缓冲）：写直 alpha
  结果——RGB 写源色原值、A 写量化 alpha 或 `round_half_up(255 × 覆盖度)`（Gray 取单通道覆盖度；LCD 三通道
  覆盖度无法以单一 alpha 表达，取三通道均值）。
- **dst A ∈ (0,255)**（缓冲里已有半透明内容：先落过半透明填充、阴影或前批字形）：按 straight-over 合成——
  `A_out = cov + da·(1−cov)`、`RGB_out = (src·cov + dst·da·(1−cov)) / A_out`（线性光，`da` 为目标既有不透明度）。
  缓冲再经 `composite_pixels` 以 straight-over 贴底时，与「分层逐层合成」同式同值；按「不透明底混合 + 写
  A=255」的旧口径会把既有半透明层拍成不透明并引入黑底误差。字形（LCD）的 A_out 取三通道覆盖度均值口径、
  RGB 分子仍按各通道覆盖度计——底层贡献逐通道精确，仅背景权重用均值近似；单 alpha 源（`set_pixel` / 填充 /
  composite）公式精确。整段填充按目标 alpha 分档：255 段沿用调用点原混合内核（`blend_srgb_over_region` /
  `blend_linear_region`，位级不变），0 段整段直写，过渡段逐像素 straight-over。
- **dst A == 255**（主画布 `begin_frame` 恒铺不透明底色）：维持既有混合与 A = 255 口径，像素逐位不变。

零覆盖像素与全透明源（`c.a == 0` 或量化 / 覆盖度加权后为 0）一律整像素不落墨——不得写 A=255 把清零黑底
盖成不透明，也不得写 RGB 非零而 A=0（A==0 ⇔ RGB==0 不变量）。缘由：离屏缓冲经 `composite_pixels` 以
straight-over 贴底，透明 / 半透明像素若按「不透明底混合 + A=255」落墨，字形边缘会与黑底相乘变暗并落成
不透明（滚入视口的文字带断续黑描边），半透明填充则被拍成不透明色块；直 alpha 写入后合成期得到
`bg·(1−a) + c·a`（线性光），与不透明底上的字形混合同式，多层内容保持分层可合成性。逐位判据：
`utest_painter` 的 `blend_subpixel_on_transparent_target_writes_straight_alpha` /
`blend_color_block_on_transparent_target_writes_straight_alpha` / `composite_glyph_buffer_matches_direct_draw` /
`set_pixel_translucent_targets_follow_straight_alpha` / `fill_rect_translucent_targets_follow_straight_alpha` /
`glyph_blends_on_translucent_buffer_follow_straight_over` /
`blend_color_block_on_translucent_buffer_follows_straight_over` /
`composite_translucent_layers_follow_straight_over` 与 `utest_scroll.scroll_buffer_glyph_blends_match_direct_render`。

**字形位图整块混合**：文本发射端把每个字形的 A8 / 3×A8 覆盖率位图一次交给 `blend_subpixel_block`（`blend_subpixel_span`
是它 `h == 1` 的特例，两者共用同一实现），块入口只做一次入口检查、行取舍（画布边界与矩形裁剪的 y 区间）、
x 交集与源色线性光查表，逐行只跑像素循环；行取舍与逐行提前返回等价，裁剪取整口径（下界 `ceil`、上界 `floor`）
与逐像素回退一致。之所以整块而非逐行：字形位图通常只有十几行、每行不足十字，逐行入口的固定开销会压过像素本身
（Gray / LCD × 各类裁剪 × 全局透明度组合下实测约 -13%～-17%，窄字形可达 -39%）。

**阴影边缘环的常量色批量混合**：`draw_shadow` 的内区由 `fill_rect` 覆盖，边缘环的每行羽化带内所有像素共享同一
RGB。环内逐像素走 `set_pixel` 会把源色的 3 次 `srgb_to_linear` 查表、裁剪判界与 `quantize_global_alpha` 重复到
每个像素上；批量路径把源色的线性光值提到循环外、以 alpha 归一表替代逐像素除法，并在全部为矩形裁剪
（coverage 恒 1）且全局透明度为 1（量化对 8 位 alpha 恒等）时省去逐像素判界。混合表达式、截断口径与 A 通道写法
与 `set_pixel` 的 `c.a != 255` 分支逐字相同；圆角裁剪或非 1 全局透明度仍逐像素回退。实测 400×300 卡片、blur 16
的阴影在 1920×1080 上 0.36 → 0.20 ms（约 -44%），各缩放档同幅下降。

**圆角覆盖带不要内联重写 `set_pixel` 的混合**：`set_pixel` 已被编译器完整内联，过渡带循环里手写「取覆盖度乘积 +
量化 + 混合」并不更快（实测 1920×1080 上 200 个 88×40 圆角卡片慢约 1%，重复三次一致），且会丢失裁剪栈的统一口径；
过渡带成本已落在「每像素一次三通道 gamma 混合」的下限。该结论只针对 `fill_rect_slow_path`；渐变过渡带的每像素
还夹着 `sample_gradient` 与直接求 `t`，内联裁剪分支反而有 -4%～-8%（见本节「渐变过渡带可内联」一段）。

**行内全覆写区间的跨行复制按「起点与长度相同」判定即可**：把它放宽为「子区间」判定（覆盖下圆角逐行收窄的行）
实测无改善——角落行只占少数，且 `fill_opaque_span` 的定值写入已被向量化，与 `memcpy` 同速。

**字形探测缓存不要加大容量**：`AURORA_GLYPH_PROBE_CAPACITY` 是线性扫描的微型热缓存，扩到 48 时 CJK 文本反而变慢
（1920×1080 1.0 缩放 +10%），因为扫描长度增长超过它替代图集查找的收益；保持 12。

**短段混合必须绕开 SIMD 内核**：`blend_srgb_over_region` / `blend_linear_region` 的内核在像素数不足一组时把尾部
原样交给标量黄金，故 `n` 小于组宽（AVX2 为 8、SSE2 为 4）时应在分发处直接走标量，避免为 `n = 1` 的逐像素过渡带
（AA 边缘、圆角覆盖带）白付向量常量装配。两路输出逐位相同。实测 `stroke_wide_slanted` 1920×1080 0.296 → 0.280 ms
（1.5 缩放 -10%），大段混合不受影响。

**圆角裁剪填充的直边段区间必须按裁剪预计算**：`fill_rect_slow_path` 每行对每个圆角裁剪需两次
`rounded_full_x_range`（全覆写阈值与 AA 支持区间），但直边段（`py ≤ 0`）内两个区间与 y 无关；应在进入行循环前
按裁剪预计算直边段行窗口与两个区间（窗口保守收缩两行，边界行仍逐行走公式），窗口内直接复用。行内全覆写区间
在源色不透明（`fa == 1`）时先写一行、后续同起点同长度的行整段复制（区间内像素恒为源色，过渡带只改各行两端）。
实测 `rounded_clip_fill` 1920×1080 0.252 → 0.219 ms（-13%），`tree_full_redraw` 1920×1080@1.5 -13%。
该函数的逐行求解还应预计算 y 无关几何：`cx / cy / hw / hh / rad` 与两端像素边界取整都与 `y` 无关，
只有 `py` 随行变化，故两个阈值共用同一 `py`、各一次 `sqrt`，两次逐裁剪遍历合并为一次（算式与
`rounded_full_x_range` 同式同序，像素不变；`fill_rounded 50×27 r8` 1.87 → 1.78 µs、`rounded_clip_fill`
1920×1080 -6%）。

**过渡带逐像素写入是圆角填充的主要成本**：同几何下把抗锯齿关掉（`push_clip_rounded(..., false)`）可让
50×27 r8 从 1784 ns 降到 643 ns、200×100 r8 从 7361 ns 降到 1743 ns，而矩形裁剪 + 填充只要 194 / 1595 ns
——差额全在部分覆盖像素的「SDF 求根 + 全局透明度量化 + 三通道 gamma 混合」。因此在裁剪栈只有一项且
就是圆角裁剪时，过渡带写入走内联特化（量化提到循环外、按下标直写、覆盖度只取该裁剪的 `coverage()`），
取整与混合算式必须与 `set_pixel` 的圆角分支逐字相同（含 `a == 0` 仍写 A = 255）。实测 50×27 r8
1784 → 1518 ns（-15%）、200×100 r8 7361 → 5013 ns（-32%），像素逐字节不变。该特化的适用条件是
「唯一带半径的圆角裁剪」：其余裁剪层均为矩形，`shrink_to_clips` 已把行迭代域收进它们的包围矩形（含边界），
其 coverage 恒为 1，故裁剪栈层数不再作为门槛，真实控件树（窗口裁剪 + 容器裁剪 + 圆角背景）同样命中。

**退化行的弦中段按常覆盖率整段混合**：圆弧顶行 / 底行是圆角的长弦，`t = -0.5` 的全覆写区间为空，
整行只有部分覆盖——此前整条 AA 支持区间逐像素求 `coverage()`（含 `sqrt`），且成本与半径近似无关、只与宽度
成正比（1100×48 圆角 r=2 / r=8 / r=24 分别 17.3 / 17.5 / 18.2 µs，同尺寸直角 3.4 µs；550×48 8.8 µs、
1100×24 15.5 µs），宽胶囊与整行条带（虚拟列表 / 网格的条目背景）的整帧开销几乎全在这里。唯一圆角裁剪下
这类行有解析结构：`py > 0` 时弦中段 `|x − cx| ≤ hw − rad` 内 `qx ≤ 0`，`max(qx, 0) = 0` 且 `qx < qy`，
SDF 只剩 `qy` 一项、与 x 无关，coverage 是常量。故取该段（两端各收 2 列，使 `qx` 严格为负、吸收
`hw − rad` 与坐标相减的浮点舍入），用段内一次 `coverage()` 求常量覆盖度后整段 `blend_srgb_over_region`
混合（与逐像素同一量化式与混合函数，写 A = 255），两端圆弧仍逐像素；覆盖度为 0 或弦中段为空时回落原
逐像素扫描（逐点早退，不写任何字节）。实测胶囊填充 1100×48 16.6 → 5.1 µs、1100×24 15.5 → 3.5 µs、
550×48 8.8 → 2.8 µs、275×12 3.8 → 1.0 µs；端到端 `lazy-uniform` 整帧 0.577 → 0.300 ms、`grid-uniform`
0.608 → 0.461 ms、`app-uniform` 0.306 → 0.257 ms、`synthetic-uniform` 0.312 → 0.274 ms。像素逐位不变。整行不透明区间另改为「先拼 16 像素（64 字节）源模式、
再按 64 字节整块复制」（编译为定长 SSE 存储）——胶囊没有直边段，行行区间不同、拼不出跨行复用，每行都付满
逐字节存储成本；圆弧过渡带则把源色三通道的线性光值与 `1 − a` 提到循环外（写入像素缓冲与 gamma 表在编译器
眼里可能别名，逐像素重算会反复回读三张表），算式与 `blend_srgb_over` 同式同序。库外探针 260×96 胶囊
12.4 → 9.5 µs。

**AA 支持区间不得由全覆写区间外扩推得（实测否决）**：SDF 只是对 x 1-Lipschitz（`|Δd| ≤ |Δx|`），给不出
`Δx` 的上界——圆弧顶部（`py` 接近半径）1 个阈值单位对应最多 `√(2r)` 列（`r = 24` 时约 7 列），故「全覆写界
±2 列即支持界」会在圆角顶部漏掉部分覆盖像素：900×700 的两组场景实测 3342 / 358 像素由「有覆盖」变成
「未绘制」。支持界必须继续由 `t = +0.5` 的解析求根给出；无全覆写列的行（整行只有部分覆盖）尤其不能由空
全覆写界推得。

**逐像素 alpha 取整不得调用 libm**：AA 边缘带（`draw_line` 的带宽、圆角填充、圆、椭圆弧）的覆盖率 alpha
取整与 `quantize_global_alpha`（`set_pixel` 的每像素必经）统一用 `floor(x + 0.5)` 实现。`x = c.a * cov ∈ [0, 255]`
时 `+ 0.5` 在该量级精确可表示，截断即四舍五入，与 `std::lround` 的非负域口径逐值相同；`std::lround` 在优化
构建下不内联，逐像素一次外部调用是边缘带的固定成本。`draw_line` 的逐行包络收拢（`std::floor` / `std::ceil`）
同样改用整数等价换算；文本排版的字形落点（`pen + placement 偏移`，每字形两次）亦用整数换算替代 `std::floor`。
实测 `stroke_wide_slanted` 1920×1080 0.40 → 0.29 ms（约 -28%），各缩放档 -25%～-32%；`tree_full_redraw` 的
1.5 / 2.0 缩放档 -3%～-7%；文本场景 1%～5%。

**字符命中的码点数必须惰性求值**：`cp_count` 是整串扫描，而字符命中的入口只在「空串早退」「`x ≤ 0` 的 RTL
末尾」「行尾右侧越过末字符」三处需要总码点数；行内命中在单趟扫描里已提前返回。三处之外不得预先数码点，否则
一次点击会白扫两遍整串（入口与单趟扫描各一遍）。实测 252 码点行的字符命中 0.081 → 0.038 ms（-53%），
63 码点行 -32%～-52%。

**文本命中扫描的循环不变量必须提到循环外**：字符级命中（`hit_test_char` / `display_hit_test_char`）走单趟前缀
推进，逐字符一次浮点除法与两次间距乘法。间距乘积（`letter_spacing × spacing_scale`、`word_spacing × spacing_scale`）
与「`divisor == 1`」判定是循环不变量；`divisor == 1.0F` 时 `w / 1.0F` 与 `w` 逐位相同，可直接取 `w`，实显版仍走
原除法（口径与 `caret_x` / `display_caret_x` 逐位一致）。实测 252 码点行的字符命中 0.114 → 0.080 ms（-30%），
63 码点行 -9%～-21%。

**控件命中的下降闸须先问「子树是否可能申报追加命中盒」**：`Container::on_hit_test_chain` 对每个不含该点的兄弟
子节点都会调 `covers_extra_hit_box`，而该入口按契约递归整棵子树（自身申报 ∪ 逐子折算递归），每层每节点至少
三次虚调用加一次 `optional<Rect>` 构造。全库只有三处覆写 `extra_hit_box`（`Dropdown` / `MenuBar` / `TitleBar`），
普通卡片表里这类扫描注定全假，却是命中的主要成本：库外探针在同一棵 20×10 卡片树上测得整次命中 588 µs，
其中「20 个不含该点的兄弟行各问一次聚合」占 542 µs（92%）。故聚合入口先问 `may_declare_extra_hit_box()`
（叶控件 `false`、容器按任一直接子节点聚合、缺省 `true` 保持既有行为），为假时整段返回 `false`。该判定是
**保守下界**，只在可证「整棵子树都不申报」时给 `false`；**不得缓存**——子表可由派生容器直接增删，缓存失效点
收不全，漏失效会把覆盖区静默判成不可点。实测 `hit_test_x1000` 1920×1080@1.0 0.562 → 0.332 ms（-41%）、
@1.5 0.561 → 0.319 ms（-43%）、@2.0 0.563 → 0.330 ms（-41%）；1280×720@1.0 -42%、2560×1440@1.0 -38%。
`tree_full_redraw` 与 `tree_dirty_one_chip` 在噪声内（绘制路径不经过本闸）。

**渐变与圆角填充的代价边界（勿再按「有裁剪所以慢」归因）**：同一 1920×1080 全屏线性渐变，2 色标走 SIMD
扫描线内核（每像素直接求 `t`）1.28 ms；分段（多色标）路径的内区 `t` 是标量递推 `t += t_step`，2 色标 1.76 ms、
3 色标 1.85 ms、5 色标 2.43 ms。故 `linear_gradient_pill_clip`（该场景用 5 色标）的 2.45 ms 主要来自色标段数
而非圆角裁剪：同色标数下圆角裁剪只比无裁剪慢约 0.4 ms（2 色标 1.28 → 1.70 ms）。以上为批量落笔粒度修正前的
口径；修正后多色标与 2 色标的差距已明显收窄（见下条）。

**内区 `t` 递推不得替换为直接求值（实测否决）**：把内区与批量 lane 的 `t` 改成与无裁剪内核同一直接求值式
`((x − sx)·dx + (y − sy)·dy)·inv_len_sq` 后，5 色标 2.43 → 2.30 ms（-7%）、2 色标胶囊裁剪 1.80 → 1.72 ms（-4%），
代价是整幅像素口径改变：1920×1080 全屏 8348 像素、胶囊裁剪 6438、2 色标胶囊 3393 与旧基线不同（分量差 ≤ 1
级，径向渐变 0 差异），属像素基线变更。7% 的收益不值一次基线重定，故内区保留递推、圆弧过渡带保留直接
求值，两者交界处的 1 ulp 口径断点是被接受的现状。该递推链是多色标线性渐变的硬边界：要继续压缩只能在不改
逐像素算式的前提下调批量落笔粒度。

**分段渐变的批量落笔粒度必须按「本段可用像素数」取（实测大幅优于整批守卫）**：原守卫要求一整批（向量宽度 ×
4 = 32）全部落在同一段且 `0 < t < 1` 内，否则该像素回落标量，于是「行长短于一批」（小尺寸控件的渐变背景）与
「段长短于一批」（色标密集的徽标 / 按钮）两种形态整行退回逐像素，且逐像素重试时每个像素都要重付一次 32 项
建组。改为按 `min(批次上限, 本行剩余)` 建组、以单调性用首尾两项判定整组在位（否则逐项回退求前缀）、再把能整除
向量宽度的前缀交给内核（不足一组才回落标量），并在某段内凑不出一组后停止本段重试、段推进时复位——内区、批量
lane 的 `t` 仍是同一条 `t += t_step` 递推，内核与逐像素同式，故像素口径不变（此前每行尾部本就是「内核 + 标量尾」
混排，等价性已由既有 golden 与 `utest_simd_parity` 承担）。实测 1280×720 全屏五色标线性渐变 1.24 → 0.86 ms
（-31%，胶囊 / 半径 32 裁剪同幅），50×27 r8 圆角裁剪下的五色标 12.6 → 6.2 µs（-51%）、120×40 11.9 → 9.6 µs、
200×100 65.3 → 36.5 µs，两色标同形态 -3%～-25%；两色标 SIMD 快路径（`linear2`）与径向各路径在噪声内不变。
逐位一致由 18 组 dump 钉住（满屏 / 胶囊 / 卡片半径 / 非整数锚点 / 硬边 / 半透明色 / 全局透明度 / 双层圆角 /
圆角 + 矩形混合 / 非 [0,1] 色标 / 1.5 缩放，线性与径向各半）。

**渐变过渡带可内联 `set_pixel` 的圆角分支（与 `fill_rect` 的实测结论相反，需按路径分别测）**：`fill_rect_slow_path`
的过渡带内联只有约 1% 收益（`set_pixel` 已被完整内联，见上），但渐变过渡带每像素还夹着 `sample_gradient` 与
直接求 `t`，裁剪栈遍历的相对占比随之上来：裁剪栈只有一项且就是圆角裁剪时内联覆盖度、按下标直写，实测圆角
裁剪下的渐变 -4%～-8%（50×27 五色标 6.1 → 5.8 µs、两色标 4.0 → 3.8 µs，200×100 与径向同幅）。算式必须与
`set_pixel` 的圆角分支逐字相同（量化后 `uint8(clamp(double(a) * cov))`、`blend_srgb_over` 逐通道、A 写 255，
含覆盖度截断为 0 时仍写 A = 255），多裁剪形态回落 `set_pixel`；区间已由 `shrink_to_clips` 与画布范围收拢，故
可省掉逐像素判界。小圆角填充的单次成本
同样显著：10×10@r2 0.53 µs、60×32@r8 2.2 µs、60×320@r8 7.9 µs，其中圆弧过渡带逐像素 `set_pixel` 约
10 ns/px；卡片树（200 个圆角卡片）的填充计时 0.41 ms 与之一致。整帧口径：单控件帧 0.44 ms 是清屏 + 呈现
的固定成本，200 卡片帧 0.87 ms ⇒ 每控件约 2.2 µs，`tree_full_redraw` 的进一步优化只能落在控件自绘本身。

**几何与文本原语**

| 方法 | 说明 |
|:---|:---|
| `fill_rect(Rect, Color)` | 填充矩形 |
| `clear_rect(Rect)` | 清除矩形 |
| `draw_rect(Rect, Color)` | 描边矩形 |
| `draw_line(Point, Point, float, Color)` | 画线 |
| `fill_rounded_rect(Rect, float radius, Color)` | 填充圆角矩形 |
| `draw_rounded_border(Rect, float radius, float thickness, Color)` | 圆角描边 |
| `stroke_polyline(const vector<Point>&, float width, Color)` | 抗锯齿多段线（真距离场 SDF：圆角连接 + 圆帽，1px 羽化）。覆盖度按**几何一次算成**，故半透明下顶点不会二次合成串珠 |
| `fill_sector(Point center, float outer_r, float inner_r, float a0, float a1, Color)` | 抗锯齿扇形 / 环扇（y 轴向下，弧度制；`a1 - a0 >= 2π` 视为整圆 / 整环；`inner_r <= 0` 即实心扇形） |
| `stroke_arc(Point center, float radius, float thickness, float a0, float a1, Color)` | 弧线描边（`fill_sector` 的环带语义糖） |
| `fill_polygon(const vector<Point>&, Color)` | 抗锯齿简单多边形填充（偶奇规则，凸 / 凹皆可；扫描线 + 逐行 8 子扫描线、行内解析覆盖）。点数 < 3 或全透明色为无操作；DisplayList 录制为 `PolygonFill`（点集经 point pool 引用） |
| `draw_text(Rect, string, Font, Color[, TextLayoutOpts][, TextAAMode])` | 绘制文本，三个重载 |
| `draw_text_runs(span<const render::TextRun>)` | 批量绘制同属性文本片段（详见 §8.2 的「批量入口」）；空数组即无操作 |
| `draw_text_runs(span<const render::TextRun>, const TextLayoutOpts &)` | 同上，**整批共用一份排版 opts**（字距/词距/斜体/方向/回退链/固定格档位）；抗锯齿取进程级 `text_aa_mode()` |
| `draw_text_runs(span<const render::TextRun>, TextAAMode, const TextLayoutOpts &)` | 同上，**显式覆盖抗锯齿策略** + 整批共用排版 opts |
| `draw_image(const Image&, const Rect&)` | 绘制图像（双线性采样；缩放路径按行列取样，逐行采样经 `render/detail/painter_simd.h` 的 `image_bilinear_row` 标量 / SSE2 / AVX2 三实现按运行时档位分发，标量为黄金参考，三者逐位一致） |

**混合与效果**

| 方法 | 说明 |
|:---|:---|
| `blend_pixel(x, y, Color)` | 单像素 alpha 混合 |
| `blend_rect(Rect, Color)` | 矩形 alpha 混合 |
| `blend_subpixel(x, y, Color, cr, cg, cb)` | 子像素混合 |
| `blend_subpixel_span(...)` | 子像素跨段混合 |
| `draw_linear_gradient(Rect, Point, Point, vector<Color>, ...)` | 线性渐变 |
| `draw_radial_gradient(Rect, Point, float, vector<Color>, ...)` | 径向渐变 |
| `draw_shadow(Rect, offset_x, offset_y, blur_radius, Color)` | 阴影 |
| `draw_shadow(Rect, ShadowSpec)` | 形状阴影（含内阴影 / `spread` / 圆角；像素语义见 §11.4，退化档与上一行逐位一致） |
| `blur_region(Rect, float)` | 区域模糊 |
| `blend_region(Rect, BlendMode, Color, float)` | 区域混合模式 |
| `mask_region(Rect, ShaderMaskKind, float)` | 遮罩 |
| `color_matrix_region(Rect, ColorMatrix, float strength = 1.0F)` | 区域颜色矩阵（首个全量实现的效果原语，确定性口径见 §11） |
| `backdrop_filter_region(Rect, BackdropFilterSpec)` / `refract_region(Rect, RefractionSpec)` / `noise_region(Rect, NoiseSpec)` | 形状背景滤镜 / 折射 / 噪声（像素语义与退化等价见 §11.4） |
| `draw_rounded_border(Rect, BorderSpec)` | 渐变描边重载（单色版沿用上行既有签名；渐变档见 §11.4） |
| `fill_ellipse(Rect, Color)` / `stroke_ellipse(Rect, float, Color)` | 椭圆填充 / 描边（距离场覆盖度，见 §11.4） |

**羽化带与渐变的取整口径**：`draw_line` / `stroke_polyline` 的包围盒空像素以 `dist² > (hw+0.5)²`（含小幅余量）提前剔除，等价于原「`cov<=0` 后 `continue`」——被剔除的像素本就不写入；带内仍逐像素求距离、`saturate(hw+0.5−dist)` 与 `lround` 量化，圆帽 / 连接语义不变。`draw_line` 另按行解析求出该行与**胶囊体**（线段 ⊕ 半径 `sqrt((hw+0.5)²·1.01)` 圆盘，即 `t` 钳到 `[0,1]` 的距离场）的 x 包络，把内层迭代从整包围盒收窄到「包络 ±1 列」：包络由斜带段（`|wx·dy − wy·dx| ≤ r·len` 与 `0 ≤ wx·dx + wy·dy ≤ len²` 两线性不等式求交）与两个圆帽（各自纵向偏移相对 a / b 取）求并得到，被排除的列必然 `dist² >` 上述阈值，故与整包围盒扫描逐位一致——斜线的包围盒等于整幅画布时收益最大，斜切近垂直 / 近水平 / 零长线段分别由投影 / 垂直距 / 圆帽分支承接。宽线（内区半径 ≥ 3 像素）的内区在每行上是连续区间：先用同一 `capsule_row_span` 以 0.98× 内区半径求核包络、两端再各收 1 列，整段一次覆写，逐像素只处理两侧羽化带；核区间留 2% 半径（零点几像素）加 1 列余量，落在区间内的列其真实距离至少比内区半径小 1 像素以上，coverage 必为 1，故整段写入与逐像素口径逐位一致（核包络无交的行按整行羽化带处理，不得跳过）。窄线仍走原逐像素分类，避免为几列内区多付一次包络求解。带内与内区的集合判定用乘倒数 `proj × (1/len²)` 的近似投影，只有真正写覆盖率的带内像素才用精确除法——倒数误差比 1% 半径余量小三个数量级，分类集合与精确除法一致，`lround` 量化口径不变。`stroke_polyline` 仍按包围盒逐列对每条线段求值（按段并集求包络另案评估）。`draw_radial_gradient` 的多色标行内全覆写区在色标已规范化（等长、非降、首标 ≤0）时按 `t = dist/r` 沿 x 的 V 形拆两段单调推进色标索引，免掉逐像素 `sample_gradient` 的线性搜索；`dist` 的 `sqrt`、插值表达式与 alpha 量化逐字不变，末标 <1 时补同色尾平台（与 `t>` 末标回退尾色逐位一致）。乱序 / 长度不符等形态一律回落原逐像素采样。在此基础上，各色标全不透明（`a == 255`）且 `global_alpha == 1` 时，把同一色标段且 `t` 严格在 `(0,1)` 内的连续 run 交给 `render/detail/painter_simd.h` 的 `gradient_radial_fill`（标量 / SSE2 / AVX2 运行时分发）；`t <= 0` / `t >= 1` 的饱和端点仍逐像素取首 / 尾色且不推进段索引，与 `GradientSpan::sample` 的早退语义逐位一致。该守卫只由写出口径决定，**不**以「无圆角裁剪」为条件：全覆写区按定义是各圆角裁剪全覆写范围的交集，其上 coverage 恒为 1，源不透明时内核直写与逐像素写出口径相同，故圆角裁剪下同样按段批量。守卫不成立（色标未规范化、全局透明度非 1 或存在半透明色标）时回落原逐像素路径。两处均受 §8.1 的逐位对照与变异自证约束。两条扫描线内核（线性 / 径向）的装配尾部按 **32 位像素整组装配**（`R | G<<8 | B<<16 | 0xFF000000`，小端字节序即 RGBA8）后一次 16 / 32 字节写出，取代逐通道回栈再散写字节；取值表达式、`cvtt` 截断与 `[0,255]` 夹取口径不变，标量 / SSE2 / AVX2 逐字节一致由 `utest_simd_parity` 钉住。线性 alpha 混合（`blend_linear_region`）的 SSE2 / AVX2 内核按**整组载入 / 装配**：一次 16 / 32 字节载入整组 RGBA8，用移位 + 掩码按 32 位通道提取 `R/G/B`（即天然的多路整型），混合后按 `R | G<<8 | B<<16 | 0xFF000000` 一次存储写出，取代逐通道逐字节读、写与栈往返；浮点表达式、`cvtt` 截断与 `[0,255]` 夹取不变。多色标径向渐变的段内 run 终点按 `t` 沿 x 单调的性质（右半非降、左半非增）求首个不满足处：先用段边界 `t = s` 的解析反解 `px = sqrt((s / inv_r)² − py²)` 给出终点估计，再从估计处按**同一 float 谓词**走 1–2 步校正（偏离超过 16 步的浮点极端如边界与扫描线相切，回退同一谓词的原二分）；`GradientSpan::locate_from` 让探针与 `sample` 共用同一段号推进条件，run 内仍只由内核取样一次，段号 / 颜色 / 量化不变。

**区域模糊的窗口计数除法**：`blur_region` 的分离式两遍 box blur 窗口计数 `n = 2r+1` 恒定（越界侧钳制到区域内只改变采样源、不改计数），结果定义为 `acc/n` 的正整数截断。SSE2 / AVX2 内核以精确魔数乘移 `q = (acc·m) >> 32`（`m = floor(2^32/n)+1`）替代逐像素逐通道的整数除法，对 `acc ≤ 255·n` 且 `n ≤ 4096` 与标量整除逐位一致；`n > 4096`（病理级大半径）回落标量整数除法路径。滑动窗口求和、钳制与两遍分离语义不变，标量黄金 / SSE2 / AVX2 逐位一致由 `utest_simd_parity` 钉住。**垂直遍按行主序实现**：维护一行 int32 累加器按行序读写 tmp 与帧缓冲（种子为 `Σ tmp[clamp(k,0,rh-1)]` 的整行累加，之后逐行 `acc += 下行 − 上行`），按 16 通道做精确魔数除法 + `packus` 整行直写，消除列优先遍历在大区域上的跨行步长缓存抖动；整数加法重排与列优先逐位一致。**水平遍按像素块前缀和向量化**：左/右边界（`x < r+1`、`x ≥ n−r`）采样需 clamp，保持逐像素；内区 `[r+1, n−r)` 双索引在界内，一次装载 4（SSE4.1）/ 8（AVX2）像素并解包，块内差值 `d_i = src[x+r+i] − src[x-1-r+i]` 做前缀累加后整组魔数除法 + `packus` 直写；整数加法重排与逐像素逐位一致。**中间缓冲按容量复用**（`Painter` 私有 `blur_scratch_`，由 `blur_region` 传给所择档的内核），仅在容量不足时增长，同尺寸复用不分配、不清零（水平遍整块覆写），消除每帧分配与零初始化；标量黄金与其他档位共用同一缓冲，其形参因此始终被写入，不随架构裁剪退化。

**gamma 混合的取整形式**：`linear_to_srgb`（`render/detail/gamma_lut.h`）的 12 位量化取整一律用 `v × 4095 + 0.5` 后向零截断再夹取，标量与 SSE2 / AVX2 共用同一形式；**不得**改回 `std::lroundf`——它在优化构建下不被内联，每通道一次 libm 调用（单像素三次），既拖慢所有 1 像素混合（`set_pixel` / `blend_pixel` / 半透明合成 / 线条羽化 / 文本降级），又与 SIMD 形式分叉。两者在非负域逐位相同（`x + 0.5` 在 float 中精确可表示，截断即四舍五入），越界差异被夹取吸收；由 `utest_gamma_lut` 的参考比对用例钉住。

**合成与像素搬运**

| 方法 | 说明 |
|:---|:---|
| `composite(const Painter&, const Matrix2D&)` | 把另一 `Painter` 按矩阵合成进来（录制态经 `to_image()` 快照入池） |
| `composite(Painter&&, const Matrix2D&)` | 同上，但录制态直接接管源的像素缓冲、省掉 `to_image()` 的整帧拷贝；调用后源仅可析构或重新 `begin`（非恒等 Transform 的临时离屏子树用） |
| `composite(const Image&, const Matrix2D&, float src_scale)` | 把 `Image` 按矩阵合成进来 |
| `composite_pixels(...)` | 原始像素合成 |
| `to_image()` | 导出为 `Image` |
| `shift_pixels(float dy)` | 就地垂直平移帧缓冲（`dy` 为逻辑 dp，>0 下移、<0 上移）。录制态静默 no-op |

**离屏合成的两条路径**：输入矩阵的 `m12` / `m21` 恰为 0（纯平移、非均匀缩放、翻转及其平移复合）时逆变换可分离，`composite_pixels` 把逐像素映射预计算为两张一维表，内层退化为「查表 + 连续内存扫描」；表项用与慢路径逐字相同的浮点表达式求值，故逐位一致。其余矩阵（旋转 / 斜切）逐像素映射，可安全提升的量分四类预计算：列中心 `(x + 0.5) / scale`、两个列乘项 `m11·xc` / `m21·xc`（每次调用一遍），行中心及其乘项（每行一遍）；坐标仍按 `(m11·xc) + (m12·yc) + tx` 的原始结合次序求值（**不得**改为增量累加，浮点结合律差异会让边缘像素跳格）。`global_alpha == 1` 时 `quantize_global_alpha` 是恒等，直接取源 alpha；无圆角裁剪时内联 `set_pixel` 的无圆角写入分支（`a == 255` 直写、透明目标（A == 0）直 alpha 直写——源色与源 alpha 原样保留，否则线性光混合），有圆角裁剪时仍回 `set_pixel` 保留 SDF 覆盖度语义。90° 整倍数旋转不另设转置内核：`from_rotate(90)` 的 `cos(π/2)` 在 float 下非 0，转置落点无法与逐像素公式逐位一致。逐像素落点的取整使用整数等价换算（向零截断后按差值补一），**不得**在内层循环调用 `std::floor`——基线构建下它是 libm 调用，而每个像素要算两个坐标（30° 旋转合成 1920×1080 0.33 → 0.25 ms，约 -20%～-24%；取整结果在源像素坐标范围内与 `std::floor` 逐值相同）。可分离快路径在有效列区间的映射为步长 +1 的连续源段时（纯平移恒真），须按行对源连续段按 8 像素一组判定 alpha 齐一：全 255 整组 32 字节直写、全 0 整组跳过，其余回落与逐像素分支逐字相同的判定与写出口径，尾部不足一组走逐像素；组判定不做字节序假设：每组 32 字节按 4 个字（每字 2 像素）载入，alpha 槽位掩码由字节序列经 `std::bit_cast` 合成，整组不透明 / 全透明判定各只需 4 次载入 + 掩码与 / 或（合成微基准 1100×608 0.1543 → 0.1428 ms，-7.5%）。滚动容器每帧整幅合成（1100×760 视口）因此 0.56 → 0.24 ms，像素逐位不变。

**滚动增量重锚的缓冲搬移**：滚动容器的离屏缓冲高 = 视口高 ×(1 + 2×`overscan`)，默认 3 屏，而合成只读取视口那一屏。重锚点只搬移「新视口内能由当前有效行段覆盖」的行（`detail::ScrollShiftAccess::shift_rows`），**不得**对整块缓冲做无差别 `memmove`；覆盖不到的前导行段按行段重绘（通常 ≈ 单帧滚动量）。有效行段以 `valid_lo_` / `valid_hi_` 跟踪：整块重录后为整块缓冲，发生行搬移后收窄为新视口，锚点未变（端点夹取、亚像素位移）时按新旧视口并集生长——因此夹取阶段只有前导一侧需要重绘。动画脏带坐标是「上次绘制锚点」下的缓冲局部坐标，重锚点时必须先按本帧位移 `delta` 换算到新锚点、并夹到新视口行段；视口之外的动画更新不必重绘，等其滚入视口时由前导条带按段绘出。`synthetic-uniform`（1100×760 视口）整帧 0.92 → 0.53 ms（`shift` 0.52 → 0.15 ms），像素逐位不变。

**滚动缓冲的局部重绘与显示列表**：滚动容器在离屏缓冲上按「前导条带 / 动画脏带」做局部重绘时，该帧是 partial clip，必须与 Window 脏区裁剪同一纪律——调用内容子树 `paint` 前后对离屏 `Painter` 切换 `set_skip_dl_record(true)`。缓冲尺寸与绘制界每帧随锚点变化，局部裁剪下控件 DL 缓存要么整棵子树重录、要么在锚点不变时命中并回放整树命令集（回放的是按旧裁剪录下的命令，换裁剪即丢内容），十余行的条带因此周期性付出毫秒级开销。抑制后一律直绘、只遍历命中裁剪区的子节点，输出与整帧路径逐位一致。实测（1100×760 视口）：`app-uniform` 条带墙钟 p50 0.035 / p95 1.255 / max 3.42 ms、`dl_replays` 0.15/帧，抑制后条带墙钟 / 帧 0.451 → 0.030 ms，整帧 avg 0.85 → 0.39 ms、p99 3.2 → 1.23 ms；`synthetic-uniform` 0.54 → 0.53 ms（p99 1.00 → 0.89），`lazy` / `grid` 不变。逐位一致由滚动 dump 整幅 SHA-256、`utest_scroll.incremental_scroll_matches_one_shot_jump_pixels` 与既有增量重锚用例钉住。

**视口留在缓冲内时原位补绘**：3 屏缓冲里视口两侧各有约一屏余量，偏移在余量内移动时缓冲窗口仍然有效，**不得**逐帧搬移离屏缓冲。增量路径须区分两类：① 视口仍完整落在缓冲窗口内、且 blit 物理位移为整数（`(buffer_origin_y_ - offset_y_) * scale` 与 `-overscan * scale` 同为整数，此时合成按 `floor` 取最近源行恰为纯平移）→ 锚点不动，只把新进视口的行段按内容坐标 `clear + 裁剪重绘`（partial clip，仍须抑制 Display List），有效行段随后生长；② 视口脱离缓冲窗口或位移非整数（亚像素偏移 / 缩放比不成整数）→ 回落「只搬可见行段 + 前导条带」重锚，保持既有像素基线。实测（1100×760 视口）：`synthetic-uniform` 整帧 0.535 → 0.329 ms（p99 0.887 → 0.478），`app-uniform` 0.391 → 0.299 ms（p50 0.380 → 0.263，p99 1.226 → 1.049），`lazy` / `grid` 不变。逐位一致由滚动 dump 整幅 SHA-256 与 `utest_scroll.incremental_scroll_matches_one_shot_jump_pixels`（整数步进与 2.5dp 亚像素步进两段均与一次跳转整幅相同）钉住。

**裁剪栈**

| 方法 | 说明 |
|:---|:---|
| `push_clip(Rect)` / `push_clip_rounded(Rect, radius, anti_alias = true)` | 压入矩形 / 圆角裁剪 |
| `pop_clip()` | 弹出裁剪 |
| `has_clip()` / `clip_bounds()` | 查询裁剪状态与边界 |

`push_clip` 与 `pop_clip` **必须成对**。

裁剪交集缓存在每次栈变更（`begin` / `push_clip` / `push_clip_rounded` / `pop_clip`）时重算：各层矩形求交后取整（左 / 上取 `ceil`、右 / 下取 `floor`，含边界），与 `ClipRegion::coverage` 的 `rect.contains` 门槛像素级等价。`set_pixel` / `blend_subpixel` 因此用一次整数比较即可丢弃区域外写入，不再逐像素遍历裁剪栈；存在圆角层时也只对交集内像素计算 SDF 覆盖度。

线性渐变的停止点在入口规范化：色标与颜色等长、非降序、首标不晚于 0 且末标早于 1 时，补一个取尾色的终点色标后走分段批量路径——补出的段两端同色，插值结果与逐像素采样的尾色回退逐位一致；其余形态（首标晚于 0、乱序、长度不符）保持逐像素采样。

分段路径的内区写入按 SIMD 宽度的四倍成组（AVX2 32 像素 / SSE2 16 像素）：`t` 仍按标量递推 `t = t + t_step` 顺序生成，**不得**换成由 `x` 直接求值（两者尾数可差 1 ulp，会改变像素），再交给 `gradient_linear_lanes_fill` 只做钳位、插值、截断与打包。`t` 在本段内单调，故整组是否仍在 `(0,1)` 且不越出本段只需校验首尾两项（增序看尾项 `< 1` 且 `<= stop1`、首项 `> 0`；降序反之），不逐项分支；不成立时回落到单像素写入。因此批量口径与逐像素黄金逐位一致，像素不变。

**高 DPI**

`set_scale(float)` / `scale()`：高 DPI 下把 dp 坐标几何放大到物理像素帧缓冲。像素级写入：`blend_pixel` 直接落在物理像素、不再乘 scale；`draw_text` 的**文本原点**仍先按 dp→物理像素换算（`origin × scale_`）再光栅，只有**字形位图本身**不再二次缩放（见 `Painter::draw_text`）。

**显示列表**

`record(DisplayList&)` 开始录制，`stop()` 结束，`is_recording()` 查询状态，`mark_recording_dynamic()` 标记动态内容。`set_skip_dl_record(bool)` / `skip_dl_record()` 控制是否跳过录制。命令结构、变长数据池与**回放目标抽象（RHI 后端）**见 §8.6。

> **录制态不变量**：`Painter::composite(const Image&, ...)` 在录制态**必须**录制 Composite 命令而非就地写像素。否则缓存的显示列表回放进祖先录制时，祖先列表缺失该合成，回放时子树像素整体缺失。
>
> **自驱动动画与缓存**：在 `on_paint` 内自行 `mark_needs_paint()` 推进动画的控件，必须覆写 `can_cache_display_list()` 返回 `false`，否则开启显示列表缓存后动画会被冻结。

**不变量**：`Painter::fill_rect` 必须乘 `global_alpha_`；`set_alpha(double)` 须在 `on_paint` 结束前复位为 `1.0`。全局透明度的整数化走 `aurora::detail::quantize_global_alpha`（`render/detail/gamma_lut.h`）**唯一口径**（四舍五入 + 夹取）：`set_pixel` 与梯度批量路径共用同一助手，`global_alpha_ == 1.0` 时两路径逐位一致；此前「`set_pixel` 截断 vs 梯度 `lround`」的口径差已收敛，禁止再引入第二处整数化点。裁剪覆盖度（`coverage × alpha`）是空间抗锯齿语义，不属于本口径。

**仿射求逆与奇异变换**：`Matrix2D::inverse()` 返回 `std::optional<Matrix2D>`——行列式绝对值 `< 1e-6F` 的退化矩阵返回 `std::nullopt`；它是纯数值运算，不读不改全局诊断状态、不触发 `Diagnostics::degraded`、不产生 `StrictMode` 终止，也不以单位矩阵回落。`composite` / `composite_pixels` 遇奇异变换按零面积内容不绘制（目标画布保持原像素、不上报降级诊断）；命中测试取 `inverse()` 可逆时的逆矩阵映射本地坐标，变换奇异时自身与变换内子树均不命中。

### 8.2 FontEngine

`FontEngine`（`render/font_engine.h`）是文本引擎单例，以 **FreeType** 做栅格化、**HarfBuzz** 做 shaping（经仓库 `third_party/` 源码编入静态库，跨平台一致、确定性）。`draw_text_impl` / `measure_width` / `caret_x` 统一按文本 run 调 `hb_shape` 经 `hb_ft_font` 桥接 FreeType，度量、光标、命中三者逐位一致。

**字体注入**：`set_default_font(ttf_path)` / `register_font(family, ttf_path)` / `register_font_from_memory(family, ttf_bytes)`（`family` 为空表示默认 sans-serif）。

**设计轴（可变字体）**：`Font::variations` 携一组 `FontVariation{tag, value}`（`core/font.h`，`tag` 为四字符 OpenType 轴标签如 `wght` / `wdth` / `opsz`）；`FontEngine::variation_axes(family, weight)` 返回 `vector<FontAxisInfo{tag, name, min_value, default_value, max_value}>`，取值与范围原样来自字体的 `fvar` 表（设计坐标，非归一化坐标），非可变字体与解析不到面的族返回**空列表**（不是错误——「没有轴」就是查询结果，调用方据此决定是否显示滑杆）。公共查询 `resolve_faces` / `resolve_family_faces` / `font_variation_axes` 与 `FontEngine::variation_axes` 的 `weight` 形参统一为九档 `FontWeight` 枚举（默认 `FontWeight::Normal`）；`FontFace::weight` 为 FreeType 选面实际字重保留 `int`，在查询入口边界一次 `static_cast<int>(weight)` 转换。

- **按坐标派生独立字面，而不是在原 face 上设坐标**：`FT_Face` 的变轴坐标是**实例状态**，同一 face 被两处用不同取值必然互相覆盖；而字形图集与 shaping 缓存都以 `FontFace::id` 分键。故 `resolve_variable_faces(base, variations)` 为每组坐标各开一个同源 face（内存字体共享字节、文件字体按记录路径重开），**新 id** 使两张缓存自动分键——度量、绘制、命中三条路径一行都不用改。派生面按 `(基础面 id 序列 + 坐标摘要)` 缓存，随 `register_font_*` 与 `shutdown_font_discovery()` 一并释放：它们的 `FT_Face` 没有别的持有者，漏清就是每换一次轴泄漏一个 face。
- **未指定的轴取字体默认值**（不是 0——0 对 `wght` 是越界值）；请求值越界**夹到该轴声明范围**；标签不在该字体上、或字体根本不是可变字体时**静默直通**（不派生、不改任何输出、不产生缓存条目）。这条直通路径是「同一份 UI 代码要能同时跑在可变与静态字体上」的实现处。
- **`wght` 轴与 `Font::weight` 的关系**：`Font::weight` 是九档 `FontWeight` 枚举（默认 `Normal`），承载离散字重选面；连续字重经 `Font::variations` 的 `wght` 轴表达。派生面的 `FontFace::weight` 记为轴取值，上层据此判「已有粗体面」而**不再叠合成粗体**——否则请求字重 700 的可变字体会被「真实字重 + 合成加粗」双重加粗。`Font::weight` 本身走「按字重选面 + 低字重面上 `FT_Outline_Embolden` 合成」路径，且**按实际选面字重逐字形裁决**：某个字形从真粗体面（`FontFace::weight >= 600`）取得时不叠合成粗体，从低字重面取得时才合成——默认链尾段的平台真粗体面（如 Segoe UI Bold）因此不会让私有静态族的 `FontWeight::Bold` 请求误判「已有粗体面」而漏合成。
- **`Font` 的相等比较含变轴**：漏掉它会让两段只有轴取值不同的文本共用同一份 shaping 结果。行高与 ascent 也与绘制走同一条选面入口（`resolve_faces_for`）——可变字体的字面框随轴变化，度量若只按族 / 字重取面就会与实绘的轴取值错开。

**彩色字形（COLR v0/v1 与 CBDT/CBLC）**：判定统一为「以 `FT_LOAD_COLOR` 加载并渲染后，`bitmap.pixel_mode == BGRA`」——不逐表识别 COLR / CBDT / SVG，FreeType 已经把这几种彩色载体归一到同一个输出形状，逐表分支只会多出一组要维护的格式名。普通字形在该标志下行为不变（标志只是**允许**彩色输出）。

- **语义是「用字形自身的颜色」**：彩色字形不受文字色影响（`color: red` 不会把 emoji 染红，与浏览器一致），也因此不进 LCD 子像素通道、不参与合成粗体（`FT_Outline_Embolden` 对位图字形无效）。这两条不是取舍而是定义：彩色位图没有「覆盖度」可供着色。
- **缓存分键**：图集条目模式扩展为三态 `Gray` / `Lcd` / `Color`，缓存键的 mode 字段占 2 位。彩色判定发生在渲染之后，而键在加载之前就要构造——故命中路径按覆盖度模式查一次，未命中且发现是 BGRA 时**换 Color 键再查一次**（别的路径可能已插入过），未命中才以 Color 键入库。不换键会让同字号的灰度条目与彩色条目互相命中，取到排布不对的缓冲。
- **CBDT 字号适配（引擎内重采样）**：FreeType 对 CBDT/CBLC 位图只做**精确 ppem 匹配** strike（`FT_Match_Size`），无缩放回退——请求字号不精确命中时 `FT_Set_Pixel_Sizes` 直接 `Invalid_Pixel_Size`，`FT_Load_Glyph` 产出空位图（CBDT 字体多无外轮廓可回退，连单色剪影都没有）。引擎在彩色 face 的固定 strike 未精确命中请求字号时，改向**最近的 strike** 请求（`available_sizes` 的 ppem 按 26.6 定点存储，须 `>> 6` 换算回像素数），再以盒式重采样把 BGRA 位图缩到请求字号：按 alpha 预乘做覆盖度加权面积平均、还原直通 alpha（透明像素不把颜色拉黑出暗边）；`bitmap_left` / `bitmap_top` / `advance` 同步按比例缩放，图集条目整体按缩放后几何入库（缓存键仍是请求字号）。COLR 矢量字形不受影响（任意尺寸可用）。实测 Noto Color Emoji 2.051 只登记 ppem=109 一档 strike（位图 136×128），任何常规字号都不精确命中。
- **混合**：FreeType 的彩色位图是**预乘** BGRA（实测所有通道恒 ≤ alpha）。绘制时反预乘出源色，再交给与文本同一个 sRGB 内核——`lerp(dst, src, a)` 在线性空间里正是预乘源的 `dst·(1-a) + src_premult`。逐像素调用（而非覆盖度路径的整块批量）是因为每个像素的源色都不同，整块只共享位置与裁剪。
- **GPU 后端（GL / wgpu）已兑现**：两个后端均承载两种图集页——灰度页仍为 R8 单通道（覆盖度 × 文字色，走 `Text` 管线），彩色页为 RGBA8（走 `TextColor` 管线）。彩色字形沿用软件同语义「用字形自身颜色」：片元忽略顶点色 rgb、仅取 `v_color.a` 承接全局 / 图层 alpha 并同乘裁剪 coverage，输出预乘色走 PMA 混合（`ONE / ONE_MINUS_SRC_ALPHA`）。上传零重排：`FontEngine` 产出的预乘 BGRA 字节原样写入 RGBA8 页，片元以 `.bgra` swizzle 还原 RGBA（不依赖 `GL_BGRA` 外部格式，WebGL2 可用）；未命中上传一次、命中零拷贝。两页池独立互不挤占：灰度池维持 8 页上限；彩色池以**总字节预算 16 MB** 封顶（1024² 常规页 4 MB、2048² 超大专用页 16 MB），放入新页若超预算即按 LRU 淘汰最旧彩色页直到回到预算内（不淘汰刚放入的页；2048² 页恰为 16 MB ⇒ 独占预算）。跨池或彩色 / 灰度切换按管线断批；同彩色管线换文字色合批且像素不变。彩色条目 `pitch != width * 4` 时生产路径放弃该字形、pen 照常推进（不崩溃、不越界读；断言只存在于测试 / fake 桩）。**已知边界（不视为缺陷）**：> 2048² 的彩色字形在 GPU 侧页内放不下、放弃不画（与灰度超大字形同契约），而软件直绘无页限制可画；色彩空间上软件在 sRGB 解码后的线性空间混合，GPU 文本管线在半透明边缘直接在帧缓冲空间混合，存在可预期残差，验收以语义不变量（真实色相、文字色不改变像素、alpha / 裁剪按比例生效）与容差为据，不与软件逐位比对。其余后端按实现降级为 A8 剪影（降级逻辑保留，未来后端仍可只报 A8）。

**字体族枚举（`render::list_font_families(monospace_only = false)` → `vector<FontFamilyInfo>`，见 `render/font_discovery.h`）**：供「字体族下拉」这类 UI 直接消费。枚举与解析共用**同一个目录扫描 catalog**（族名 → 文件路径）：没有这层 catalog，系统字体目录的扫描就没有族名产出，消费方只能自己复制一套目录扫描或手写族名表，两者都会与框架的 `resolve_faces` 口径漂移。

- **同源保证（核心不变量）**：返回的每个 `family` 都保证 `resolve_faces(family, weight)` 能解析出**属于该族**的面，而不是悄悄落到默认链——枚举出来的名字点下去解析不到 face 比不枚举更糟。实现上系统字体目录只建「族名 → 文件路径」的 catalog（不预开上百个 `FT_Face`），`resolve_faces` 未命中时按 catalog **懒加载**该族。**注意**：判这条不变量不能用「`resolve_faces` 非空」——它对任何未命中族都会 emit 默认链，因而**恒非空**，是一条空转判据；须与「必然落到纯默认链的哨兵族」做序列对拍（`utest_font_discovery` 已按此实现）。
- **等宽判定以度量为准**：取该族一个面，同像素尺寸下比较 `'i'` / `'W'` / `'0'` 的 advance 是否全等。既有族名特判（`monospace` / `mono`）**降级为补充命中**，只在度量不可得时生效——故「名字像等宽但度量非等宽」的族判 `false`。
- **三平台同口径**：目录扫描 + `FT_Face::family_name`（Windows `C:\Windows\Fonts` 递归；Linux `/usr/share/fonts` 等；macOS `/System/Library/Fonts` 等）。**不引入 fontconfig**：它给出的族名与 `FT_Face::family_name` 不同源，反而会让三平台口径对不齐。返回的**集合**允许因平台所装字体而异，但排序、去重、等宽判定、与 `resolve_faces` 的同源性四处逐平台一致。

**按族缺字回退链（`resolve_faces(family, weight, span<const std::string> fallback_families)` 重载 + `TextLayoutOpts::font_fallback_chain`）**：全局默认链是**进程级固定序列**（用户显式注册的默认键 → sans-serif 平台偏好族 → CJK 覆盖族，见下文「默认字体」）——调用方既看不到它的展开结果，也无法改变其顺序或插入族名。于是「本族缺字时先看哪一族」在这条按族回退链之前没有表达入口：等宽 + CJK 缺字回退这类需求（默认回退至系统等宽 CJK 字体、**回退链顺序可配**）需要它。本重载即该入口。

- **顺序即语义，框架不重排**：链上族按给定顺序依次追加到「本族自身的面」之后，全局默认链仍只作**尾部回落**。两条路径（无链 / 有链）同为**分段发射**（每族一段、段内按字重稳定排序、段间严格保序）——无链路径的段序是「主族 → generic 表 → 用户默认键 → sans 表 → CJK 表」，有链路径在主族与用户默认键之间插入声明的链族。分段让「A 族优先于 B 族」的声明不被跨族字重重排打乱；`resolve_family_faces(family, weight)`（**族自身面**，不含默认链尾段）与 `font_variation_axes` 同口径，避免静态族的轴查询被链尾可变面污染。
- **链上族名与 `list_font_families()` 同源**：链上任一族名都经与族名枚举**同一条**懒加载路径解析（目录 catalog → `materialize_catalog_family`），故取自枚举结果的族名必定解析得到属于该族的面；**解析不到的族跳过**（含伪族名 `""` / `"sans-serif"` / `"default` —— 它们是默认链的键而非族名，链上出现它们等于把尾部回落提前），不阻断后续链段，最终仍由全局链兜底。
- **不指定即零影响**：链长为 0 时本重载与无链重载**共用同一条代码路径与同一份缓存条目**（缓存键此时恰为 `family#weight`、不带任何链编码），输出逐字节一致。有链时缓存键追加 U+001F 分隔的链编码，不同链互不污染。
- **承载形态是定长数组 + 长度**（`font_fallback_chain` + `font_fallback_chain_size`，容量 `AURORA_TEXT_FALLBACK_CHAIN_MAX = 8`），不是 `vector` / `shared_ptr`：后两者会让 `TextLayoutOpts` 失去字面类型，本仓既有 12 处 `constexpr TextLayoutOpts` 全部编译失败。超出容量的项**丢弃并保留前 N 项**（顺序语义不变），不静默扩容。
- **稳定序**：按 `family` 升序、去重（下拉数据源要求，不让 UI 侧自己排序）。伪族名 `""` / `"sans-serif"` / `"default"` 是默认链的键而非族名，**不**出现在结果里（列出来只会让下拉出现三个等价项，其中一个还是空串）。
- **缓存与失效**：目录扫描首次调用时建立，随 `shutdown_font_discovery()` 自然失效；调用方**无需**手动刷新。未初始化时返回仅含已注册族与系统目录族的集合，不崩溃。
- **测试资产族**：框架不内置任何等宽族——`tests/fixtures/fonts/` 随仓分发 **Cascadia Code**（SIL OFL 1.1，见 `THIRD_PARTY_LICENSES.md`）与 Noto Sans（OFL）两份测试字体，测试 runner 启动时经 `set_default_font_file` / `register_font_file` 注册（Cascadia 只挂自己的族名、**不挂默认链**）。生产二进制零字体字节，需要等宽的调用方按族名显式选择或注册自己的字体。

**度量与绘制**：`measure_width` / `measure_height` / `measure_ascent` / `draw_text`。

**选中原语**：`caret_x(text, idx, font)` / `hit_test_char(text, x, font)` / `hit_test_char_inclusive`（以码点为索引，UTF-8 安全）。

**默认字体**（库零内置）来自**统一跨平台字体发现**：目录扫描 catalog（`list_font_families()` 的同一事实来源）按平台**偏好族名表**展开。解析顺序（`resolve_faces` 的默认链兜底段）：用户显式注册的默认键（`""` / `"sans-serif"` / `"default"`，经 `set_default_font` / `register_font_*` 写入）→ sans-serif 偏好族（Windows `Segoe UI / Segoe UI Variable / Arial / Tahoma`；Linux `Noto Sans / DejaVu Sans / Liberation Sans / FreeSans`；macOS `Helvetica Neue / Helvetica / Arial`）→ CJK 覆盖族（Windows `Microsoft YaHei` 等；Linux `Noto Sans CJK` 系、文泉驿；macOS `PingFang SC` 等）。表条目经 catalog 懒物化（与枚举同源），未安装的族跳过；`serif` / `monospace` 两族各走自己的偏好表。缺字按候选 `FT_Face` 链回退避免豆腐块；无任何可用字体（如 WASM 无字体可扫）时回退内置 `BitmapFont` 保底。

**平台偏好表是数据不是机制**：三平台共用同一套「generic 族名 → 偏好族序列」解析（表驱动、目录 catalog 唯一事实来源），仅表内容随平台不同；表条目以 `FT_Face::family_name` 口径命名，Windows 条目以实测定名，其余平台按发行版惯例列出、由 CI 与真机补证（不存在即跳过，无害）。固定候选**文件清单**的旧形态已移除——清单外的已装字体（新发行版、新装的 CJK 族）随目录扫描自动纳入，不再需要改库补清单。

**主题风格档带来的族名偏好**（口径详见 [`07-environment-modifier.md`](07-environment-modifier.md#51-主题值对象与角色集) §5.1）：四套平台风格在标定字阶时整组替换 `Font::family`——Windows 档 `Segoe UI Variable Text`、macOS 档 `SF Pro Text`、GNOME 档 `Adwaita Sans`、KDE 档 `Noto Sans`；Material 档不动族名，十五档保持默认键 `sans-serif`。**族名是偏好而非保证**：`resolve_faces` 先在注册表命中（用户 `register_font_*` 写入的键，包括测试框架注册的族），未命中才按系统字体目录懒加载该族，仍解析不到则落默认链，**全程不报错**。

对 §10.1 的确定性渲染需求（SPEC.TEST.RENDER.DETERMINISTIC-SNAPSHOT.001）的影响分两面。**测试进程**上框架把仓库随发的 Noto Sans 测试资产注册进默认链首（`tests/fixtures/fonts/`，与 golden 基线生成时的字形逐字节同源），无头 / CI / 任何机器的字面与度量逐位一致——风格档换的是取值表，不是字形来源，golden 基线因此与风格轴正交（字号仍随档变，但那是同一字面下的确定缩放）。**真机生产**上默认链首随平台偏好表落到系统 UI 字体（Windows 即 Segoe UI），文本度量随平台所装字体而异，这是「观感跟随平台」的预期结果而非漂移；两机的字体确定性差值属仍在测项，不作为本节的既成承诺。

由这两面得出一条测试纪律：**做绝对宽度或像素断言的用例，须先钉 Material 档**（`Theme::from_style(ThemeStyle::Material, …)` / `set_theme_style(Material)`）——框架注册的测试字体已把默认链首锁死；需要自定义字面的用例再经 `register_font` 注入同一份 TTF。与 [`07-environment-modifier.md`](07-environment-modifier.md#52-默认根注入与-os-跟随) §5.2 的既有测试约定同源，否则同一份用例在 Windows 构建与 Linux 构建上判据漂移。KDE 档恰好把族名写成 `Noto Sans`，而注册表命中优先于目录懒加载，测试进程里它恒取框架注册的测试资产面，**不**随系统所装 Noto Sans 的版本变化——这不是巧合，是「注册键先命中」这条解析顺序的直接推论。

**抗锯齿**：`enum class TextAAMode { Supersample, ClearType }` 加进程级 `set_text_aa_mode(mode)` / `text_aa_mode()`，默认 `Supersample`。`Supersample` 用 `FT_RENDER_MODE_NORMAL` 输出 A8 灰度覆盖度，与背景无关；`ClearType` 用 `FT_RENDER_MODE_LCD` 输出 3× 水平 RGB 子像素覆盖度，经 `Painter::blend_subpixel` 逐通道合成，**仅当文本不透明时启用**，半透明或字体不可用时自动回退 `Supersample`。

**光栅状态世代**：`FontEngine::raster_generation()` 返回全局计数。三个字体注入接口（`set_default_font` / `register_font` / `register_font_from_memory`，换用不同字面同样改变字形光栅结果）**无条件**自增它；`set_text_aa_mode` 仅在写入值真正变化时自增（同值写入短路返回）。控件的 Display List 与离屏层缓存在录制/生成那一刻固化了 AA 模式与字面，而 `Widget::mark_needs_paint()` 只沿父链向上传播失效、不触及后代缓存——故控件必须把本世代纳入缓存命中条件（`Widget::paint` 已内置），否则切换后后代仍回放旧光栅，表现为「切换瞬间无变化、过一会儿才随无关失效零星生效」。字形图集键已含 AA 模式与 `px`，世代失效只触发重录、不产生脏条目。

**字形图集（`GlyphAtlas`）的缓存条目指针不悬垂**：`last_hit_` 是最近一次命中/插入条目的裸指针缓存（命中免二次哈希），其安全依据是 `unordered_map` 元素指针在 rehash 下稳定 + 仅有的两条擦除路径（`clear()` 与容量淘汰）都在擦除该条目时同步置空缓存指针；容量淘汰是冷路径上的 O(n) 线性扫描（既证取舍，命中路径保持一次标量写）。行为契约由 `utest_glyph_atlas` 的「淘汰恰命中最近命中条目」「clear 后复用 key」两用例锁定（已淘汰 key 的 `find` 必须返回空、重新插入必须返回新内容）。

**排版选项（`TextLayoutOpts`）**：`measure_width` / `caret_x` / `hit_test_char` / `draw_text` 均提供接受 `TextLayoutOpts` 的重载，携带 `letter_spacing`（相邻字形间间距，整串共 `n-1` 次）、`word_spacing`（词间距，仅空格后追加）、`italic`（经 FreeType `FT_Set_Transform` 仿斜）、`direction`（书写方向）、`font_fallback_chain`（按族缺字回退链）、`fixed_cell_advance_px`（固定格推进档位）。统一 opts 保证度量、光标、命中、绘制四者完全一致。**六个字段全部进 `DrawCmd` 参与录制**（见下「录制—回放」段），且全部进 shaping 缓存键的哈希与相等比较——漏掉任一字段都会让开了该档的文本命中没开的缓存条目，字距/选面静默错乱。

**锚定契约**：`draw_text(r, ...)` 的 `r.origin.y` 是**行盒顶**而非基线。实现内部首行基线 = `origin.y + 主 face ascender`，回退 face 字形统一按主 face 基线对齐。全库调用方均按顶锚定传值，**不得自行加减 ascent**。该 ascent 由 `measure_ascent(f)` 公开（与绘制同源、不做绘制侧的整像素 snap），供 `CrossAxisAlignment::Baseline` 的控件级基线使用；无可用字体面时回退 `BitmapFont::measure_ascent`（同一 `pixel_size` 口径），恒有 `0 <= measure_ascent <= measure_height`。

**等宽整格度量（`monospace_cell(f, scale)` → `render::CellMetrics`）**：按列排版的消费方（终端网格、表格单元格）需要整像素单格尺寸来同时定列位与判换行，而 `measure_*` 给的是浮点自然度量，逐格各自取整会让列位随列号漂移。`CellMetrics{cell_width_px, cell_height_px, ascent_px}` 三值均为**物理像素整数**，口径：宽取参考字形集 `{'0', U+2500}` 在绘制同源像素尺寸（`lround(px_measure × scale)`）下整像素 hinted advance 的最大值——含 U+2500 是因为制表符在部分字体里比 ASCII 数字宽，只量 `'0'` 会让相邻边框压字；不放宽到全字形集是避免把网格画稀（`utest_font_engine.cpp` 以 `display_width` 反查上界，钉住「≥ 两者最大且 ≤ 最大 + 1」）。高与基线与绘制侧同源（`floor(line_height_px + 0.5)` / `floor(ascender_px + 0.5)`，即首行 pen 的 snap 口径），故按本度量排的多行文本与 `draw_text` 的行推进共用同一行盒；`cell_width_px` 恒 ≥ 1，`scale <= 0` 按 1 处理，无可用字体面时回退 `BitmapFont` 整格口径。**合成粗体的 embolden 量不计入格宽**（绘制期膨胀允许字形溢出半格，但不推挤邻格）。列起点与换行一律由消费方按本度量自行计算。

**固定格推进档位（`TextLayoutOpts::fixed_cell_advance_px`，`optional<float>`，nullopt = 不启用）**：字形落笔与推进的默认算式是 `dx0 = floor(pen_x + x_off) + left` / `pen_x += x_adv`，而 `x_adv` 取 HarfBuzz 给出的**该 face 自己**的物理 px advance——于是回退面的双宽字形（实测等宽字体 14pt 单格 11px、汉字 19px）会把同一 run 内其后的字形整体挪位并**逐字累积**。开启本档位后推进量改由调用方给定（每字形一律 `fixed_cell_advance_px` px），**只改推进量、不改选面逻辑**：缺字照旧走回退链落到 CJK 面，档位与选面解耦。

三条口径：

- **单位是物理像素且已含 scale**。调用方直接传 `monospace_cell(f, scale).cell_width_px` 的整数倍即可，不需自己把 dp 折算成物理像素——这正是「与 `monospace_cell` 的整格度量同源、不要求调用方重复算 scale」的兑现方式。传逻辑 dp 会导致缩放屏上格宽与实际推进不符。
- **不叠加合成粗体的 `embolden_px`**。格宽是约定值不是量出来的推进，加粗字形溢出半格也不推挤邻格，与 `monospace_cell`「embolden 不计入格宽」的既有口径一致。
- **与 `letter_spacing` / `word_spacing` 叠加**（间距语义不变），故网格消费方通常同时把它们留 0。

**度量侧必须同步**：`emit_glyphs_with_context`（绘制）、`line_prefix`（宽度 / caret）、`hit_test_single_pass`（命中）三处的推进量统一走 `glyph_advance_px(g, opts)` 单一判定。只改绘制不改度量会让选区高亮 / caret / 命中与实绘像素逐字错位，且不触发任何编译或运行错误。

**档位粒度是「整批一档」**（`TextLayoutOpts` 逐批共用，`TextRun` 不带 per-run 覆盖）：一行内 ASCII 占 1 格、汉字占 2 格的混排**无法用单一固定档表达**，消费方须按格宽断 run 分批调用 `draw_text_runs`（这与 `opts 整批共用、不提供 per-run opts` 的既有约定一致）。`monospace_cell` 刻意传空 opts 度量：链只影响缺字时回退到哪一族、不参与格宽决定；档位更不能参与（否则档位依赖格宽、格宽又依赖档位，形成自我循环）。

**批量入口（`Painter::draw_text_runs` / `FontEngine::draw_text_runs`）**：一段文本按样式切成多个片段是终端与表格的常态，逐片段调 `draw_text` 会让每次调用重做与文本内容无关的派生量（字体候选面解析含堆键构造、像素尺寸换算、两次 `FT_Set_Pixel_Sizes` 取行高与 ascender）。批量入口把这些派生量外提成一份发射上下文，**只在相邻片段 `Font` 不同时重建**，落笔算式与逐片段调用逐位相同（`utest_painter.cpp` 以两画布全像素差分 == 0 钉住）。收益上限即「每次调用的派生量 × 片段数」：实测一屏规模（24 行 × 12 同属性短片段 = 288 片段）在 9 组「逻辑尺寸 × scale」下两轮各为 −8.5%…+8%、中位约 −1%，落在环境抖动之内——该场景的成本主体是字形 blit 与图集查找，不是派生量，故 `bench_render` 的 `grid_text_per_span_calls` / `grid_text_batched_spans` 两行**只作观测项、不进 `tools/check/perf_gates.json`**（无稳定阈值可锁）。片段风格越碎（同屏片段数越多、每片段越短）收益越接近线性；本入口的正当性首先是「逐片段调用与整批调用输出一致」而非提速幅度。片段类型 `render::TextRun{text, box, font, color}` 与 `draw_text` 的单次入参一一对应，区域原点单位为**逻辑 dp**、只读 `origin`；`FontEngine::draw_text_runs` 因此与同类其余「收物理像素」的入口**刻意不同**（内部按 `p.scale()` 折算）——预缩放需复制整段数组并连带复制每片段的 `Font::family`，每帧数千次堆分配恰好抵消收益。抗锯齿取进程级 `text_aa_mode()`、排版选项取默认值。**录制态逐片段各落一条 `DrawText` 命令**，回放端由 `DisplayList::replay` 把相邻同属性命令合并后调用本入口（见 §8.6），故 RHI 回放后端无需认识新命令类型。录制态的片段文本先写入一份线程局部临时串再入池：入池本身必复制一次，复用缓冲省掉每片段一次额外的临时 `std::string` 堆分配，池内内容与逐段构造完全一致（`utest_painter.cpp` 以录制命令条数与回放像素差分钉住）。

**带排版选项的批量入口**：`draw_text_runs` 另有两个重载，与 `draw_text` 的 opts / aa_mode 梯度一一对应：

- `draw_text_runs(runs, opts)`：整批共用一份 `TextLayoutOpts`。
- `draw_text_runs(runs, aa_mode, opts)`：再显式覆盖抗锯齿策略。
- 单参重载保留不变，语义上等价于 `draw_text_runs(runs, FontEngine::text_aa_mode(), TextLayoutOpts{})`——**实现即按此委托**，故历史调用点逐位不变。

**opts 是整批共用的，不提供 per-run opts**：`TextRun` 因此不新增排版字段，避免与 `Font` 的既有语义（`weight` / `style`）重叠成两条互相矛盾的样式来源。调用方若各片段排版属性不同，请**按属性分组分批调用**。等价性由 `utest_painter.cpp` 钉住：带 opts 的批量结果与逐个 `draw_text(..., opts)` 全像素差分 == 0，带 `aa_mode` 的批量结果与逐个 `draw_text(..., aa_mode, opts)` 同样差分 == 0。

录制态把 `aa_mode` 与 `opts` 的全部六个字段逐片段写入各自 `DrawCmd`（`text_ls` / `text_ws` / `text_italic` / `text_dir` / `text_cell_px` / `text_chain_idx`），回放端经**同一份** `encode_text_layout` / `decode_text_layout`（`glyph_emit.h`，三后端共用）重建 `TextLayoutOpts`，因此录制—回放路径与直绘路径逐位一致，且新增排版字段不可能出现「加了忘同步」。

**回退链不进 `DrawCmd` 而走字符串池**：`TextLayoutOpts` 的链是定长数组（`font_fallback_chain` + `font_fallback_chain_size`），无法跨录制边界按引用传递，故按值序列化为 U+001F 分隔的族名串入 `str_pool_`，下标记在 `text_chain_idx`（-1 = 无链，空链不占池位）。解析集中在 `DisplayList::replay` 的 `resolve_cmd_data`（与 `text` / `font` 同批），后端经 `CmdData::text_chain` 取用、不接触池下标语义。

**`direction` 现已进 `DrawCmd`（`text_dir`，-1 = 未指定）**：此前它是**只存在于直绘路径**的字段——三个回放端重建 opts 时本就不构造该字段，故录制时被静默丢弃、RTL 文本经 DisplayList 后方向可能与直绘不同。现随上述统一编解码一并带上，此既有缺口关闭。

**实显度量（`display_*`）**：FT hinting 把每个字形 advance 取整到整像素，同一字形在不同像素尺寸下的 advance 不成 scale 比例。因此 `display_width` / `display_caret_x` / `display_hit_test_char{,_inclusive}` 必须按「绘制同源的物理像素尺寸 `lround(px × scale)` 真算前缀推进后折回 dp」，**不得写成自然度量的转发别名**——否则缩放屏下行内累计误差跨字符边界，造成命中 off-by-one。`scale == 1` 时退化为对应自然版。

**命中复杂度契约**：`hit_test_char{,_inclusive}` 与 `display_` 变体均为单趟扫描 O(n)，**禁止**退化为「逐边界重算前缀」的 O(n²)。

**Shape 缓存**：`shape_line(line, faces, px, opts)` 是全库唯一 shaping 入口，其外包一层进程级 LRU 缓存，键为 `{line, px, opts, faces_key, chain_key}`，双上限 **4096 条 / 8 MiB**，命中即复用已 shape 的 `ShapedLine::glyphs` 并跳过 `hb_shape`，结果与重算逐位一致。命中路径**零堆分配**：查找用只借用行视图与 opts 的透明探针，不为构造 owning 键拷贝整行文本；返回值是缓存条目内字形数组的 `std::span<const ShapedGlyph>` 而非整份副本。该视图的有效期到对应条目被淘汰为止——刚命中的条目已被提到 MRU，淘汰只从 LRU 尾部取，故「取出即消费」的调用形态安全；调用方**不得**跨行或跨帧长期持有（长循环里早先取出的条目可能被后续插入挤掉）。行切分改为逐行回调（每行以指向调用方文本的 `std::string_view` 交出），不再逐字符建串、也不再为行集合建一次 `std::vector`，故绘制/度量/光标/命中四条路径的单行文本调用都不再产生字符串拷贝与行集合分配。公共 API：`FontEngine::shape_cache_stats()`（返回 `ShapeCacheStats{hits, misses, entries, bytes}`）与 `FontEngine::shape_cache_clear()`；二者**不受 `AURORA_ENABLE_PROFILING` 门控，任何构建下均可读**。字体注入接口内部自动清空 shape 缓存，避免字体集合变更后复用旧字形索引。

> **Headless 行为**：字体加载**不按后端分支**——`render/font_discovery` 对 Headless 走与桌面同一套统一发现（系统字体目录 catalog + 平台偏好族表），HeadlessSurface 下同一 FreeType 栅格化路径，`draw_text` 实际写入内存帧缓冲。测试进程的确定性由框架注册的 Noto Sans 测试资产保证（见上文「默认字体」与「主题风格档」两面段），这也是 §10.1 像素级 golden 回归成立的前提，涉及真实字形绘制的问题在无头下同样可复现。

**图标绘制通道（`icon::paint_icon_data`）**：`Icon` / `IconButton` 与需要图标前导内容的控件（`Chip` 头像槽）共用同一绘制入口（`icon/icon.h`）。字形变体按 `{族名, 码位}` 构造 `Font`、UTF-8 编码码位后走 `draw_text`，盒内垂直居中（行盒顶对齐 + 光学中心垂直补偿参数化）；SVG 变体**矢量直绘**：`icon::SvgIconCache` 按 FNV-1a 内容摘要为键 LRU 缓存 `detail::parse_svg_shapes` 的解析产物 `SvgShapeDoc`（viewBox + 用户坐标形状表，字节上限 4 MB 独立于 `ImageCache` 的 64 MB 预算——后者以路径字符串为键、经 `Image::load` 解码，承载不了内容寻址维度，故独立建缓存而不合并），绘制时把 viewBox 映射到目标盒后逐形状调 `Painter` 图元（rect → `fill_rounded_rect` / `fill_rect`，ellipse → `fill_ellipse`，polygon / 展平 path → `fill_polygon`，描边走 `stroke_polyline` / `stroke_ellipse` / `draw_rounded_border`，描边宽度随映射同比缩放）。几何在设备空间解析，**不经位图重采样**——DPR 缩放与小数落点由图元抗锯齿表达，着色（白色直通原色，非白按通道乘法）作用于形状颜色而非像素，尺寸 / 着色 / DPR 与解析缓存彻底解耦。白名单拒绝内嵌位图 / 外部对象 / 滤镜 / 脚本 / 样式表等内置解析器不实现的特性（`icon-svg-unsupported`）；解析失败不绘制、不崩溃、不产缓存条目。`Image::load` / `Image::load_svg` 的 SVG **光栅化**路径（图像资产解码语义）保持独立，不经本通道。

### 8.3 Surface

`Surface` 是绘制目标抽象（窗口 / 离屏）。

| 方法 | 说明 |
|:---|:---|
| `begin_frame(int width, int height) -> Result<bool>` | 纯虚；按设备像素宽高分配 / 重置一帧画布。实现者若在分配后立即以不透明底色铺满整块缓冲，可经内部通道跳过整缓冲清零（见 §8.1「帧基底契约」）；脏区补绘路径不经过本方法，仍用 `clear_rect` + 裁剪保留上帧基线 |
| `painter() -> Painter&` / `present() -> Result<bool>` | 取当前帧绘制器 / 呈现当前帧（刷新到窗口或落盘） |
| `set_event_handler(EventHandler)` | 按值接收并移动入后端槽（与其余 handler 写入口同口径）；后端只「采集原生事件并翻译为 `aurora::Event` 上抛」；事件派发集中到 `Application` 经 `EventDispatcher` + `FocusManager` |
| `scale_factor()` | 默认 `1.0`；`Win32Surface` / `D3D11Surface` 返回 `dpi/96`，启用 Per-Monitor DPI 感知，按物理像素创建窗口与帧缓冲，事件坐标除以 scale 还原为 dp |
| `set_present_dirty(const std::vector<Rect>&)` | `Window::present_root` 在清脏前把本帧脏矩形（逻辑→设备坐标）交给后端；支持增量上屏的后端仅更新变化区，空向量表示全量上传 |
| `set_title(const std::string&)` | 虚方法，默认空实现；`Win32Host` 经 `SetWindowTextA` + `utf8_to_acp` 生效，`Headless` / `Glfw` 忽略。`Window::set_title` 写 `title_` 后同步下发 |
| `set_cursor(CursorShape)` | 虚方法，默认空实现。宿主在悬停链解析出的形状**变化**时下发（`EventDispatcher` 按 `cursor_emitted_` / `current_cursor_` 去重，避免每个 Move 都打平台 API）。平台映射在各后端 `.cpp`：GLFW `glfwSetCursor` + `glfwCreateStandardCursor`（句柄缓存）、Win32 `SetCursor` + `LoadCursor(nullptr, IDC_*)`、X11 `XDefineCursor` + `XCreateFontCursor`（`XC_*` 字形，句柄缓存）、Wayland 客户端主题光标（`wl_cursor_theme_load(nullptr, 24×scale, wl_shm)` + `wl_cursor_theme_get_cursor(cursor_rfc_name)` → 专用 cursor `wl_surface` attach 主题自有 ARGB `wl_buffer` → `wl_pointer_set_cursor(pointer, enter_serial, ...)`，详见下方 Wayland 光标条目）、macOS `[[NSCursor …] set]`。`HeadlessSurface` 覆写为「按序记录」（`cursor_log()` / `last_cursor()` / `clear_cursor_log()`），使整链在无头环境可端到端断言；`D3D11Surface` 复用 Win32 宿主映射（内部头 `src/aurora/window/win32_cursor.h` 的 `detail::set_win32_cursor`，与 `Win32Surface` 共用一份），`WasmSurface` 保持空实现（浏览器自管 cursor） |
| `native_handle() -> void*`（`const`） | 虚方法，**基类默认返回 `nullptr`**；真实窗口后端须覆写为宿主原生句柄。Win32 家族两路 `Win32Surface`（GDI 上屏）/ `D3D11Surface`（GPU 上屏）共用同一个 `Win32Host` 宿主，**二者均**返回 `hwnd()`（与 `hwnd()` 访问器同义）。`aurora::debug::surface_state()` 的 `has_native_window` 就由它非空判定——**漏覆写会让真实窗口后端误报「无原生窗口」**。该契约由 `tests/unit/utest_native_surfaces.cpp` 的 `windows_family_native_handle_contract` 以类型级 `static_assert` 守门（`decltype(&T::native_handle)` 判定覆写存在） |
| ⚠️ X11 翻译单元的宏碰撞（实现约束，非 API 变更） | `<X11/X.h>`（经 `Xlib.h` 引入）**无条件** `#define CursorShape 0`（"largest size that can be displayed"），与本表类型名 `aurora::CursorShape` 硬碰撞：不解除时该记号一律被预处理器展开为 `0`，`CursorShape shape` 变成 `0 shape`，报出极难定位的 `expected ')' before 'shape'`（开 `AURORA_BACKEND_X11=ON` 真编译时才暴露）。故**任何引入 Xlib 的翻译单元**都必须在 Xlib 头之后、并在引入 `cursor_map.h` 之前 `#undef CursorShape`（同款处置见 `src/aurora/window/x11_surface.cpp` 顶部与 `x11_surface.h` 的 `@warning`）。同理 `#undef None` 用于避免污染 `ModifierKey::None` |

> **光标形状映射 SSOT**：形状 → 平台中立的规范名由 `window/cursor_map.h` 提供唯一一份表——
> `cursor_rfc_name(CursorShape)` 返回 freedesktop 光标主题名，同时即 W3C CSS `cursor` 关键字
> （`default` / `text` / `pointer` / `ns-resize` / `ew-resize` / `nwse-resize` / `nesw-resize` /
> `move` / `crosshair` / `not-allowed` / `wait`），未知取值回退 `default`。Wayland
> （`wl_cursor_theme_get_cursor`）与浏览器/Wasm（canvas CSS cursor）可直接消费该字符串；需原生常量的
> 后端（GLFW/Win32/X11/macOS）在各自 `.cpp` 内按 `CursorShape` 取值序 `switch`，长度契约由
> `AURORA_CURSOR_SHAPE_COUNT` 对齐（新增形状漏填即编译期红灯）。

> **Wayland 光标的实现口径**：`wl_pointer.set_cursor` 要求一个 **enter serial**（只来自
> `wl_pointer.enter`），且合成器在指针重新进入本表面时会回到默认光标——故后端把形状存进
> `pending_cursor_shape`，enter 前不下发（`set_cursor` 返回即生效，无须调用方重试），enter 与
> `wl_output.scale` 变化时**强制重提交**（主题按 `24 × scale` 设备像素重载）。主题查找链为
> `cursor_rfc_name(shape)` → `default` → `left_ptr`，全落空才 WARN 一次并留在合成器默认光标。
> 动画光标（如 `wait`，`image_count > 1`）由客户端按 `wl_cursor_image::delay` 逐帧重提交——帧序
> 推进抽在零平台依赖的 `detail::FrameClock`（`utest_frame_clock` 无头全证：按帧延迟环形推进、
> 停摆追帧单轮上限 64 帧、0 延迟钳 1ms），挂在帧循环上（`poll_platform_events` 每帧驱动、
> `wait_events` 按最近截止收敛超时）；形状 / 缩放变化或指针 re-enter 时回第 0 帧重放整段动画。
> `wp_cursor_shape_manager_v1`
> （新协议，免主题）实测本机 WSLg Weston 未发布该全局，故不走该路。观测面 `cursor_state()`
> 返回本次提交的「主题命中名 / 位图尺寸 / 热点 / buffer 身份 / 提交次数」，用于真机探针判定。
>
> **`set_cursor` 的真机验收（无头 CI 无法覆盖的部分）**：单元/集成测试只能断言到
> 「`HeadlessSurface` 记录序列」与「各后端覆写存在」这一层——「屏幕上显示的光标是否真的变了」
> 必须建真实窗口、在真实桌面会话里验收。为此 `tools/verify/` 提供五份**人工触发**的探针
> （`cmake/AuroraVerify.cmake` 定义、`AURORA_BUILD_VERIFY_TOOLS` 门控、**不进 CTest**）：
> X11 经 XFIXES `XFixesGetCursorImage` 读回、Win32 经 `GetCursorInfo` 读回、macOS 经
> `[NSCursor currentCursor]` 单例同一性读回、GLFW（无光标查询 API）走「自动能力核对 +
> `--interactive` 人工目视」。Wayland 与前三者有一处本质差别：**协议没有客户端可达的「屏幕当前
> 光标」读回**（合成器不广播、也不允许查询），故 `aurora_verify_wayland_cursor` 的判据只能落在
> 「本端向合成器提交了什么」（`cursor_state()` 逐项比对请求的规范名），「合成器接受并画在屏幕上」
> 由 `--interactive` 人工目视段负责。各探针的验收范围与退出码语义见其源文件头注释；
> 真机验收须在对应平台手工执行（探针不进 CTest）。

> **窗口可见性策略（`WindowVisibility`）**：定义在 `include/aurora/window/surface.h`（与
> `WindowStyleOptions` 同处，故四个轻量后端头不必反向包含 `window.h`），三档语义：
>
> | 档位 | 语义 | 各宿主落地 |
> |:---|:---|:---|
> | `Normal` | 正常显示并激活（默认，行为与既往一致） | Win32 `ShowWindow(SW_SHOW)`；GLFW 默认 hint；X11 / Wayland 映射（map）窗口；macOS `makeKeyAndOrderFront:` + 应用激活 |
> | `NoActivate` | 显示但不激活：不抢焦点、不打断用户当前前台窗口 | Win32 `ShowWindow(SW_SHOWNA)`；GLFW `GLFW_VISIBLE=TRUE` + `GLFW_FOCUS_ON_SHOW=FALSE`；**X11 / Wayland 无对应请求**（聚焦由 WM / 合成器策略决定，Aurora 从不主动 `XSetInputFocus`），故与 `Normal` 同路；macOS `orderFrontRegardless` |
> | `Hidden` | 不显示：窗口不进入用户视野，但渲染与像素读回照常工作 | Win32 `ShowWindow(SW_HIDE)`（窗口本就以无 `WS_VISIBLE` 的 `WS_OVERLAPPEDWINDOW` 创建）；GLFW `GLFW_VISIBLE=FALSE`；X11 不调 `XMapWindow`；Wayland `present()` 不 attach / commit 缓冲（构造期那次「无缓冲 commit 宣告表面存在」必须保留——xdg-shell 要求先收 configure 才能 attach）；macOS 不调 `orderFront`，窗口保持离屏 |
>
> 枚举器显式赋值且**无条件出现**，不随 `AURORA_BACKEND_*` 宏裁剪（稳定性契约同 `SurfaceKind`）。
> `WasmSurface`（无窗口可见性概念，浏览器自管）不落地；其余后端均按下表落地。E2E 驱动内核
> 的 `WindowSpec::visibility` 默认 `Hidden`（见 [`08-tooling.md`](08-tooling.md#82-真实后端-e2e-驱动内核toolsincludee2eharnessh) §8.2），与公共
> `WindowOptions::visibility` 的默认 `Normal` 刻意不同；各宿主参数由建窗时下发（而非「先可见后
> 隐藏」），避免一帧闪烁。

### 8.4 离屏渲染与快照

定义于 `render/offscreen.h`，与 `HeadlessSurface` 解耦。

```cpp
[[nodiscard]] auto render_to_png(Node &root, int width, int height, const char *path,
                                 std::optional<Color> background = std::nullopt) -> Result<bool>;
[[nodiscard]] auto render_to_image(Node &root, int width, int height,
                                   std::optional<Color> background = std::nullopt) -> Image;
[[nodiscard]] auto render_to_logical_snapshot(Node &root, int width, int height) -> Json;
```

- `render_to_png`：`root` 为 `Node&`，内部自行 `mount`，调用方无需预挂载；`width` / `height` 为画布逻辑尺寸。
- `render_to_image`：与 `render_to_png` 同源同结果，但不落盘，直接返回 RGBA8 内存图 —— 供需要在进程内二次消费像素的路径使用（如快照比对、MCP `compare_snapshot`）。`render_to_png` 现为其薄壳（渲染 + 写出）。布局后根 `Node` 的几何统一落定为 `root->size()`（原点 `(0,0)`），与 `render_to_logical_snapshot` 同口径；画布尺寸只作布局约束上界与像素缓冲大小。
- `render_to_logical_snapshot`：返回平台无关的**逻辑快照** JSON（结构树 + 盒模型），供 AI 在无头环境校验。
- `background`（可选底色，默认不填 = 行为不变）：begin 后对全画布 `fill_rect` 铺底色，用于对齐真实后端的清屏口径——无头渲染的 Painter 画布零初始化为透明黑，而真实窗口 present 前由 `Surface::clear_color()` 清屏（默认 `{245,245,247,255}`），两条路径的像素比对必须同底色，否则控件未覆盖区域产生系统性假差异（E2E golden 基线即经此参数与窗口清屏对齐，见 [`specification/08-tooling.md`](08-tooling.md#82-真实后端-e2e-驱动内核toolsincludee2eharnessh) §8.2）。

`Scene::render_to_png(path, width, height, background = std::nullopt)`（`app/scene.h`）与 `Application::render_to_png(path)`（`app/application.h`）是无头便捷封装，前者透传底色参数。

**其余渲染支撑头**（`render/`，公开）：`dirty_region.h` 提供 `DirtyRegionTracker`——收集脏矩形并把重叠项合并为并集，条数超上限（默认 `16`，可经 `set_max_rects` 调整）即退化为整帧脏（`mark_all` / `is_full`），以 `rects()` / `merged_bounds()` 出结果，衔接 §8.3 `set_present_dirty` 的增量上屏；`snapshot_diff.h` 提供 `compare_snapshots(baseline, current, tolerance = 0) -> SnapshotDiff`——逐像素比对两张 RGBA8 快照，产出差异像素数、最大通道差、差异占比与差异可视化图，`SnapshotDiff::passed(max_ratio)` 按阈值判定通过，供 golden 回归与 `aurora-cli snapshot --compare` 使用；`image_cache.h` 提供 `ImageCache`——进程级单例（`instance()`）的按路径 LRU 解码缓存（`get` / `put` / `remove` / `clear`，字节上限 `set_max_bytes`，解码失败不缓存），`count()` / `hit_count()` 供诊断与性能覆盖层读取。

#### 8.4.1 快照差异的语义化

`compare_snapshots` 只回答「有多少像素不对」，回答不了「**在哪儿**」和「**是谁画的**」。下面这组 API 是它的纯增量扩展（`compare_snapshots` 签名与语义零改动），把逐像素统计升级成可定位、可归因的报告，供 golden 回归、MCP 与 Inspector 消费。

| 符号 | 说明 |
|:---|:---|
| `DiffRegionOptions{tile_size=8, tile_dirty_ratio=0.0, min_region_pixels=1}` | 聚合选项：`tile_size` 为网格边长（`<=0` 退化为逐像素）；`tile_dirty_ratio` 为网格判脏阈值（默认 0 即「有一处差异即脏」，宁可多报不漏报）；`min_region_pixels` 滤碎块 |
| `DiffRegion{bounds, diff_pixels, coverage, max_color_delta}` | 差异区域。矩形以**图像像素**为单位，复用既有 `Rect`（本库无整数矩形类型，像素值以 float 承载） |
| `cluster_diff_regions(baseline, current, tolerance, opt) -> vector<DiffRegion>` | 网格归并：切网格 → 判脏 → 四连通（并查集，恒以较小根为根故结果确定）→ 每连通块取包络。按 `diff_pixels` 降序输出 |
| `WidgetBox{path, type, bounds}` | 控件的布局盒快照（纯值）。`path` 为**索引路径**，与 `find_node_by_path` / `PUT /api/widget/{path}` 同格式（根为空串） |
| `RegionAttribution{region, widget_path, widget_type, widget_bounds, widget_area_ratio, partial_overlap}` | 已归因的区域。`attributed()` 判据是**类型名非空**——根控件的合法路径本身就是空串，用路径判空会误判 |
| `attribute_diff_regions(regions, span<const WidgetBox>, pixels_per_unit=1.0)` | 归因：取交叠面积最大者，交叠相等时取 DFS 序更靠后者（= 更深的后代，真正画出像素的那个） |
| `SnapshotDiffReport{raw, regions, attributed, attributed_ratio}` | 报告。`to_json()` 给机器、`to_text(max_regions)` 给人或 LLM 直接读；`passed()` 沿用逐像素判据 |
| `build_snapshot_diff_report(baseline, current, boxes={}, tolerance, opt, pixels_per_unit)` | 一步产出报告的推荐入口（等价于依次调用上面三个） |

由 `collect_widget_boxes(const Node&) -> vector<WidgetBox>`（`widget/inspect.h`）把控件树拍平成 `WidgetBox` 表；其输出顺序即**先序**，是归因 tie-break 依赖的契约。

消费方：

- **golden 回归**：`tests/framework/golden.h` 的 `compare_or_update(name, current_path, root)` 在失败时把 `SnapshotDiffReport::to_text()` 附在断言消息里（归因只在失败时计算，通过路径零开销）。
- **MCP**：`compare_snapshot` 工具渲染 UI 树 JSON 并与 golden 基线比对，返回 `report.to_json()`（含 `summary` 文本摘要）。

#### 8.4.2 golden 测试的共享设施

`golden_dir()` / `env_value|flag|int` / `compare_or_update_golden()` 曾在 7 个测试文件里各抄一份，现收敛为 `tests/framework/golden.h`（`aurora::testing::golden`，仅测试框架内部、不进 `include/`）：

| 符号 | 说明 |
|:---|:---|
| `dir()` | golden 真值目录，`AURORA_GOLDEN_DIR` 覆盖优先 |
| `env_value` / `env_flag` / `env_int` | 环境变量读取（`env_int` 解析失败回退 fallback，不抛异常） |
| `write_temp_png(painter, tag)` | 把 Painter 写成用例临时 PNG 并返回路径 |
| `compare_or_update(name, current_path, root = nullptr)` | 与基线比对；`AURORA_UPDATE_GOLDEN` 非空时改为重生成基线 |
| `compare_or_update_painter(name, painter)` | 便捷重载，直接吃 Painter |
| `compare_gpu_tolerance(name, current_image, tolerance, max_diff_pixels, root = nullptr)` | GPU 容差层：离屏读回帧 vs 软件 SSOT 基线，容差/预算由调用方**逐场景显式申报**；不吃全局 env 旋钮、无 update 分支（GPU 输出永不回写基线）。wgpu 与 GL 两条实路径共用（`itest_wgpu_golden` / `itest_gl_golden`），场景与帧装配单一来源为 `tests/support/gpu_golden_scenes.h` |

判据沿用历史语义（差异像素数 <= `AURORA_GOLDEN_MAX_PIXELS`、单通道差 > `AURORA_GOLDEN_MAX_DIFF` 才算差异像素），故本次收敛**不改变任何 golden 的通过结论**。`AURORA_GOLDEN_MAX_DIFF/PIXELS` 是软件逐位红线的**显式放松开关**，仅 `compare_or_update` 族读取——GPU 容差层的场景级容差带与之刻意隔离，防一视同仁设值连带静默放松软件侧判据（见 §8.8 测试段）。

真实后端 E2E 的 golden 判据同源同构：**软件 SSOT 基线 + 场景级容差带**（基线为 `scene_tool --render` 生成的软件 PNG，判据词汇与 `compare_gpu_tolerance` 一致、互不共享常量），并加两条 E2E 特有约束：**尺寸一致性前置断言**——读回帧与基线尺寸不同（DPI 缩放等环境因素）即先失败、不进入像素比对；**度量与失败帧落盘**——逐用例经 `AURORA_E2E_METRICS_FILE` 追加 JSONL 度量行（差异像素数 / 最大单通道差 / 帧与基线尺寸 / 容差与预算及判定 / 失败帧 PNG 路径），失败帧落盘供人工复核。完整契约见 [`08-tooling.md`](08-tooling.md#82-真实后端-e2e-驱动内核toolsincludee2eharnessh) §8.2。

### 8.5 后端与工厂

`SurfaceKind{Headless, Win32, Glfw, D3D11, X11, Wayland, MacOS, Wasm}` 现仅为**类型标签**（只用于 `auto_detect_surface()` 返回类型与 `Platform::surface` 字段），不再用于构造选择。枚举器无条件全部出现且数值固定（见 `window.h`），不随 `AURORA_BACKEND_*` 宏开关增减，以保证序列化与 ABI 兼容：未编译的后端其标签仍存在，只是运行期不会被 `auto_detect_surface()` 产出、对应 `create_window` 重载不可用。

后端选择收口于类型安全工厂 `create_window(const XxxOptions&)`（`window/window.h`），每个后端有专属选项结构：`HeadlessOptions{png_path}` / `Win32Options{}` / `D3D11Options{vsync}` / `WgpuOptions{vsync}` / `GlfwOptions{gl_major, gl_minor, resizable, gpu}` / `X11Options{}` / `WaylandOptions{}` / `MacOSOptions{}` / `WasmOptions{canvas_id}`，外加通用 `WindowOptions{size, title, max_frames}`。编译器会拒绝把某后端专属字段误用到不相关后端。`GlfwOptions::gpu = true` 请求 GPU 栅格模式（§8.7，GPU 通道随 GLFW 后端恒编入），窗口创建或 GPU 初始化失败自动回退软件纹理路径；`WgpuOptions` 与 `create_window(WgpuOptions)` 工厂随 `AURORA_BACKEND_GPU_WGPU` ∧（`AURORA_BACKEND_WIN32` ∨ `AURORA_BACKEND_X11` ∨ `AURORA_BACKEND_WAYLAND` ∨ `AURORA_BACKEND_MACOS`，§8.8）编译，Linux 两宿主宏并开时编译期取 X11（Wayland 宿主经 `WaylandOptions` + `GpuWgpu` 或 `create_native_window` 会话选择直达）。

| 后端 | 说明 | 开关 |
|:---|:---|:---|
| `HeadlessSurface` | 内存帧缓冲 / 离线 PNG，软件 `Painter` | 恒编入，无开关（宏已删） |
| `Win32Surface` | Win32/GDI，零三方依赖，仅 `_WIN32` | `AURORA_BACKEND_WIN32`（Windows 默认 ON） |
| `D3D11Surface` | D3D11 GPU 增量上屏，Win32 专属 | `AURORA_BACKEND_D3D11`（默认 OFF） |
| `WgpuWin32Surface` / `WgpuX11Surface` / `WgpuWaylandSurface` / `WgpuMacOSSurface` | wgpu GPU 栅格上屏（帧级 DisplayList 在 GPU 端光栅化），Win32 / X11 / Wayland / macOS 宿主 | `AURORA_BACKEND_GPU_WGPU`（默认 OFF，§8.8）∧ 宿主后端 |
| `GlfwSurface` | GLFW/OpenGL 3.3 兼容剖面 | `AURORA_BACKEND_GLFW` |
| `X11Surface` | X11/Xlib 原生窗口，仅 Linux 桌面 | `AURORA_BACKEND_X11`（默认 OFF） |
| `WaylandSurface` | 原生 Wayland（`wl_shm` + `xdg-shell` + `xkbcommon`） | `AURORA_BACKEND_WAYLAND`（默认 OFF） |
| `MacOSSurface` | AppKit / CoreGraphics，仅 Apple | `AURORA_BACKEND_MACOS`（Apple 默认 ON、其余 OFF；Apple 上关闭 FATAL，口径见 [`BUILD_OPTIONS.md`](../BUILD_OPTIONS.md#3-aurora_backend_后端开关-feature-宏) §3） |
| `WasmSurface` | Emscripten / Canvas 2D，浏览器 rAF 驱动 | `AURORA_BACKEND_WASM`（默认 OFF） |

全部开关的默认值与 `AURORA_BUILD_*` / `AURORA_ENABLE_*` 完整列表见 [`BUILD_OPTIONS.md`](../BUILD_OPTIONS.md)。

**Wayland 上屏与 configure 竞态**：`wl_shm` 双缓冲槽在 `pick_slot` 内用 `wl_display_roundtrip` 等 `wl_buffer.release`，这是**一帧之内唯一的事件派发点**。其间的 `xdg_toplevel.configure` 会把表面 `size` 立刻改成新几何，而它请求的同步重绘又被 `present_root` 的重入护栏吞掉（同一帧栈内），于是 painter 与缓冲槽仍按旧尺寸分配。照旧 attach 就是一副「旧尺寸 buffer + 新 configure 态」，Weston 直接判协议错误并杀连接（实测报文 `xdg_surface buffer (3840 x 2088) does not match the configured maximized state (3840 x 2160)`，最大化→全屏切换瞬间命中）。故 `present()` 在 attach 前比对 painter 尺寸与 `size × scale`：不合即丢帧不 commit（脏区原样留下），并挂起「下次事件泵补一帧」——此刻已离开渲染栈，重绘请求不再被吞。`WgpuWaylandSurface` 的软件回退帧走同一 `WaylandSurface::present()`，故同受保护。

**Wayland CSD 阴影边距（单表面 margin 架构）**：CSD 生效（`DecorationPolicy::ClientSide` / Auto 与 Borderless 在无 `xdg-decoration` 合成器上）时，wl_surface buffer = 应用内容 + 四周 10dp（`csd::AURORA_SHADOW_MARGIN_DP`）边距，边距承载 libadwaita 风格真 alpha 柔影与八向缩放热区。尺寸语义上 `Impl::size` 仍是 configure/geometry 的**内容尺寸**，但 `WaylandSurface::size()` 返回**整幅表面逻辑尺寸**（内容 + 2×margin），`content_inset()` 承载表面原点→内容原点的偏移（塌缩矩阵见 [`07-environment-modifier.md`](07-environment-modifier.md#41-decorationpolicy) §4.1）；每帧 commit 前 `xdg_surface.set_window_geometry(m,m,内容宽,内容高)` 声明可视边界、`wl_surface.set_opaque_region` 仅报内容矩形（margin 环可透），二者按内容几何缓存、变化才重发。像素格式为 `WL_SHM_FORMAT_ARGB8888`（预乘 alpha；内容区 alpha=255 无损），软件路径每帧在 RGBA→BGRA 预乘 swizzle 之后由 `csd::compose_shadow_margins_bgra` 直接覆写 margin 环字（不经 Painter——Painter 目标画布恒不透明，混合恒写 alpha=255；衰减参数与 GPU Shadow 同源 `csd_geometry.h`，见 [`07-environment-modifier.md`](07-environment-modifier.md#42-titlebar) §4.2）。指针在 enter/motion/button 三入口统一映射表面→内容坐标（−margin），resize 热区由 `csd::classify_resize_zone` 在内容坐标域判八点；`xdg_toplevel` v2 的四种 `TILED_*` 与 Maximized/FullScreen 一样使 margin 塌缩为 0（几何变化触发整幅重绘，复用上述丢帧保护通道）。IME `text-input` 光标矩形与 AT-SPI 投影坐标无需改：二者消费的已是经 `ContentInsetRoot` 平移后的窗口绝对坐标。

**自动选择**：不显式指定时 `App::run()` 经 `auto_detect_surface()` 自动选用，优先级为原生 Wayland / X11 / MacOS / Wasm > Win32 > Glfw > Headless；X11 与 Wayland 同时编译时按运行期会话类型择优（`WAYLAND_DISPLAY` 存在选 Wayland，否则 X11）。`create_native_window()` 在 Linux 上按同序尝试并在真实显示不可用时回退 `Headless`。

**自定义后端入口**：扩展点收口于 `Surface` 子类与 `create_window` 工厂，而非 `Application` 构造重载。`Application` / `App` 只认两种形态——(a) `create_window(XxxOptions)` 产出的 `unique_ptr<Window>`；(b) 任意自定义后端经 `Application(Scene, unique_ptr<Surface>, WindowOptions)` 或 `App().surface(...)` 注入的 `unique_ptr<Surface>`。空 `Surface` / `Window` 仅告警降级。无头便捷构造 `Application(Scene, w, h)` 保持不变。

**DPI 感知**：`enable_dpi_awareness()`（`window/window.h`）在进程创建**任何窗口之前**启用高 DPI 感知。这是 **OS/进程级**设置，非 per-Window、非 per-Surface——Win32 经 `SetProcessDpiAwarenessContext`（Per-Monitor V2 → V1 → `SetProcessDPIAware`）一次性启用；macOS 与 Linux 无需 opt-in，为空实现。**关键不变量**：必须在 `init_console()`（`AllocConsole` 会创建控制台窗口）与 `create_window()` 之前调用，否则 Windows 上启用失败会退化为 DPI 未感知（scale = 1.0）。每窗口的 scale 查询仍是各 `Surface::scale_factor()` 的职责，与「启用」正交。

**Win32 侧的实现落点与唯一换算位置**（本条承诺此前与代码不符，已收敛）：awareness 由 `window_factory.cpp` 的 `make_window()` 启用——它是所有 `create_window` 重载的公共出口，且早于任何 `Surface` 构造（即早于 `CreateWindowExA`）；`Win32Host::Impl` 构造体内保留一处幂等兜底，供不经工厂直接构造宿主的消费者。`Win32Host` 内部 dp ↔ 物理像素的换算**只发生在两个私有函数**里：`to_physical(Size)`（逻辑 → 物理）与 `to_logical(int, int)`（物理 → 逻辑）；两者共读 `Impl::scale` 这**一个**成员，该成员由 `refresh_scale()`（降级链 `GetDpiForWindow` → `GetDpiForMonitor` → `GetDpiForSystem` → `GetDeviceCaps` → 96，**判据是「取到 > 0 才算成功」而非「函数指针非空」**）求得、并在 `WM_DPICHANGED` 时更新。**建窗期**（句柄尚未创建）按「窗口即将落位的显示器」取 DPI（`MonitorFromPoint(工作区中心)` → `GetDpiForMonitor`），建窗成功后若真实值与建窗期不同则在 `ShowWindow` 之前按真实 scale 重设一次尺寸——首帧客户区逻辑尺寸必须等于请求的 dp。取值实现在可单测内部头 `window/detail/win32_dpi.h`；换算点单源由 `tools/check/check_dpi_single_source.py` 静态守卫。构造尺寸、`set_size`、`WM_GETMINMAXINFO`、鼠标 / 滚轮 / 文件拖放、IME hook、a11y 投影矩形全部经这两个函数，宿主内不再有裸写的 `* scale` / `/ scale`。**消费方只见逻辑坐标（dp）**：物理像素只出现在宿主内部与 `WindowGeometry`（见 `06-app-platform.md`）。收敛背景与验收见 [`08-tooling.md` §8.2](08-tooling.md#82-真实后端-e2e-驱动内核toolsincludee2eharnessh)。

### 8.6 显示列表与 RHI 后端

`DisplayList`（`render/display_list.h`）是**绘制指令的唯一来源**：`Painter` 在录制态把每条上屏原语追加为一条 `DrawCmd`——几何 / 颜色 / 标量内联，文本字符串 / 渐变色标 / 字体 / 图像 / 变换矩阵等**变长数据入池**、命令只持下标（避免每条命令内嵌大对象）。命中缓存时父级整树一次 `replay` 即可压平重放。

**图像入池有两个重载**：`add_image(const Image &)` 拷贝入池并**预热**源对象的内容摘要（源对象常跨帧复用，预热后逐帧池拷贝携带有效缓存）；`add_image(Image &&)` 接管调用方的像素缓冲且**不预热摘要**。后者供「图像是本次调用的临时产物」的场合使用——录制态的离屏合成即经此入池，这类缓冲每帧重建，预计算摘要无法被后续拷贝摊薄，只会在纯软件栅格路径上无条件付一次全量 FNV 扫描（1920×1080 约 7.3 ms）；摘要改由消费方（GPU 纹理上传）首次取用时惰性求值，值与 GPU 侧每帧总成本均不变。

**录制态离屏合成的两条路径**：`Painter::composite(const Painter &, ...)` 经 `to_image()` 产出整帧快照后按移动入池（快照本身仍拷贝一次，适用于跨帧复用的源，如 `paint_cache_`）；`Painter::composite(Painter &&, ...)` 直接把源帧缓冲移动进图像池，消掉这次整帧拷贝，适用于「本次合成新建、用完即弃」的临时源（非恒等 Transform 的 `Painter sub`）。两条路径录制出的 Composite 命令与回放像素**逐位一致**，差别仅在源的生命周期约定；移动版调用后源仅可析构或重新 `begin`。Direct 态两者完全相同，不消耗源。

**回放目标抽象**：`replay` 的目标是 `rhi::RhiBackend`，而非具体的 `Painter`。

```cpp
namespace aurora::rhi {
struct CmdData {  // 池下标解析出的只读指针；不引用的字段为 nullptr
    const std::string *text = nullptr;
    const Font *font = nullptr;
    const std::vector<Color> *colors = nullptr;
    const std::vector<float> *stops = nullptr;
    const Image *image = nullptr;
    const Matrix2D *matrix = nullptr;
    const std::vector<Point> *points = nullptr;  // Polyline 点集
};
class RhiBackend {
  public:
    [[nodiscard]] virtual auto name() const -> std::string_view = 0;
    virtual auto submit(const DrawCmd &cmd, const CmdData &data) -> void = 0;

    // 能力位（默认全 false）：GPU 后端按实现如实申报。
    [[nodiscard]] virtual auto capabilities() const -> RhiCapabilities { return {}; }

    // 流式纹理常驻槽（逐帧更新通道，见 §8.7）：键寻址 + 版本门控增量上传。
    [[nodiscard]] virtual auto acquire_stream_image(std::uint64_t key, int width, int height)
        -> StreamImageId { return 0; }  // 0 = 后端不支持
    virtual auto update_stream_image(StreamImageId id, const std::uint8_t *pixels,
                                     std::size_t stride_bytes, int x, int y, int w, int h) -> void {}
    virtual auto release_stream_image(StreamImageId id) -> void {}

    // 原生 GPU 表面导入契约位（平台互操作，GL 恒返回 0）。
    [[nodiscard]] virtual auto import_native_surface(const NativeSurfaceFrame &frame)
        -> StreamImageId { return 0; }
};
}  // namespace aurora::rhi
```

**能力位与流式接口（后端无关契约）**：`RhiCapabilities{gpu, native_surface_import, compute}` 由 `capabilities()` 申报（`StreamImageId` 为非零句柄、0 = 不可用哨兵）。流式三接口服务**逐帧更新型内容**（视频 / 大图）：`acquire_stream_image(key, w, h)` 按 `stream_key` 取常驻纹理槽、同键复用；`update_stream_image` 按 `stride_bytes`（0 = 紧凑行）与脏矩形增量上传，版本门控在调用方；`release_stream_image` 释放（重复释放无害）。`import_native_surface` 收 `NativeSurfaceFrame`（`core/native_surface.h`，携带平台句柄与可空 `release` 回调——**先判空再调用**）。三个接口默认实现均为「不支持」（返回 0 / no-op），软件后端零负担。

`DisplayList::replay` 因此有两个重载：

| 重载 | 语义 |
|:---|:---|
| `replay(rhi::RhiBackend&)` | 通用逐条实现：遍历 `cmds_`，把池下标解析为 `CmdData`（负下标 → `nullptr`）后逐条 `submit` |
| `replay(Painter&)` | 兼容薄壳：构造临时 `rhi::SoftwareRhi{p}`，逐条 `submit` 除文本外的命令并对相邻同属性文本做合批（见下） |

**回放合并相邻文本命令**：兼容壳 `replay(Painter&)` 在遍历命令时把**属性完全相同**（字体、颜色、抗锯齿、字距 / 词距 / 斜体 / 方向 / 固定格档位、回退链）的连续 `DrawText` 收进定长 16 条的栈上批次，满批或遇到任何其它命令 / 层捕获区间即以一次 `Painter::draw_text_runs` 提交（仅一条文本时仍逐条交 `SoftwareRhi`）。合并只改「一次还是多次调用」，落笔原点、逐条 `box` 与发射上下文重建条件不变，故像素逐位不变；`replay(rhi::RhiBackend&)` 仍是逐条 `submit` 的通用路径，GPU 后端的命令流不受影响。

**首个后端 `SoftwareRhi`**（`render/rhi/software_rhi.h`）把 32 类 `CmdKind`（含图表原语 `Polyline` / `Sector` / `PolygonFill`、效果命令八枚与 GPU 层命令三件套，见 §8.1 / §11.3）逐条转发回 `Painter` 的对应原语，参数逐字段与抽取前的 `replay` 一致，故 **DC 像素输出逐位不变**（重构红线，由 `utest_rhi` 的 `SoftwareRhi` 与直接绘制逐字节比对锁定）。未绑定 `Painter` 时 `submit` 为 no-op（便于测试构造空后端）；GPU 后端 `GpuGlRhi`（§8.7）实现同一接口，成为**平级第二消费者**——新增后端不改动录制侧与 `DisplayList`。

**设计取舍**：接口收成**单一 `submit`**，而非把 32 类 `CmdKind` 命令各设一个虚函数。命令的几何 / 标量已全在 `DrawCmd` 里，单入口既让回放循环保持一行，也把「如何解释命令、如何合并成批次」留给后端——GPU 后端正靠这一点做管线切换与批处理，而 32 个平铺虚函数会强迫它在原语之间重新推断管线状态。`Painter` 侧无需任何改动。

**GPU 层命令三件套（`BeginLayer` / `EndLayer` / `DrawLayer`）**：带 `cache_layer` 修饰的控件在 GPU / 录制路径不再逐帧走离屏 `Composite` 重栅，而是把子树绘制**重定向到常驻层纹理**——录制侧 `Painter::begin_layer(key, size)` / `end_layer()` / `draw_layer(key, matrix, src_scale)` 分别落为三命令（Direct 直绘模式 no-op，仍走 paint_cache 位图路径）。命令字段：`BeginLayer` 携 `aux_key`（层键：进程内唯一、0 保留、`next_gpu_layer_key()` 惰性取号且永不回收）与 `bounds`（层逻辑尺寸）；`DrawLayer` 携 `aux_key` + `matrix_idx`（放置矩阵）+ `composite_scale`（层录制缩放）。整体失效由**全局层代际（epoch）**承载：消费端层存储整体丢弃或 `DrawLayer` 未命中时 bump 一次，全部控件下帧整体重录 `BeginLayer`——单帧缺口自愈，不逐帧抖动。

**`SoftwareRhi` 层仿真**（软件回退下语义对齐）：`BeginLayer` 起把后续命令缓冲进捕获栈（嵌套层成栈），`EndLayer` 触发离屏定稿——子树命令离屏重放为层位图，以层键存入**进程级全局层存储**（GPU 录制的 DL 回退软件回放时逐帧构造临时 `SoftwareRhi`，回退帧与离屏渲染共用一份存储，干净帧 `DrawLayer` 才能跨帧命中）；容量上限 64 条，超限清空并 bump epoch。`DrawLayer` 未命中时跳过本帧并 bump epoch（告警键级去重），下帧由控件重录补齐。

> **池下标是录制方契约**：`DrawCmd` 的 `str_idx` / `font_idx` / `col_idx` / `flt_idx` / `image_idx` / `matrix_idx` / `pt_idx`（`Polyline` 点集）由 `Painter::record*` 生成，回放侧**只解析、不构造**；`DisplayList` 的 `string_at` / `colors_at` / `floats_at` / `font_at` / `image_at` / `matrix_at` / `points_at` 只读访问器即为此提供。
>
> **标量槽位**：`DrawCmd` 的 `f0..f3` 按命令语义取用（`Sector` 占满四槽：外半径 / 内半径 / 起角 / 止角），新增原语优先复用既有槽位，确需扩展时才加槽（+4B/命令）。
>
> **`CmdKind::Composite` 的例外**：离屏合成在录制态**必须**录制为命令（见 §8.1 录制态不变量），但其像素来源是离屏缓冲快照（`Image`），故 `CmdData` 的 `image` / `matrix` 两字段专供它使用。

**终端语义单元格消费者 `TuiRhi`**（内部实现 `src/aurora/render/rhi/tui_rhi.{h,cpp}`，不新增公共头）：同时实现 `RhiBackend` 与 `RhiFrameSink`，把同一 `DisplayList` 栅格化为 `cols × rows` 单元格（字符 + 前景色 + 背景色）。`begin_frame(设备宽, 设备高, scale)` 按 `设备宽 / 格宽 × 设备高 / 格高` 建网格并清零；`FillRect` 填背景色、`ClearRect` 恢复默认空格、`DrawRect` / `RoundedBorder` 落 `─│┌┐└┘`、`DrawText` 按 UTF-8 码点写真实字符（CJK / 全角占 2 格并以延续格标记；`text_cell_px > 0` 时按固定推进量折算占格数）、`PushClip` / `PushClipRounded` / `PopClip` 维护格位裁剪栈；线性 / 径向 / 边框渐变取首色标纯色近似。图像 / 阴影 / 模糊 / 折射 / 噪声 / 线 / 多边形 / 扇形 / 椭圆 / 层捕获 / 合成等未支持命令**跳过并按 kind 恰记一次 WARN**；`RhiCapabilities` 各效果位如实报 false（`gpu` 恒 false）。网格只读访问口供 `TuiSurface` 差分刷新与 `utest_tui_rhi` 逐格断言。

### 8.7 GPU GL 栅格后端（GpuGlRhi）

定义于 `render/rhi/gpu_gl_rhi.h`，实现 `src/aurora/render/gpu/gpu_gl_rhi.cpp`；同时实现 `RhiBackend`（§8.6 命令消费）与 `RhiFrameSink`（帧调度，`render/rhi/rhi_frame_sink.h`）。随 `AURORA_BACKEND_GLFW` 恒编入、无独立开关（见 [`BUILD_OPTIONS.md`](../BUILD_OPTIONS.md#3-aurora_backend_后端开关-feature-宏) §3）。

**职责切分**：GL 上下文创建与 swapBuffers 呈现归所在 Surface（GLFW）；本类只做「DisplayList → GL 批渲染」。GL 函数表 `GLFn` 由 `load_gl(proc)` 经加载回调逐名装载（如 `glfwGetProcAddress`），**自写最小 loader，无 GLAD/gl3w 三方依赖**；公共头不含任何 GL 原生头（类型以 `GLenum_` 等同宽别名承载）。本类与 `load_gl` / `GLFn` **恒编译进库**（不裁切于 feature 宏）：宏只控制 `GlfwSurface` 是否接线 GPU 模式，未开启时本类同样可显式装配（供测试桩与自定义 Surface）。

**帧调度契约（`RhiFrameSink`）**：`Window::present_root` 在 GPU 路径按序 `begin_frame(设备宽, 设备高, scale)` → `replay(sink.backend())` → `end_frame`，随后 `Surface::present()` 完成 swap。GPU 路径恒全量重绘（`begin_frame` 重置零基底并复位裁剪/alpha 态）；`end_frame` 完成 flush + blit 到默认帧缓冲——resolve 纹理仍新鲜（本帧效果 pass 已 resolve 且其后无新绘制）时直接从它上屏，否则 MSAA 直 blit（省一次无人消费的中间 resolve；`read_pixels` 按需补做）。`begin_frame` 返回 false = 后端不可用，调用方本帧回退软件路径，此后视该后端永久失效（`valid()` 转 false）。

**批渲染模型**：`submit` 只做「命令 → 顶点/状态」翻译（不触 GL），GL 调用集中在批 flush 与 `end_frame`。批切分**保序不重排**：管线（Solid/Border/Grad/Image/Text/Shadow）、裁剪态、混合态、纹理任一变化即断批；全局 alpha 烘焙进顶点色不断批。索引缓冲 quad 复用、顶点 `pos2f + uv2f + color4ub`（20 字节）。`FrameStats{draw_calls, vertices, skipped_cmds}` 供诊断与测试断言。

**语义同源承诺**（与软件路径逐公式对齐，非视觉近似）：

| 命令族 | GPU 实现 |
|:---|:---|
| 几何 / 状态 / 裁剪 | 矩形与圆角裁剪统一走 shader 内 SDF alpha（不用 scissor、不 discard），栈顶 = 各层矩形交集（与 `Painter::push_clip` 交叠语义一致） |
| LinearGradient / RadialGradient | 256×1 LUT 纹理采样，LUT 内容复现软件 `sample_gradient` 的取值语义；渐变几何参数属批 key，同 LUT 可合批 |
| DrawImage | 上传时预乘 alpha（PMA），混合 `ONE / ONE_MINUS_SRC_ALPHA`，双线性采样（在 PMA 空间插值，与 §9.1 同理）；纹理按 `Image::content_hash()` 惰性摘要 + 维度缓存（`DisplayList::add_image` 的常量重载预热可复用源对象，逐帧拷贝零重算；移动版的临时离屏缓冲不预热，摘要由上传首次取用时求值，值不变；直接改写 `pixels` 后须 `invalidate_content_hash()`） |
| Composite | 仿射矩阵直烘四角顶点（uv = 源逻辑角点归一化），NEAREST 逐像素 floor 取样同软件 `composite_pixels`；空像素 / 维度非法 / 缓冲不足与软件同形跳过 |
| DrawText | 光栅化**复用软件 `GlyphAtlas`**（经字形发射桥 `emit_text_glyphs`——shaping / 行切分 / 基线 snap / 间距推进与 `FontEngine::draw_text` 单一代码路径），GPU 侧**多页**架式打包图集：灰度页为 A8（R8）、彩色页为 RGBA8，两池独立（见 §8.2）。灰度页 1024² 满页开新页，页数达 8 后 LRU 页淘汰（清槽位、复用纹理，淘汰前 flush）；彩色页以 16 MB 字节预算封顶（1024² 常规页 / 2048² 超大专用页），放入新页超预算按 LRU 淘汰最旧彩色页至预算内；超大字形开 ≤ 2048² 专用页，放不下放弃。`tex_sub_image_2d` 槽位增量上传，槽位携带页纹理与预归一化 uv（跨页文本自然断批）；彩色条目原始 BGRA 字节零重排直传，`TextColor` 片元 `.bgra` swizzle + 仅取 `v_color.a` + PMA 混合；LCD 子像素模式不进 GPU（一律灰度）。页边长可经 `set_glyph_page_size` 注入（测试覆盖翻页/淘汰路径） |
| Shadow | 单 quad 覆盖扩展区（外扩 `blur × 2`），shader 内到阴影矩形欧氏距离线性衰减 `max(0, 1 − dist/blur)`，与软件 `draw_shadow` 衰减因子同构；`blur ≤ 0` 硬阴影退化为 Solid 实心 quad |
| ShadowSDF | 圆角盒 SDF（设备像素）单 quad：外阴影 `d > 0` 线性衰减、`d ≤ 0` 走 `saturate(0.5 − d)` 填充 AA；内阴影仅 `d < 0` 生效并随深度变淡；`blur ≤ 0` 退化为圆角填充；`spread` 在翻译期烘进盒尺寸，quad 外扩 `2 × blur`（软档）或 1px（硬边） |
| BorderGradient | 环带覆盖同 Border（线性羽化 `saturate(t/2 + 0.5 − abs(d + t/2))`），源色按 `angle_deg` 投影轴在盒内取 LUT；非法渐变形态（色标 < 2 / 停靠数不等）回落 Border 纯色管线 |
| Ellipse / EllipseStroke | 归一化半径近似 SDF（设备像素），填充 `saturate(0.5 − d)`、描边 `saturate(t/2 + 0.5 − abs(d))`；外接 quad 按 `max(rx, ry) + t/2 + 1px` 取域 |
| BlurRegion | 两遍分离 box blur（水平 → 垂直）经 resolve → temp FBO ping-pong，tap 钳制在区域内；半径 `max(1, trunc(radius × scale))`、区域 floor/ceil + 画布钳制与软件同形；`radius ≤ 0` 直接跳过 |
| BlendRegion / MaskRegion | 单 pass 采样 resolve 纹理直写回 MSAA（直写替换，混合禁用）；Blend 八模式枚举序与 shader `u_mode` 分支一一对应，Mask 三种渐变因子按区域内像素索引计算；`strength` 截断 `[0,1]`、`≤ 0` 跳过与软件同形 |

**效果 pass 机制**：已绘内容位于 MSAA 渲染缓冲（不可采样），效果命令前先把 MSAA resolve 成纹理（`msaa_dirty` 门控：同帧连续效果只在内容变化后重新 blit）。纹理缓存（渐变 LUT / 图像纹理）溢出淘汰前先 flush 当前批——待提交批可能仍引用将被删除的纹理（与字形图集满页 flush 同因）。

**GPU 层缓存（`cache_layer` 对齐，见 §8.6 层命令三件套）**：`BeginLayer` 把绘制重定向到 FBO 常驻层纹理（直色 RGBA，与画布同构；层键缺席或尺寸变化才重建，重建前先 flush 待提交批），随后清空层内裁剪栈（层局部坐标，全局 alpha 保持）；`EndLayer` 定稿并恢复 MSAA 目标与状态；`DrawLayer` 走 Image 管线合成——NEAREST 逐像素取样与软件 `composite_pixels` 同语义、放置矩阵直烘四角顶点、非 PMA 直色混合。层内效果命令（Blur/Blend/Mask）经**惰性分配的 aux 采样拷贝**（aux FBO + 纹理）读取层内容，不污染主画布；尺寸变化时 aux 一并重建。`DrawLayer` 未命中常驻层纹理（后端重建等冷存储）时告警（键级一次性）+ bump 全局 epoch + 本帧跳过，下帧控件重录自愈。干净帧子树零重栅：仅一条 `DrawLayer` 合成。

**流式纹理常驻槽**：`RhiBackend` 流式接口（§8.6）的 GL 落地——`stream_key` 寻址**固定纹理槽**，同键跨帧复用（不重建 storage，尺寸变化才重定义），`stream_version` 变化触发**增量 sub-upload**（`UNPACK_ROW_LENGTH` 承载跨距行、脏矩形区域上传、PMA 预乘下沉到上传时），逐帧视频 / 大图更新免全量重传与逐帧新建纹理。防御性 no-op：句柄 0 / 空指针 / 零尺寸 / 越界脏矩形；`release_stream_image` flush 后删除纹理（重复释放无害）。`DrawImage` 命令路径同样感知 `Image::stream_key`（非 0 时绕过 `content_hash` 纹理缓存直走流式槽，与显式流式 API 共用同一槽表）。

**能力位与原生表面导入（后端无关契约）**：`capabilities()` 返回 `RhiCapabilities{gpu, native_surface_import, compute}`——GL 3.3 core 下 `gpu = true`、`compute = false`（无 compute 内部加速路径）、`native_surface_import = false`。`import_native_surface(frame)` 为平台原生 GPU 表面零拷贝导入的**契约位**（供 D3D11 / Metal 互操作后端未来兑现）：GL 侧恒不支持，warn-once 后返回 0（0 = 不可用哨兵），不抛异常、不破坏帧状态。

**初始化失败链**（函数表缺项 / GL 版本不足 / 着色器链接失败 / GL 错误）→ `valid()` 为 false，调用方整体回退软件路径，**不做逐命令混合**。`Surface::gpu_backend()` 非空时其 `name()` 恒为 `"gpu-gl"`；首帧初始化失败时 Window 内部永久回退软件路径（`gpu_backend()` 仍可能非空——契约只断言「非空即 `gpu-gl`」）。`read_pixels()` 提供当前帧内容读回（诊断 / 快照用）：懒 resolve——调用时按需补 MSAA→resolve blit；调用窗口为 `end_frame` 之后、下一次 `begin_frame` 之前；GLFW 侧 `data()` 在 DEBUG 下经此懒读回（无消费者时零 GPU→CPU 读回成本，Release 恒空）。

**测试**：`utest_gpu_gl_rhi` 以 fake GL 驱动桩（全量填充 `GLFn` + 调用记录）覆盖帧生命周期 / 各管线批切分 / 渐变 LUT 内容 / PMA 上传 / 字形图集子上传 / 效果 ping-pong 序 / 初始化失败链 / 能力位与流式拒绝 / 流式槽版本门控子上传 / 流式公共 API 契约（复用 / 跨距 / 防御 no-op）/ 层缓存生命周期与 miss 自愈；`utest_gpu_layers` 覆盖层键唯一性与 epoch 单调、`NativeSurfaceFrame` 契约、`Painter` 层命令录制与 `SoftwareRhi` 层仿真（roundtrip 逐位一致 / miss 跳过 + bump / 跨实例共享存储）；`itest_gpu_layer_cache` 覆盖控件级首帧层录制 / 干净帧仅 `DrawLayer` / 失效重录且像素与直绘一致 / epoch 推进整体失效 / miss 自愈闭环 / 尺寸变化重录；`itest_gpu_gl_smoke` 在真实 GLFW 窗口验证 GPU 模式呈现与后端身份契约（无显示环境自动 SKIP）。

### 8.8 GPU wgpu 栅格后端（WgpuRhi）与 WgpuWin32Surface

跨平台 GPU 主力路径：同一套 WGSL 管线经 **wgpu-native**（Rust，gfx-rs v29，`third_party/wgpu-native/` 源码 vendored、保持上游原样）覆盖 Vulkan / D3D12 / Metal / GLES，由 cargo 构建为静态库链入（开关 `AURORA_BACKEND_GPU_WGPU`，默认 OFF，工具链要求见 [`BUILD_OPTIONS.md`](../BUILD_OPTIONS.md#38-wgpu-gpu-栅格后端cargo-源码构建--rust-工具链探测) §3.8）。类声明以 `#ifdef AURORA_BACKEND_GPU_WGPU` 整体门控（区别于 `GpuGlRhi` 的恒编译口径）——特性关闭时头不导出声明、库内无实现 TU。公共头 pimpl 隔离，`webgpu.h` / `wgpu.h` 不外泄。

**WgpuRhi**（`render/rhi/wgpu_rhi.h` + `src/aurora/render/gpu/wgpu_rhi.cpp`）：`RhiBackend` + `RhiFrameSink` 双实现，命令语义、批切分与裁剪/混合口径以 §8.6/§8.7 为同源参照——shader 内 SDF 裁剪、256×1 LUT 渐变、PMA 图像上传、字形复用软件 `GlyphAtlas`（`emit_text_glyphs` 单一代码路径）、GPU 层缓存与流式纹理常驻槽齐备。装配选项 `WgpuRhiOptions{backend, native_window, native_display, offscreen_width/height, vsync}`：`native_window = nullptr` 为**离屏模式**（渲染目标内部纹理，`read_pixels` 可全帧读回，测试/探针通道）；宿主模式接 Win32 HWND、X11（`WGPUSurfaceSourceXlibWindow`，`native_window` 为 XID `Window` 全宽装入 void*，须同时给 `native_display` = `Display*`）与 Wayland（`WGPUSurfaceSourceWaylandSurface`，`native_display` = `wl_display*`、`native_window` = `wl_surface*` 双 void* 直传）；Linux 两协议句柄无法自述归属，由 `WgpuRhiOptions::linux_host{X11|Wayland}` 判别（默认 X11）。`backend` 默认 `Auto`（Windows 偏好 D3D12 → Vulkan → GLES），运行期实测以 `backend up (<api>, surface=host|offscreen)` 日志申报。初始化失败（无 adapter / device 申请失败）→ `valid()` false，调用方整体回退软件路径，不做逐命令混合。与 GL 的读回窗口差异：wgpu `read_pixels` 仅离屏模式提供且必须在 `end_frame`（GPU 提交 + 读回映射登记）之后、下一次 `begin_frame` 之前调用。读回是**单帧深度**的通道：帧尾登记一次拷贝、`read_pixels` 取走即解除映射，故「连帧提交、只消费末帧」（吞吐基准、批尾排空）是合法用法——上一帧未被消费的待 map 由下一次 `begin_frame` 退役（等映射就绪后 `Unmap`，再登记本帧拷贝）。`set_readback_enabled(false)` 整体关闭帧尾拷贝与映射登记（关闭期间 `read_pixels` 恒返回 false），用于**连帧提交而不逐帧读回**的测量场合；重新打开后自**下一帧**起恢复。真窗口（swapchain）模式本就不登记读回，该开关无作用。能力位 `gpu = true`、`compute` 随所选后端（GLES 为 false）——true 时已有实路径：静态大图（`stream_key = 0`、边长 ≥ 4）首用时由 `cs_mip` compute shader 逐级生成整条 mip 链（2×2 box 均值、边缘钳位），`DrawImage` 缩小绘制走三线性 mip 采样，降采样不再走样（画质对软件/GL 的 lod0 双线性是**已接受偏差**：后两者缩小即混叠）；`compute = false`（GLES 兜底）或 compute 管线构建失败时能力位如实回落 false，纹理退回单级 + lod0 采样，行为与本切片之前一致。流式槽与层纹理恒单级（逐帧重传内容与 mip 语义冲突）。`compute = true` 时**区域效果三命令（`BlurRegion`/`BlendRegion`/`MaskRegion`）走 compute 实路径**：`cs_blur` 两趟可分离 dispatch（H：canvas→alt、V：alt→canvas 直写 storage 纹理，免片元路 B 段的 MSAA 往返），`cs_blend`/`cs_mask` 单趟 dispatch 写 alt 后 `CopyTextureToTexture` 区域拷回；画布路与层路同构（层附着替代 canvas 附着）。WGSL 内核与片元兜底（`fs_blur`/`fs_blend`/`fs_mask`）经 `blur_tap`/`blend_rgb`/`mask_base` 辅助函数**单一来源**，核内在整数域（255 格点）累加并以**整数除法**求均值——部分驱动的 f32 除法降解为倒数乘，`floor(3v / f32(2r+1))` 在整除点丢 1 LSB（实测每趟 −1，连 alpha 255 也衰减），而整数除法是精确截断，经 unorm8 RN 存储吸收末 ulp 后与 CPU 整数参照**逐位一致**（`utest_wgpu_rhi.wgpu_compute_region_effects_match_cpu_reference` 锁定）；片元兜底路保持原浮点式（GLES 端无此退化路径，且该路本就有 MSAA 采样残差、由 golden 容差带覆盖）。**层合成（`DrawLayer`）维持片元路**，compute 能力位不为其兑现：画布是 MSAA 批式累加目标，compute 读-改-写需逐层整幅 resolve+load 往返并断掉合批，非收益方向。两路的诊断开关 `WgpuRhi::set_compute_effects_enabled(bool)`（默认 `true`）把三效果族（画布路+层路）整体强制回片元兜底路（`cs_mip` 不受影响），供基准对比与两路行为差异诊断：`bench_gpu` 场景六即以该开关量两路帧成本，Windows/Vulkan 本机实测（512×512 整幅效果三连 ×128 帧，3 次运行区间）compute 相对片元路**提交口径 1.48–1.72 倍、端到端 1.48–1.88 倍**——差额除 GPU 侧执行外还含片元路每次效果额外的离屏 render pass/绑定组装配的 CPU 提交成本。`native_surface_import` 恒 false——wgpu-native v29 C API 无外部共享纹理导入入口，`import_native_surface` 与 GL 同款 warn-once 返回 0（兑现路径随上游 C API 扩展）。批顶点为无索引三角列（单 fill quad = 6 顶点，与 GL 索引 quad 的 4 顶点计数不同形）。

**WgpuWin32Surface**（`window/wgpu_win32_surface.h`，门控 `AURORA_BACKEND_GPU_WGPU ∧ AURORA_BACKEND_WIN32`）：复用 `Win32Host` 宿主（消息泵 / 事件翻译 / DPI / 光标 / IME / UIA 桥与 `Win32Surface` / `D3D11Surface` 同款转发），`Surface::gpu_backend()` 返回嵌套 `Sink` 适配器（`name()` 恒 `"gpu-wgpu"`，逻辑 dp × scale → 设备像素后转发 `WgpuRhi::begin_frame`）。帧序：`present_gpu_frame` 走 begin→replay→end（`end_frame` 内完成 submit + `wgpuSurfacePresent`，`present()` 对 GPU 帧为 no-op）；GPU 初始化或首帧失败后**永久回退** GDI `SetDIBitsToDevice` 上传路径（`gpu_active()` 为诊断读口）。`WgpuOptions{vsync}` + 专属工厂 `create_window(WgpuOptions)`（构造期 adapter/HWND 不可得即返回错误）；`Win32Options.renderer = GpuWgpu` 为**强制路由**——不可用报 `renderer-unavailable`，不静默降级，`Auto` 偏好的优先序不含它。

**WgpuX11Surface**（`window/wgpu_x11_surface.h`，门控 `AURORA_BACKEND_GPU_WGPU ∧ AURORA_BACKEND_X11`，Linux）：与 `WgpuWin32Surface` 同族、同帧调度契约（同一 `Sink` 适配器口径、`name()` 恒 `"gpu-wgpu"`、失败分层与 `gpu_active()` 读口一致），差别在宿主实现方式——**组合**内嵌 `X11Surface`（窗口创建 / 事件泵 / 光标 / 标题 / 几何全走它，本类不含任何 Xlib 调用，句柄经 `X11Surface::native_display()` / `native_handle()` 以 void* 同源取得后 `reinterpret_cast`），而非像 Win32 版那样共享宿主类；软件回退 = `present()` 委托内嵌 `X11Surface::present()`（XPutImage）。`create_window(WgpuOptions)` 在 Linux（X11 宏开启时）即产此类；`X11Options.renderer = GpuWgpu` 同款强制路由。与 Win32 版差异如实申报：X11 侧无 per-monitor DPI 回调、无 UIA / IMM32 等价物（`X11Surface` 本就未覆写这些扩展点）。

**WgpuWaylandSurface**（`window/wgpu_wayland_surface.h`，门控 `AURORA_BACKEND_GPU_WGPU ∧ AURORA_BACKEND_WAYLAND`，Linux）：与 `WgpuX11Surface` 同构的**组合**宿主——内嵌 `WaylandSurface`（窗口壳 / 事件泵 / xkb 输入 / CSD / 几何全走它，本类零 wayland-client 调用，句柄经 `WaylandSurface::native_display()` / `native_handle()` 同源取得并以 `linux_host = Wayland` 装配），GPU 端经 `WGPUSurfaceSourceWaylandSurface` swapchain present 直渲同一 `wl_surface`；软件回退 = `present()` 委托内嵌 `WaylandSurface::present()`（wl_shm）。`wl_surface` 在 wgpu 接线前已被 `xdg_toplevel.configure` 定型（内嵌宿主构造阻塞等齐首个 configure），无「未配置即提交」窗口。路由：`WaylandOptions.renderer = GpuWgpu` 强制路由（同款不静默降级）；`create_native_window` 对 `GpuWgpu` 偏好**运行期按会话择宿主**——有 `WAYLAND_DISPLAY` 走 Wayland 工厂，否则 X11（与软件路径的会话选择同序）。与 X11 版差异如实申报：① 无 `capture_window`（Wayland 协议无抓屏原语，内嵌宿主同样未覆写，基类默认报 disabled 即最终行为）；② GPU 帧**含自绘 CSD 装饰（两层）**：`Sink::begin_frame` 在 `rhi.begin_frame` 成功后先经内嵌宿主 `WaylandSurface::record_client_decoration_underlay(dl)` 把**窗口阴影**录进独立 DL 回放（app 内容之下；swapchain 以透明色 `{0,0,0,0}` 清除、`alphaMode=Auto`，Shadow 管线写真 alpha，margin 环得以与软件路径同形透显），随后才回放 app 帧 DL；`Sink::end_frame` 再经 `WaylandSurface::record_client_decoration(dl)` 把**标题栏 overlay** 录进当帧 DL 回放（app 内容之上、同一 swapchain 帧），不再有「swapchain 不 commit 软件缓冲 → 自绘标题栏消失」的降级观感；两层装饰光栅实现单一来源为 `csd::paint_window_shadow` / `csd::paint_title_bar`（`window/detail/title_bar_painter.h`），软件路径（`Impl::draw_decoration` + `compose_shadow_margins_bgra`）与 GPU 录制路径同源于 `csd_geometry.h` 的视觉参数，两路径逐位一致由 `utest_title_bar_painter` 的「直绘 vs 录制回放」全画布字节比对、BGRA 字由 `utest_csd_shadow_compose` 锁死；录制用宿主内独立 `Painter`（app 帧正在录制时嵌套会污染帧 DL）；投影的**厚度 / 基色 / 模糊半径**自窗框样式可配后（`WindowFrameStyle`，折算规则 `csd::frame_margin_dp` / `csd::frame_blur_dp`）仍由两条路径同源消费折算后的值——任何新增视觉参数必须两路共用，单路私改即破坏双路逐位一致（见 [`07-environment-modifier.md`](07-environment-modifier.md#42-titlebar) §4.2），阴影塌缩（SSD 合成器 / Frameless / Maximized / FullScreen / tiled）时 underlay 录制返回 false，无标题栏时 overlay 返回 false，均不触传入的 DL。回退与合成观测口：三宿主统一提供 `software_present_count()`（GPU 生效期间经软件路径上屏的帧数，非零即「app 帧绕过 GPU 通道」= 白闪签名）与 Wayland 版额外的 `decoration_replay_count()`（装饰回放进 GPU 帧的帧数；SSD 合成器恒 0，CSD 兜底合成器逐帧递增）。

**WgpuMacOSSurface**（`window/wgpu_macos_surface.h`，门控 `AURORA_BACKEND_GPU_WGPU ∧ AURORA_BACKEND_MACOS`，Apple）：与前两版同构的**组合**宿主——内嵌 `MacOSSurface`（窗口壳 / AppKit 事件泵 / `NSTextInputClient` IME / 光标 / 几何全走它，本类零 AppKit 调用，句柄经 `MacOSSurface::native_handle()` / `content_view()` 以 void* 同源取得）。上屏装配与 Linux 版不同：**不换**宿主内容视图的层（软件路径 `drawRect:` + CGImage 原样保留），而是在内容视图上挂一个 `layerClass = CAMetalLayer` 的专用 Metal 子视图（`wantsLayer`、`hitTest:` 返回 nil 事件穿透给宿主、autoresizing 随父视图缩放），层指针交 `WgpuRhi` 的 `WGPUSurfaceSourceMetalLayer` 做 swapchain present；GPU 帧走同一 `Sink` 适配器口径（`name()` 恒 `"gpu-wgpu"`、逻辑 dp × scale → 设备像素），`end_frame` 内 submit + present，`present()` 对 GPU 帧为 no-op。软件回退 = `present()` 委托内嵌 `MacOSSurface::present()`（CGImage），GPU 初始化或运行期失效即隐藏金属子视图（`set_metal_view_hidden`，软件路径无感接管）并永久回落（`gpu_active()` 为诊断读口）。路由：`MacOSOptions.renderer = GpuWgpu` 强制路由（不可用报 `renderer-unavailable` 不静默降级）；`create_window(WgpuOptions)` 宿主编译期择一序扩为 Win32 → X11 → **macOS** → Wayland。与 Linux 版差异如实申报：① macOS 无 CSD 概念（原生标题栏），无装饰回放层；② GPU 生效期间 CPU 侧无帧内容——这是 **wgpu 家族四端共性边界**（Win32 / X11 / Wayland / macOS 的 GPU 模式统一无 CPU 帧读回），`data()` 返回 nullptr、`capture_window` 抓不到专用 Metal 层内容（走宿主 `cacheDisplayInRect` 同样不含子视图像素），如实申报非缺陷；真机接线由 `aurora_verify_macos_wgpu` 探针（离屏 `WgpuRhi` 读回 + 真窗口多帧 present / `set_size` / `gpu_active()` / `software_present_count()` / `data()==nullptr` 断言）覆盖；透明 + wgpu 未申报支持亦为 wgpu 家族同口径；③ Retina 下 Metal 层以设备像素呈现、由 `contentsScale` 对齐 `backingScaleFactor`，无软件路径的 1:1 假设依赖。

**运行时契约注意**（wgpu-native v29）：`wgpuBufferGetMapState` / `wgpuInstanceWaitAny` 为未实现桩（panic=abort），映射状态自跟踪；`bufferMapAsync` 必须在 `queueSubmit` 之后登记（提交前登记映射触发 Validation panic）；`wgpuSurfaceGetCurrentTexture` 取回 surfaces 纹理须持有到 submit + present 之后再释放（提前释放 → Validation panic）；Win32 surface 描述符必须携带真实 HINSTANCE（NULL 使 `wgpuSurfaceGetCapabilities` 返回 Error）；Xlib surface 描述符要求 `display` 与 `window`（XID）同源且 XID 以 `uint64_t` 全宽传递（上游 conv.rs 将 screen 固定为 0，单屏环境无碍）；`WGPUTextureViewDescriptor` 的 `arrayLayerCount` 零初始化即 invalid（C FFI 侧 panic 不可 unwind，非可恢复错误），显式单层须写 `1`；compute pass 只能录在**无开场 render pass** 的 encoder 上（mip 生成前须 `flush_batch` + `close_pass`，录完 `ensure_target_pass` 重开）；离屏读回的映射生命周期：帧尾拷贝的 `bufferMapAsync` **提交之后**登记，且同一 `readback` 缓冲在上一份映射解除前不得再次录拷贝（否则 `wgpuQueueSubmit` Validation 错误经 C FFI 冒出来即 Rust panic，非可 unwind 错误 → 进程 abort），故 `begin_frame` 先退役待 map、`end_frame` 仅在 `!map_armed` 时登记。等待映射就绪只能用 `wgpuInstanceProcessEvents` + 睡眠轮询（v29 的 `wgpuInstanceWaitAny` 是未实现桩），睡眠粒度受平台时钟量子影响（Windows 实测一次 `sleep_for(1ms)` ≈ 一整个量子）——**每帧一次 `read_pixels` 的测量口径会把所有 wgpu 场景压到同一个地板值**，吞吐对比必须走「连帧提交 + 批尾一次排空」（见 `tools/bench/bench_gpu.cpp` 场景三/四/五/六）。

**测试**：`utest_title_bar_painter` 锁定 CSD 装饰光栅单一实现（`src/aurora/window/detail/title_bar_painter.cpp`）——「Painter 直绘」与「`record` → `replay` 回放」两路径全画布字节逐位相同（三套视觉语言各一例，状态携带图标 + 标题 + hover 使 DrawImage/DrawText/RoundedRect/DrawLine 全部参与）、门控态（无装饰/全屏未revealed）不出像素、Adwaita hover 圆底与关闭红、Windows 整高矩形 hover、Mac 交通灯无需 hover、非激活调色与隐藏槽位位移；`utest_wgpu_rhi` 离屏真实设备通路（无 adapter 自动 SKIP）——占位构造契约 / 帧生命周期与精确像素（裁剪内外 / ClearRect 基底 / 逐帧统计复位 / 尺寸变化）/ 流式槽键稳定与 `import_native_surface` 不兑现契约 / compute mip 链（64×64 逐纹素棋盘 4× 降采样整块为均值色、1:1 绘制仍端点色，GLES 无 compute 端 SKIP）/ compute 区域效果（blur/blend/mask 各自单效果帧与 CPU 整数域参照逐像素对照——blur 两端整型运算精确零容差、blend/mask ±1.5（unorm8 量化 vs double 参照）、区外 untouched、`skipped_cmds == 0`，GLES 无 compute 端 SKIP）/ 读回通道开关与连帧 submit（连帧不逐帧消费 `read_pixels` 不踩「缓冲仍映射」验证错误、末帧色可读，关闭期 `read_pixels` 拒绝、重开后下一帧恢复）/ 装饰 DL 叠加内容帧回放的读回像素与软件直绘同点位吻合；`itest_wgpu_present` 真实宿主窗口（Win32 / X11 / Wayland / macOS，宿主别名随编译择一）三帧不回退 + `GpuWgpu` 强制路由与 `Auto` 不受影响 + `software_present_count()` 恒 0（含开窗初期 map/configure 系统重绘突发），另有 `wayland_host_gpu_routing_and_frames` 用例不经别名直达 `WgpuWaylandSurface`（X11/Wayland 并开构建也验到 Wayland 宿主；`AURORA_BACKEND_WAYLAND` 未开启时 SKIP 桩）并锁 `decoration_replay_count()` 的 SSD/CSD 两态口径，`wayland_csd_decoration_replays_into_gpu_frame` 再按规格 §4.1 强制 `DecorationPolicy::ClientSide`（合成器提供 SSD 也自绘），把该实路径从「两态口径」变成确定断言——`content_inset().top > 0` 佐证 CSD 真生效、逐帧 `decoration_replay_count()` 增量 ≥ 出帧数、`software_present_count()` 仍恒 0，故 Weston 这类 SSD 合成器下也能拿到「装饰合成进 GPU 帧」的机器判据（无桌面会话或无 adapter SKIP）。**GPU 容差 golden 层**由 `itest_wgpu_golden`（wgpu 侧）与 `itest_gl_golden`（GL 侧，需 `AURORA_BACKEND_GLFW` 配置，否则落 skip 桩）共同承担（`golden::compare_gpu_tolerance`，判据词汇见 §8.4.2）：几何 AA（`painter_polyline` / `painter_sector`）、文本字形（`golden_basic_column`）、复合控件图表（`chart_bar`）、材质效果颜色矩阵（`material_color_matrix`）、噪声（`material_noise`）、背景滤镜（`material_backdrop_filter`）与折射（`material_refraction`）四场景（四者 GL 离屏均实测 0 px、预算 64）、形状阴影（`material_shadow_sdf`）、渐变描边（`material_border_gradient`）与椭圆族（`material_ellipse`）共十一场景经 `tests/support/gpu_golden_scenes.h` 单一来源提供，两侧共用同一批场景与同一张**软件 SSOT 基线 PNG**——同一 DisplayList 经离屏后端重放读回（`WgpuRhi` 直驱离屏；GL 侧经隐形 GLFW 窗口取 3.3 core 上下文，`GpuGlRhi` 的 MSAA/resolve 帧缓冲自持、不触默认帧缓冲，故窗口不参与渲染；GL 读回自底向上行序由共享帧装配翻转归一），与基线按逐场景申报的容差带（tol 48 + 场景预算）比对。实测漂移四值两侧同值到个位（Windows 与 WSLg 亦同值，预算取实测 ≈2.3×）：两条 GPU 实路径吃同一份 Painter 三角化顶点与规范化的 4× 多重采样位，对软件参考点的残差是同一个确定性量；差异像素 >0 本身即证明未静默回退软件路径。容差带仍按后端各自申报、不共享常量（某侧换 AA 方案时只有该侧重校准），GPU 输出永不回写基线，软件侧零漂移仍由各同名 utest 逐位红线守门。逐位 golden 红线仍唯一属软件路径：GPU 后端不做逐位 golden（跨驱动 AA/采样不可复现，与 GL 路径同口径），真机验收由探针 `aurora_verify_win32_wgpu` / `aurora_verify_x11_wgpu` / `aurora_verify_wayland_wgpu` / `aurora_verify_macos_wgpu`（`tools/verify/`，不进 CTest）覆盖：宿主装配 / 能力契约 / 流式逐版本像素 / 层缓存跨帧持久性 / compute mip 采样 / compute 区域效果三命令 / 多帧上屏 **26 项**（`check()` 实际执行数，WSLg/Windows 实测 `[PASS]` 行数为准；X11 版另加 XGetImage 截图落盘物证共 **27 项**；Wayland 版无截图项、另加软件上屏帧数恒 0 与 CSD 装饰回放两态口径共 **28 项**，并以 `--interactive` 人工目视核对装饰像素与还原过程无白闪）+ `--interactive` 人工目视段。

### 8.9 无障碍桥扩展点（Surface）

`Surface` 上另有**两个**无障碍扩展点，均有默认空实现，故自定义后端不覆写即退化为「无无障碍桥」（源码兼容）：

| 方法 | 说明 |
|:---|:---|
| `accessibility_provider() const -> a11y::Provider*` | 虚方法，**基类默认返回 `nullptr`**；返回本窗口的无障碍桥。**只读、不构造**——桥是惰性构造的（首个平台查询到达才存在），故此处返回 `nullptr` 不等于「本后端不支持无障碍」。Win32 家族三路（`Win32Surface` / `D3D11Surface` / `WgpuWin32Surface`）都转发**同一个** `Win32Host` 宿主持有的桥实例，使 id → Widget* 映射不分裂 |
| `set_accessibility_root(Widget* root) -> void` | 每帧由 `Window::present_root` 在**布局与绘制完成之后**调用，注入语义树根。为何不直接调 `accessibility_provider()->set_root()`：桥惰性构造，首个查询到达时它才存在，此刻若还没有注入记录就无根可投影——根必须由**恒存在**的宿主承接，桥构造后由宿主补喂 |

`surface.h` 仅前向声明 `aurora::a11y::Provider` 与 `aurora::Widget`，完整定义在 `core/a11y_provider.h` / `widget/widget.h`，公共头零平台污染。语义树几何取自布局与绘制产物（`paint_bounds` 语义），故注入点必须在 `paint` 之后。桥抽象、重建模型与根的生命周期不变量见 [`../ARCHITECTURE.md`](../ARCHITECTURE.md#85-无障碍桥接platform-accessibility-bridge) §8.5。

> **真机验收（无头 CI 无法覆盖的部分）**：桥与 Windows 的接缝（`WM_GETOBJECT` 能否应答根对象、树能否 `Navigate`、属性是否有值、pattern 能否 QueryInterface 到）只能在本机真实窗口上证明。`tools/verify/win32_ua_live_probe.cpp` 以 **COM UIA 客户端**（`CUIAutomation8`，与 NVDA / Narrator 同路径）`ElementFromHandle` 取根，再用**控件视图**遍历器先序下钻，逐节点读属性与 pattern 并与期望表比对；`FrameworkId == "Aurora"` 用于把桥投影的元素与 UIA 默认 HWND provider 合成的非客户区（标题栏 / 系统菜单 / 最小化-最大化-关闭）区分开。验收范围与退出码语义见源文件头注释。

---

## 9 图像与媒体

### 9.1 图像

`image/image_codec.h` 提供图像编解码，能力由编译期开关 `AURORA_ENABLE_IMAGE_JPEG` / `AURORA_ENABLE_IMAGE_WEBP` / `AURORA_ENABLE_IMAGE_PNG` 控制（见 [`BUILD_OPTIONS.md`](../BUILD_OPTIONS.md)）。

**内置 SVG 子集**（注册名 `svg`，实现在 `src/aurora/core/image_svg.cpp`，零三方依赖；入口为经内容嗅探的 `Image::load` 与可指定目标尺寸的 `Image::load_svg(path, w, h)`）：

| 维度 | 契约 |
|:---|:---|
| 固有尺寸 | `viewBox` 优先（不足 4 个非负可解析数则回退），否则取根标签 `width`/`height`，皆缺为 64×64；文档单位 1:1 映射输出像素，故共享 `viewBox` 时只改 `width`/`height` 不改变光栅尺寸 |
| 形状 | `rect`（含 `rx`/`ry` 椭圆圆角，`rx` 夹到 `w/2`、`ry` 夹到 `h/2`，只给其一时另一轴取同值）、`circle`、`ellipse`、`line`、`polygon`、`polyline`、`path`；`path` 支持 `M/L/H/V/C/S/Q/T/A/Z`（`A`/`a` 按端点→中心参数化真椭圆弧展平，含半径越界修正与无分隔符 flags；曲线/弧段数随设备尺寸自适应，钳 [8,128]）；渐变、滤镜、`defs`、`text`、外部引用跳过而不报错，文档序即绘制序 |
| 分组 | `<g>` 上的 `fill` / `stroke` / `stroke-width` 向子元素继承（子元素缺省时取父链最近的表态值，`fill` 未在任何层级表态才回落黑）；`transform`（`translate` / `scale` / `rotate` / `matrix` / `skewX` / `skewY`）在 `<g>` 与叶子标签上均生效，按父链从左到右复合后再作用于形状；非单位矩阵下 `rect` / `circle` / `ellipse` 折成段数随设备尺寸自适应的多边形（圆角矩形保留圆角，四角各取四分之一椭圆；保留填充/描边，椭圆精确性让位于变换） |
| 填充与描边 | 六种形状的 `fill` 与 `stroke` 均生效，**描边压在填充之上**；`stroke-width` 缺省 1，描边以轮廓为中心、法向半宽 `max(0.5, stroke-width/2)`；`fill` 缺省黑（`line` 除外，它只由描边承载，缺省黑）；颜色取 `#rgb` / `#rrggbb` / 命名色 / `none` |
| 闭合语义 | `polygon` 的填充与描边都按闭合链；`polyline` 的填充按 SVG 规范视作闭合区域、描边只走**开链**（不绘首末点间的收口边） |
| 防御上限 | 单边输出尺寸 ≤ 8192、形状数 ≤ 4096（越界返回结构化错误）；单 path 展平点数 ≤ 65536（超出截断降级，不失败）——SVG 属不可信输入 |
| 边缘质量 | 光栅化自带自适应超采样抗锯齿：形状先经包围盒（含描边半宽外扩）快速拒绝，命中像素做中心 + 四角五点探针，一致即整像素取该类，分歧才细分 8×8 子采样（64 级覆盖率），覆盖率按命中占比以 source-over（直 alpha）混合；显示链路（`Painter::draw_image` 双线性采样）在此基础上进一步平滑缩放 |

`Painter::draw_image(const Image&, const Rect&)` 采用双线性采样，在 **premultiplied-alpha 空间插值**，避免半透明边缘暗边与光晕。

`Image::content_hash()`（`core/image.h`）提供像素内容的 FNV-1a 64 位惰性摘要：首次调用计算并缓存（const 访问经 mutable 落回本对象），拷贝携带缓存；GPU 纹理缓存等内容寻址消费方经此寻址，免除每帧全量哈希。**契约**：直接改写 `pixels` 后必须调用 `invalidate_content_hash()`，否则摘要过期、内容寻址消费方可能命中旧内容。**求值纪律**：摘要只服务 GPU 纹理寻址，纯软件栅格路径不得为它付无条件成本——`DisplayList::add_image(const Image &)` 预热可复用源对象（摊销逐帧拷贝），`add_image(Image &&)` 的临时离屏缓冲不预热、由上传首次取用时求值。

`Image` 另携**流式章**：`stream_key` / `stream_version`（均 0 = 非流式）。`stream_key != 0` 时 GPU 后端按键寻址固定纹理槽（不走 `content_hash` 缓存、不参与通用缓存淘汰），`stream_version` 变化即触发增量 sub-upload——视频 / 大图逐帧更新免全量重传（见 §8.7 流式纹理常驻槽）；软件路径不感知该章。

### 9.2 VideoPlayer

`VideoPlayer`（`media/video_player.h`）是视频播放控件，可子类化定制。

**播放控制**：`play()` / `pause()` / `toggle_play()` / `is_playing()` / `seek(microseconds)` / `seek_fraction(double)` / `position()` / `position_fraction()` / `duration()` / `set_volume(double)` / `set_muted(bool)` / `volume()` / `muted()`。

**数据源**：`set_source(shared_ptr<VideoSource>)` / `source()`；`set_fit(BoxFit)` / `fit()`。

**帧数据与 GPU 流式通道**：帧以 `VideoFrame`（`media/video_source.h`）承载——`image`（解码像素，原生表面路径可空）+ `native_surface`（平台原生 GPU 表面变体，None = CPU 路径）+ `pts`。播放器为每个实例惰性分配流式键：新帧到达时给 `Image` 盖 `stream_key` / `stream_version` 章，绘制随 `DrawImage` 命令进 GPU 流式常驻纹理槽（§8.7）——同键跨帧复用纹理、版本变化仅增量子上传，逐帧播放免全量重传；软件路径照常栅格，无额外成本。

**控件与回调**：`set_show_controls(bool)` / `show_controls()` / `set_controls(unique_ptr<Widget>)` / `set_on_tap(fn)` / `set_on_double_tap(fn)`。

**子类定制点**（均为 `virtual` 或 public，可在派生类覆盖）：

| 成员 | 说明 |
|:---|:---|
| `create_default_controls()` | `virtual`，返回默认控制条；在挂载期生效 |
| `current_frame()` | 读取当前帧 `const Image&` |
| `paint_frame(Painter&, const Rect&)` | 绘制当前帧 |
| `on_frame(const Image&)` | `virtual`，新帧到达 |
| `on_playback_tick(time_point)` | `virtual`，播放推进 |
| `on_tap()` / `on_double_tap()` | `virtual`，手势回调 |
| `on_pointer_event(MouseEvent&)` / `wants_click()` | 输入处理（public override） |

**信号**：`playing_signal()` / `progress_signal()` / `volume_signal()` / `muted_signal()` 返回对应只读句柄 `ReadOnlyState<bool>` / `ReadOnlyState<double>`；可经 `computed` 派生展示文本或直接交给只读属性（见 [`02-state.md`](02-state.md#2-能力选型与信号原语) §2）。

**播放时钟接线（两处必备门，缺一即画面恒停）**：

1. `VideoPlayer` 与 `VideoControls` 在构造期打开 `needs_gesture_tick_`——`Widget::tick` 在该门为假时
   直接早退，不开则 `play()` 之后 `on_playback_tick` 永不运行（画面停在当前帧、控制条读数停在 `0:00`）。
2. `play()` 自带一次重绘请求（`mark_needs_paint`）——事件驱动帧循环靠「本帧实际发生了渲染」维持节拍，
   静止画面处于空闲深睡，不踢这一帧则起播要等下一次无关失效（点击 / resize）才第一次推进。

逐帧链：`tick → tick_gestures → on_playback_tick → on_frame → mark_needs_paint →（下一帧）`；
播完自停（`position_fraction()==1.0` 且不再 playing）后链自然断开，回到空闲等待。
**循环播放不在库内**：`VideoPlayer` 无 `loop` 属性（音频侧 `Clip::set_loop` 才有），需要循环由消费者覆盖
`on_playback_tick`，在「playing → 自停」这一跳上 `seek(0)` + `play()`（`examples/demos/demo_video_player.cpp`
即该写法，故该载体可在 2 秒源上持续观察）。

### 9.3 VideoControls

`VideoControls`（`media/video_controls.h`）是默认控制条，可子类化换肤或重排。

- 访问器：`play_button()` / `time_text()` / `mute_button()`。
- 虚函数：`build_children()` 重建子控件布局。
- 类内私有辅助：`format_time(long long ms)`（声明于 `private:` 段，子类与外部均不可直接调用）。

### 9.4 音频图（media/audio.h）

`media/audio.h` 提供声明式音频图：`AudioContext` 为图与设备生命周期所有者，`AudioNode` 为图节点，信号自源节点流向 `AudioDestinationNode` 汇聚。内部固定 **stereo（2ch）float32** 混音；单声道源在上游混音时复制到双声道。语义模型对齐 Web Audio（节点图 + AudioParam 自动化），但零三方依赖。

**恒编译与静默模式**：图 API 始终编译（对齐 RHI 先例：契约常在、能力经 `feature_flags().audio` 运行期查询）；`AURORA_ENABLE_AUDIO`（见 [`BUILD_OPTIONS.md`](../BUILD_OPTIONS.md)）只决定是否编入内置设备后端。未启用或设备启动失败 → **静默模式**：图照常运转、样本消费后丢弃（`device_state()==Silent`、`silent()==true`），对齐 GPU 通道回退语义——消费代码无需分支。

**节点清单**（`AudioContext` 工厂创建，节点归属唯一上下文）：

| 节点 | 工厂 | 说明 |
|:---|:---|:---|
| `AudioDestinationNode` | `create_destination()` / `destination()` | 图的终端；混音输出经主音量缩放后送设备 |
| `AudioStreamSourceNode` | `create_stream_source(ring_capacity_frames=16384)` | 实时推流源：`push(span<const int16_t>, rate, channels)` int16 PCM 入环；线性插值 SRC（拉，相位累加器，`step = src_rate/dev_rate`；推入率中途变更报错） |
| `GainNode` | `create_gain()` | 纯增益；`gain()` 返回 `AudioParam&` |
| `AudioBufferSourceNode` | `create_buffer_source()` | 内存缓冲播放：`set_buffer(shared_ptr<const AudioBuffer>)` / `start(when=0)` / `stop()` / `set_loop(bool)` / `finished()`；一次性播完自动 `finished()` |
| `PannerNode` | `create_panner()` | equal-power 立体声声像（对齐 Web Audio `panningModel='equalpower'`）：由声源相对 `ctx.listener()`（`AudioListener`，默认原点/朝 -Z/上向 +Y）的方位角计算 `pan = sin(az)`，`L=cos((pan+1)·π/4)`、`R=sin((pan+1)·π/4)`（能量守恒 L²+R²=1）；距离衰减 inverse 模型 `gain = ref/(ref + rolloff·(max(d,ref)-ref))`（`set_ref_distance`/`set_rolloff`）；位置/衰减块级更新；HRTF/锥形属后续增量 |
| `AnalyserNode` | `create_analyser()` | 直通分析节点：Blackman 窗 + radix-2 复 FFT（自实现零三方）；`set_fft_size`（2 的幂 32..32768，非法 → `AudioParamInvalid`）/`frequency_bin_count()`（= fft_size/2）/`set_smoothing_time_constant`（dB 域平滑 τ∈[0,1]，默认 0.8）/`set_min/max_decibels`（默认 [-100,-30]）；快照访问器 `get_float_frequency_data`（钳位 dB）/`get_byte_frequency_data`（dB 归一 0..255）/`get_byte_time_data`（-1..1 → 0..255，静音=128）；mono 下混 (L+R)/2，渲染线程逐块分析，UI 线程 mutex 读快照；幅度归一 mag/(N/4)（全幅正弦峰值桶 ≈ -1.5 dB） |
| `AudioMicrophoneSourceNode` | `create_microphone_source()` | 麦克风源（继承推流源，复用推流环；采集线程为唯一生产者）：**录制是显式能力**——采集设备不可用/权限拒绝返回 `AudioDeviceUnavailable` 显式错误，**不静默降级**；析构先停采集再释放环 |
| `AudioRecordingDestinationNode` | `create_recording_destination()` | 直通录制汇：`start()`（幂等；closed → `AudioContextClosed`）起录/`stop()` 停录（幂等，保留数据）；样本常驻内存（设备采样率 stereo float32），`recording()`/`recorded_frames()` 快照；`to_wav_bytes()` 导出 16-bit PCM stereo RIFF（44 字节头）；`save_wav(path)` 落盘失败 → `AudioRecordingFailed` 显式报错，不静默 |

**推流重采样质量档位**：`SrcQuality { Linear, Sinc }`，`set_src_quality()/src_quality()`，默认 Linear。Sinc 为 32-tap Blackman 窗 sinc 核 + 相位量化表（256 子相位 × 32 tap，行归一 DC 增益 1，构造期生成）：需 **16 帧前瞻**（前瞻不足停相位，窗尾帧须续推后才输出），读端保留 15 帧窗历史；流起点无历史按复制首帧处理（行归一保证 DC 保真）。

**拓扑管理**：`connect(src, dst)` / `disconnect(src, dst)` / `connection_count()`。UI 侧 DFS 禁环校验（成环 → `AudioGraphCycle`；边不存在 → `AudioEdgeNotFound`；destination 为终端不可作源）。节点由 `shared_ptr` 持有，上下文析构即拆图。

**AudioParam 与 AutomationTimeline**：`AudioParam` 双轨取值——即时 `set_value()/value()` + 事件链 `set_value_at_time` / `linear_ramp_to_value_at_time` / `exponential_ramp_to_value_at_time` / `set_target_at_time` / `cancel_scheduled_values`。事件时刻非负且不回退（违规 → `AudioParamInvalid`）；ramp 锚点 = 上一事件时刻 + 落点值（纯数学插值，不依赖渲染时钟）；指数 ramp 起终点须非零同号。事件链以 COW 快照存储（`atomic<shared_ptr>`），渲染线程无锁读。

**线程模型**：UI 线程提交图变更（connect/disconnect/参数/推流），渲染线程（设备回调或手动驱动）执行 `render_block`；图变更经 **SPSC 命令环**（256 槽）在块首排空生效。推流环单调 uint64 帧游标：**溢出丢最旧**（生产端 CAS 单调推进读端 + 键级一次告警 `AURORA_LOG_WARN`）、**欠载输出静音停在环头**（不跳相位，渲染端检测落后即重同步）。无设备（静默模式）时命令直接生效（direct 模式）。

**设备层**：`AudioDeviceBackend` 接口（`format()` / `start(RenderFn)` / `stop()`），桌面真实后端自起设备线程（**浏览器例外**：Web Audio 无设备线程可调，`render_block` 发生在浏览器主线程的排空定时器里，见下「Web Audio 后端」），测试用 `FakeAudioDevice`（`tests/support/fake_audio.h`）手动驱动保证确定性。`render_block(out, frames)` 公开可手动泵图（无头/测试）。`suspend()` 冻结时钟输出静音；`close()` 终态不可逆。

**WASAPI 后端**（Windows，`AURORA_ENABLE_AUDIO_WASAPI`，pimpl 隔离于 `src/aurora/media/audio_wasapi.*`，windows.h 不外泄）：shared mode event-driven——引擎事件驱动设备线程逐块 `GetCurrentPadding → render → GetBuffer/ReleaseBuffer`；格式协商优先以图契约格式（48000/2 float32）+ `AUTOCONVERTPCM` 初始化（引擎侧转换吸收设备差异，重路由后契约不变），旧系统回退 float32 stereo 混合格式直用；协商失败 → `start()` 返回 false → 静默降级。**重路由**：`IMMNotificationClient` 监听默认设备变更/设备状态变化，设备线程重建端点客户端（失败退避 200ms 重试），期间时钟冻结（对齐 suspend 语义）。**采集后端**（`WasapiCaptureBackend`，库内部）：默认捕获端点 event-driven，GetMixFormat 原生率/声道回调、SILENT 包补零；启动期设备不可用 → `start()` false（调用方转显式 `AudioDeviceUnavailable`）；**中段失败**（端点移除/GetBuffer 出错）→ 采集线程退出、回调止流，经内部观察口 `failed()` 申报（内部 `running` 标志是 stop 握手位、承载 join 义务，不可作死活判据——若在退出时清零，`stop()` 早退不 join 将令 `~thread` `std::terminate`）。**守卫审计**修出三处：① `DeviceNotifyClient` 引用计数归零不自毁（每次后端生命周期泄漏一份）→ 标准 COM `delete this`；② `start()` 半途失败漏关事件句柄（重试覆盖旧值 → 句柄泄漏）→ 失败路径统一 `CloseHandle`；③ 采集中段失败注释声称「由调用方感知」但无观察通道 → 落 `failed()` 口并修正契约。探针 `aurora_verify_wasapi_audio` 自动段新增第 7 项直连验收（`failed()` 干净启停不误报 + 停后再启成功；本机无可用采集设备落 SKIP，实测走 start 失败清理路径）。真机探针 `aurora_verify_wasapi_audio`（`tools/verify/`，自动段 + `--interactive` 出声段，不进 CTest）。

**ALSA 后端**（Linux，`AURORA_ENABLE_AUDIO_ALSA`，pimpl 隔离于 `src/aurora/media/audio_alsa.*`，与 WASAPI 后端逐项对称）：**运行时绑定**——`dlopen("libasound.so.2")` 解析 `snd_pcm_*` 简单参数 API 最小符号集，ABI 常量按内核 UAPI 本地转录，**零构建期依赖**（不需 libasound dev 包、不链 libasound；库缺失/符号不全 → `start()` false → 与 WASAPI 同一静默降级/显式报错口径；`dlopen` 成功但个别符号缺失时，调用点须**逐符号判空后再调用**——含 `drop`/`close`/`recover` 这类生命周期收尾路径，它们不经 `start()` 的前置校验，空函数指针调用即崩溃）。渲染线程 `"default"` 端点 + `snd_pcm_set_params`（RW_INTERLEAVED float32 48000/2，soft_resync，20ms 缓冲——插件层 plug/dmix/pulse 桥吸收设备差异，图侧契约恒定），循环 `avail_update → render（≤ 20ms 块）→ writei`，阻塞式写入天然节流、`wait` 20ms 超时保 stop 响应性；XRUN(-EPIPE)/系统挂起(-ESTRPIPE) 经 `snd_pcm_recover` 自愈，不可恢复错误或 DISCONNECTED → 关闭端点退避 200ms 重开（对齐 WASAPI 重路由与 suspend 冻结语义）。**采集后端**（`AlsaCaptureBackend`）：捕获端点格式顺位协商（48000/2 → 48000/1 → 44100/2 → 44100/1，readi 交付协商后 float32 交错、回调携带实际 rate/channels）；`failed()` 中段失败观察口与 `running`=stop 握手位纪律直接继承 WASAPI 审计结论。与 WASAPI 的已知口径差异：无默认设备变更通知源（snd_pcm 仅断连/错误重开），切换系统默认输出不改变 `"default"` 插件指向属设计内行为。**工厂择路**：`create_default_device_backend()/create_default_capture_backend()` 按 `AURORA_PLATFORM_WASM` → Web Audio、`AURORA_ENABLE_AUDIO_COREAUDIO` → CoreAudio、`AURORA_ENABLE_AUDIO_ALSA` → ALSA、其余 → WASAPI 四分支路（各自宏关闭时为 disabled 桩，Apple 上 ALSA 开关被 CMake 判 FATAL 故两路不歧义），AudioContext 契约不变。真机探针 `aurora_verify_alsa_audio`（同段结构 + 采集观察口第 7 项，无 libasound 或无设备的机器退出码 2 报 ENV-UNAVAILABLE 属合法降级；本机 WSL 无 ALSA 栈即此形态），单测 `utest_audio_alsa` 覆盖环境无关不变量（格式契约 / stop 幂等 / 重启生命周期 join 义务 / 启动期失败不置 `failed()`）。

**CoreAudio 后端**（macOS，`AURORA_ENABLE_AUDIO_COREAUDIO`，pimpl 隔离于 `src/aurora/media/audio_coreaudio.*`，AudioToolbox / CoreAudio 头不外泄，与 WASAPI / ALSA 逐项对称）：**AudioQueue 腿而非 AudioUnit**——① 队列自带客户端格式到设备格式的采样率/声道转换，故图侧契约可恒 48000/2 float32 交错（与 ALSA 插件层、WASAPI `AUTOCONVERTPCM` 同口径，AudioUnit 则要自协 `AudioChannelLayout` / `MaximumFramesPerSlice` 并把交错 stereo 拆成非交错双 buffer）；② 队列自持线程周期性回调填块，`AudioQueueStop/Dispose(sync=true)` 为**同步**语义，直接满足「`stop()` 须等设备线程退出」契约。代价如实申报：3 块 × 20ms 水位 ⇒ 端到端约 40–60ms，高于 WASAPI event-driven 的约 20ms（与 Web Audio 的 60–150ms 同数量级）；低延迟（监听回环）与 AudioUnit 路径属独立优化批次。**无运行期绑定**：ALSA 的 `dlopen` 逃逸是为让无 dev 包的 Linux 构建机能编译，而这两枚 framework 属系统 SDK，恒在且无版本漂移，故直接 `-framework` 链接。**失败口径（实测）**：无输出设备的机器上 `AudioQueueNewOutput` 仍返回 `noErr`，失败落在 `AudioQueueStart` = `kAudioQueueErr_InvalidDevice`(-66680)——故拒启判据取 start 的返回码而非队列创建，`start()` false → 静默降级。**重路由**：`kAudioHardwarePropertyDefaultOutputDevice` 属性监听**只置位不重建**（不在 CoreAudio 通知线程里做设备级操作），重建由自持控制线程在 200ms 节拍上做，失败按同节拍退避重试、期间队列不存在 ⇒ 无回调 ⇒ 图时钟冻结（对齐 ALSA 断连重开与 WASAPI 重路由）；事件不到的拔除形态由同节拍轮询 `kAudioQueueProperty_IsRunning` 兜底。**回调里的共享位纪律**：`render` 于建队列**之前**写好（Start 后回调可立即到达，空调用即崩溃），队列句柄与缓冲清单只由 mutex 护、回调一律用入参句柄，跨线程可见性由 `armed` 原子闸门承担（关闸后在飞回调只丢块）。**采集后端**（`CoreAudioCaptureBackend`）：直取默认输入设备的 `NominalSampleRate` 与 Input scope `StreamConfiguration` 的**原生**率/声道建队列、回调携带该实际值（不做输入侧重采样——CoreAudio 输入队列不保证率转换，猜格式的建立失败率高于读设备真值，与 ALSA「顺位协商 + 交付什么就报什么」同语义）；`failed()` 中段失败观察口与 `running` = stop 握手位纪律逐字继承 WASAPI 审计结论（采集不自动重开，设备消失即止流 + 置观察位）。**麦克风权限是安全边界而非可选项**：macOS 对未声明 `NSMicrophoneUsageDescription` 就访问麦克风的进程是**终止**而非报错，故建队列前先用 CoreFoundation 查 main bundle 的该 Info.plist 键，缺键直接拒启并点名键名——裸可执行文件（CTest 单测、无壳探针）据此永不被 TCC 杀掉；不主动 `requestAccessForMediaType:`（那要么阻塞调用线程、违 `start() -> bool` 同步契约，要么引入 AVFoundation 依赖），授权流按宿主自身声明走系统常规，另申报一条 macOS 行为：**TCC 拒绝时 CoreAudio 交付静音流而非返回错误**，故采集 `start()` 成功不等于拿到真声。**未验证面（诚实标注）**：本仓开发用的 VMware Fusion 虚拟机 CoreAudio `device_count == 0`（无虚拟声卡可驱动），真机出声与设备热切换段须在有音频设备的真机补做；本机合法读数是无设备形态——探针自动段退出码 2 报 ENV-UNAVAILABLE、`AudioContext` 落 `Silent` 且不崩溃（ALSA 探针在无 ALSA 栈的 WSL 上同形态）。真机探针 `aurora_verify_coreaudio_audio`（`tools/verify/`，段结构与 WASAPI / ALSA 对齐 + `--interactive` 出声与热切换人工段，不进 CTest），单测 `utest_audio_coreaudio` 覆盖环境无关不变量（格式契约 / stop 幂等 / restart 生命周期 join 义务 / 启动期失败不置 `failed()` / 无宿主声明时拒启不误报）。

**Web Audio 后端**（浏览器，`AURORA_ENABLE_AUDIO_WEBAUDIO`，隔离于 `src/aurora/media/audio_webaudio.*`，与桌面三后端构成「Windows WASAPI / Linux ALSA / macOS CoreAudio / 浏览器 Web Audio」四足对称）：与桌面的**根本差异是没有设备线程**——Web Audio 的音频线程在 JS 侧且调不进 wasm，可达的只有主线程回调（`ScriptProcessorNode.onaudioprocess`），而主线程即 UI 线程，故桌面的「音频线程不阻塞于 UI」不变量在此退化为「同一线程、靠事件循环交错」。接线形态是**推式环**而非拉式回调：JS 无法调用 wasm 函数（`EXPORT_KEEPALIVE` 默认 0 时导出符号不进 `Module`，`embind` 在本工具链又是须显式 `--use-port=` 的 port），故反由 C++ 经 `emscripten_set_interval` 每 20ms 把图渲染成帧推入线性内存里的交错 float32 定长环（`detail::WebAudioRing`，恒留一格空以辨满/空），JS 按 `writer`/`reader`/`underrun` 三个 int32 的地址直接消费——**零链接标志、零导出符号，跨边界只传地址**。协商：`format()` 在 `start()` **之前**被上下文查询，故采样率取构造期 `ctx.sampleRate`（实测 48000），声道**不随设备**——图侧契约恒 stereo，多声道输出由浏览器在 `connect(destination)` 时自动上混（与桌面「设备差异不外露」同口径）。水位 ≈85ms（不低于 2 个 2048 块）⇒ 端到端延迟约 60–150ms（WASAPI event-driven 约 20ms），欠载即补零并累加计数（`underruns()` 可观测）。**自动播放闸门**：非用户手势下 `new AudioContext()` 得到 `suspended` 上下文且 `resume()` 需瞬时激活，故 `start()` 返回 true 只表示「设备存在且在收样」，**不等于出声**；后端在未 running 的排空拍**不渲染**（图时钟如实冻结，免 `current_time()` 领先实际出声）并按 20ms×50 限速重试 `resume()`，页面一有交互即自动开声——`AudioContext::suspend()/resume()` 与此正交（前者靠渲染静音实现）。状态只经内部观察口 `context_state()` 申报（-1 无实例 / 0 suspended / 1 running / 2 其他），不进公共 API。**采集已接线（`WebAudioCaptureBackend`）**：`getUserMedia` 是异步权限流、与同步 `start() -> bool` 不同形，折中口径——`start()` 发起授权并建环即返回 true（宿主无 `mediaDevices` / 非安全上下文才 false，裸 Node 的 wasm 测试因此仍走显式报错路径），授权结果异步落地：resolve 后建 `AudioContext` + `MediaStreamSource` + ScriptProcessor 输入链，输入帧按同一份 `WebAudioRing`（角色对调：JS 推进写指针、C++ 推进读指针）写入 wasm 线性内存，C++ 排空拍从环读出并调 `on_pcm`（**mono**、协商采样率由 JS 写回，主线程）；环满整块丢弃并累加 drop 计数（实时流不可回压）。**拒绝 / 设备缺失 / 建链失败** ⇒ 观察口 `failed()` 翻 true 且不再有样本投递（与 WASAPI / ALSA / CoreAudio 的 `failed()` 同位语义），录制侧表现为样本停 0、无静默假数据；`stop()` 先于授权 resolve 时由取消标记让 promise 分支自行停 track，不泄漏孤儿上下文。SPN 连接经零增益节点进 destination（浏览器拉流前提，防麦克风外放啸叫）。`AudioWorklet` + `SharedArrayBuffer` 才是桌面对位的正解（真音频线程 + 拉式），但要求 `-pthread` 构建与跨源隔离，与本仓 WASM 线程模型的收口同批（见 specification/06-app-platform/12-requirements.md §12.1）。**工厂择路**：四分支路（Web Audio / CoreAudio / ALSA / WASAPI）的唯一权威口径见上「ALSA 后端」段末——本后端的动因是浏览器**没有可调的音频线程**，与择路顺序无关。真机探针 `aurora_verify_wasm_audio` + CDP 驱动 `tools/verify/wasm_audio_cdp_drive.mjs`（浏览器产物、须本地 http，不进聚合 `aurora_verify` 也不进 CTest），单测 `utest_audio_webaudio` 覆盖环境无关不变量（环几何归一 / 满空可辨 / 回绕两段写不串序 / 对端推进记账 / 欠载计数由读端写入 / stop 未 start 幂等 / 生命周期两向可析构）。

**应用接线**（`media/audio_sink_bridge.h` + `VideoPlayer`）：`AudioSinkGraphBridge` 实现既有 `AudioSink` 契约——`play_samples` 推入自持 `AudioStreamSourceNode`，音量/静音经图内 `GainNode` 单点施加；析构断边，未连图/上下文关闭时推入即丢弃（兜底路径不报错）。`VideoPlayer::set_audio_context(ctx)`（典型取 `app.audio_shared()`，见 `Application::audio()`，specification/06 §2.2）自动接管 `set_audio_callback` 的 PCM 通道：桥以 shared_ptr 进源回调（解码器线程推流无悬垂），换源自动重绑，`set_audio_context(nullptr)` 断边并清空回调；接线后 `set_volume`/`set_muted` 路由到图内 GainNode（不转发源，避免双重衰减），未接线保持既有转发语义。

**错误码**（slug 见 `ERROR_CATALOG.md`）：`AudioGraphCycle` / `AudioEdgeNotFound` / `AudioContextClosed` / `AudioParamInvalid` / `AudioBufferInvalid` / `AudioDeviceUnavailable`（设备不可用为 warning 级——静默降级而非失败）。

---

## 10 需求规格

### 10.1 SPEC.TEST.RENDER.DETERMINISTIC-SNAPSHOT.001 确定性渲染 + 逻辑快照测试

**核心目标：** AI 可验证正确性。

**需求陈述：** 相同输入 → 相同输出（跨平台）。提供 `au::render_to_png(root, width, height, path)` 离屏渲染为 PNG（§8.4）。

**分层验证策略：**

```text
Level 1  结构快照（JSON 树）—— AI 可完全验证
         {"type":"Column","children":[{"type":"Text","props":{"content":"Hi"}}]}

Level 2  布局盒模型快照 —— AI 可验证布局逻辑
         {"type":"Text","box":{"x":20,"y":10,"w":100,"h":24}}

Level 3  像素快照（PNG）—— 人类视觉回归测试用
```

**快照测试：**

```cpp
au::Node btn_node{ au::Button(au::ButtonProps().set_label("Test")) };
btn_node->width(au::px(100)).height(au::px(40));
const au::Json snap = au::render_to_logical_snapshot(btn_node, 100, 40);
AURORA_TEST_CHECK(std::string{ snap["type"].get<std::string>() } == "Button");
AURORA_TEST_CHECK(std::abs(snap["box"]["w"].get<float>() - 100.0F) < 0.001f);
```

**关键约束：** 快照格式是**平台无关的逻辑描述**（JSON 树 + 盒模型），不是像素位图。AI 的调试闭环只需要 Level 1 + Level 2，完全无头运行。

**验收标准：** 同一棵树在 Headless 与真实后端下产出相同的 Level 1 / Level 2 快照；`render_to_logical_snapshot` 返回的盒模型与布局协议（§2–§4）心算结果一致。

**系统化 golden 套件：** `utest_offscreen` 以 `render_to_logical_snapshot` 为基础建立跨布局的 Level 1+2 黄金文件比对：11 个固定尺寸场景（Column/Row/Stack/Grid/Scroll/嵌套容器、gap、padding、横/纵向 fill 分配）逐场景与 `tests/golden/logical_snapshots.json` 基准深度比对，盒模型逐字段漂移即红灯。场景全部使用 `px()` / `fill()` 等显式尺寸意图、不依赖字体度量，保证跨平台逐值一致。基准有意更新时设 `AURORA_UPDATE_GOLDEN=1` 重跑用例重写基准（见 [`BUILD_OPTIONS.md`](../BUILD_OPTIONS.md) golden 环境变量）。

**原生子视图（WebView）与快照口径的关系：** `WebView` 的**快照模式**把引擎产出的位图经 `Painter::draw_image` 落进 aurora 帧流（与 `ImageView` 同路），其像素是**确定的**、可参与无头像素判据；**交互模式**的原生子视图由窗口系统叠加、**不进** aurora 帧流（§8.1 的录制—回放不含它）。无头（`HeadlessSurface`）与无引擎环境下 `WebView` 恒降级为 `Placeholder` 占位盒（Level 1/2 快照仍是确定的 `WebView` 节点 + 占位几何），故**既有 golden 基准不受影响**；真实引擎行为由专用真机探针覆盖（见 [`12-requirements.md`](06-app-platform/12-requirements.md#121-specplatformzero-ifdef001-零-ifdef-跨平台--插件式平台扩展) §12.1）。

### 10.2 SPEC.QUALITY.LAYOUT.ALGEBRA.001 布局系统的代数一致性

**核心目标：** AI 可推理尺寸和位置。

**规则：**

```cpp
// 规则 1：盒模型完全显式，无隐式行为
auto hi = au::Text(au::TextProps().set_content("Hi"));
hi.modifier = au::Modifier{}
    .padding(8)                   // 内边距，永远加在内容尺寸之外
    .border(1, au::colors::AURORA_GRAY)  // 边框（命名空间级色常量为 AURORA_ + 全大写，见 core/color.h）
    .width(200);                  // 内容宽度
// 最终占用 = padding + border + width（无例外）
// Modifier::width 取 float；Length 强类型宽度走 Widget::width(Length)

// 规则 2：百分比的参照物永远明确
child.width(au::percent(0.5));
// 参照物 = 父容器的 content width（不含 padding）

// 规则 3：布局方程可求解、可验证
// 父容器宽度 = Σ(子宽度) + Σ(间距) + padding_left + padding_right
// 方程无解（子总宽 > 父宽）时有明确的溢出策略：Scroll 包裹，或依赖约束 clamp
au::Scroll(au::Node{ au::Row({ /* ... */ }) });

// 规则 4：布局结果可查询
auto snap = au::render_to_logical_snapshot(root, 800, 600);
```

**关键约束：** 布局模型基于线性等式，具有明确可计算的盒模型；AI 能通过简单规则推导；**无隐藏的边距合并**；无隐式最小尺寸。

**动态与响应式布局规则：**

- **规则 5（resize）**：布局是纯函数 `layout(tree, viewport_size) → boxes`。窗口大小变化重新求解，结果确定。无动画插值：布局跳变是即时的，动画仅作用于视觉属性（opacity、transform）。
- **规则 6（动态内容）**：文本组件的 `height` 默认为 auto。布局分两遍——Pass 1 自上而下确定宽度，Pass 2 自下而上确定高度（文本换行后确定实际高度）。两遍布局保证确定性。
- **规则 7（动画期布局不变）**：动画仅影响渲染层的 transform / opacity，不改变布局盒模型；布局快照在动画前后完全一致。

**验收标准：** 给定父约束与子项列表，按 §6.1 心算流程得到的几何与 `render_to_logical_snapshot` 输出的盒模型逐字段一致；动画期间布局快照不变。

## 11 效果命令与参数契约（SPEC.FEAT.RENDER.MATERIAL-EFFECTS.001）

**核心目标：** 效果参数以「一份 spec、一条命令、双端同源解释」进入命令流——软件路径是唯一像素基准，`replay(Painter &)` 与 `replay(rhi::RhiBackend &)`（`SoftwareRhi`）逐位一致，GPU 路径按能力位降级且不静默出错。

### 11.1 参数契约与命令编码

公共参数类型在 `aurora/render/effects.h`（`ColorMatrix` / `ColorAdjust` / `BackdropFilterSpec` / `RefractionSpec` / `ShadowSpec` / `BorderSpec` / `NoiseSpec`）。`CmdKind` 追加 `BackdropFilter` / `Refraction` / `ColorMatrix` / `Noise` / `ShadowSDF` / `BorderGradient` / `Ellipse` / `EllipseStroke` 八值，`PaintKind` 追加 11–16（`BackdropFilter` / `Refraction` / `ColorMatrix` / `Noise` / `ShadowSDF` / `BorderGradient`），**只追加不改既有值**（`utest_modifier_base` 钉死 0–10 数值）。

命令编码口径：

- 标量（形状半径 / `spread` / `inner` / `strength` 等）沿用 `DrawCmd` 的 `f0..f3` 固定槽位；超出四槽的大参数**整体**走 `float_pool`（`add_floats`）与 `color_pool`（`add_colors`），经 `flt_idx` / `col_idx` 寻址，不新增通用 blob 通道。
- **不做「前置若干 + 剩余标量」的混合编码**：混合编码会在回放端引入第二套解析路径，与「同一命令流、同一解释点」相悖。颜色矩阵四行即 20 个标量整体入 `float_pool`。
- `NoiseSpec::seed` 以 float 承载进参数池：float 尾数 24 位，仅对 `seed ≤ 16777215` 无损，超出该范围的种子值有精度损失（公共头文档已标注）。

### 11.2 双端回放与能力位降级

`DisplayList::replay(rhi::RhiBackend &)` 与 `replay(Painter &)` 都经 `SoftwareRhi::submit`，效果命令的解释点在 `SoftwareRhi` 一处。`RhiCapabilities` 的 `backdrop_filter` / `refraction` / `color_matrix` / `noise` 四位语义是「后端能否兑现该效果」：软件后端恒为 `true`（结构注释的「软件后端全 false」指既有 gpu / native_surface_import / compute 三位，已随本节同批澄清）；GPU 后端按**逐效果实路径**申报——颜色矩阵与噪声已在 GL（专用片元 pass）与 wgpu（`cs_color_matrix` / `cs_noise` compute 实路径，compute 不可用时 `fs_color_matrix` / `fs_noise` 片元兜底）两侧兑现；背景滤镜在 GL（`program_backdrop_h` + `program_backdrop` 两遍片元）与 wgpu（`fs_backdrop_h` + `fs_backdrop_v` 两遍片元，合成遍读快照、不占 compute 区域 dispatch）两侧兑现；折射在 GL（`program_refract` 单遍片元）与 wgpu（`fs_refraction` 单遍片元，画布经 `fx_snap` 快照规避 resolve 反馈环、层档读 aux 副本）两侧兑现。形状阴影 / 渐变描边 / 椭圆族**无独立能力位**，随几何管线一并生效：GL 侧新增 `program_shadow_sdf` / `program_border_grad` / `program_ellipse` 三条片元程序（走既有批系统），wgpu 侧新增 `fs_shadow_sdf` / `fs_border_grad` / `fs_ellipse` 与对应 `PipeId`；它们不再是降级命令，缺失参数池（形状阴影 6 元、渐变描边 3 元标量）仍按畸形命令计入 `skipped_cmds`。故两后端 `backdrop_filter = true`、`refraction = true`、`color_matrix = true`、`noise = true`；未申报命令回放时按能力位跳过并记录一次 `Warn`（不引入时间窗限流器）。能力查询入口在 `RhiBackend::capabilities()`，`Surface` 层不新增查询面。

**效果命令的降级只存在于 GPU 后端**：软件路径八枚原语全部落像素（§11.3 / §11.4），不再有「未实现即跳过」的分支；直绘与两条回放路径同源。GL / wgpu 对**已兑现**的颜色矩阵与噪声走各自效果 pass（口径见 §11.3 末两条），形状阴影 / 渐变描边 / 椭圆族走几何管线（口径见 §11.3 末条）；八枚原语在两后端均已落像素，仅对携带参数池缺失 / 不足（颜色矩阵 20 元素、噪声 3 元素、背景滤镜 7 元、折射 5 元、形状阴影 6 元、渐变描边 3 元标量）的畸形命令，回放时按命令逐条计入 `FrameStats::skipped_cmds` 并按 `CmdKind` 各告警一次（进程级去重、无时间窗限流），`default` 分支的越界命令值不计入该字段——它的口径是「后端按能力位主动降级的效果命令条数」，不含未知命令。

### 11.3 颜色矩阵的确定性口径（参考效果全量实现）

`color_matrix_region` 是首个全量实现的效果原语，其确定性口径是后续效果实现的对齐基准：

- **恒等快路**：`ColorMatrix::identity()` 与 `ColorAdjust{}` 的默认值输出与不经该原语**逐位不变**（bitwise no-op）。
- **计算域**：非恒等矩阵在归一化 `[0,1]` sRGB 空间逐像素计算，`std::clamp` 夹取后以 `static_cast<int>(v × 255.0F + 0.5F)` 量化；alpha 通道经矩阵 `A` 行后夹取，不经 RGB 行偏移。
- **强度混合**：`strength` 先做 `std::clamp(strength, 0, 1)`，混合式与 `blend_region` 同式（`p + int(s × (n − p))`）；`strength = 0` 逐位不变。
- **圆形裁剪协同**：存在圆角裁剪层时按 SDF 覆盖度折算强度，边缘羽化与裁剪覆盖逐位一致。
- sRGB 语义与 gamma-correct 混合总口径同 §8（`blend` 系），矩阵计算发生在 gamma 域（sRGB 值直接参与乘加），不做线性域往返。
- **GPU 对齐**：GL 片元 pass 以 `gl_FragCoord`（帧缓冲坐标，与 GL 纹理行 0 同在底部）取源纹素，wgpu 以 framebuffer 坐标 `textureLoad` 取源，避免逻辑坐标 `v` 在 GL 纹理自底向上的翻转；两侧与 WGSL compute 及片元共用一个乘加 / `clamp` / `+0.5` 截断 / `trunc` 强度插值公式。软件基线仍是唯一 SSOT，`material_color_matrix` 场景在 GL 离屏实测 **0 px** 漂移（预算 64 留跨驱动取整余量，见 §8.4.2 / §8.8）。
- **噪声的 GPU 对齐**：混淆算式以 `uint` 逐位复刻 `detail::mix_u32`（乘法按 2³² 回绕），胞元坐标按绝对物理像素 ÷ 胞元边长取整——GL 的 `gl_FragCoord.y` 自底向上，需换算成逻辑像素后再取胞元（源码取纹素仍用帧缓冲坐标）；wgpu 的 framebuffer 与纹理同为 y 向下、无需换算。混合走 `blend_channel` 的整数截断算式，强度插值同颜色矩阵向零截断。`material_noise` 场景 GL 离屏实测 **0 px**（预算 64，见 §8.8）。
- **背景滤镜的 GPU 对齐**：两遍片元与软件的整数域 box blur 同式（tap 钳制在区域内、整数和除 `2r+1` 截断、形状外 tap 计零），区域坐标一律取 `gl_FragCoord` / wgpu `fb` 帧缓冲坐标；合成遍按形状覆盖度从效果前快照还原边界，再依次施加颜色矩阵（强度 = 覆盖度）与整数域染色（强度 = `tint_strength × 覆盖度`）。GL 画布档把区域内容从 resolve 纹理拷入只读快照纹理，避免「采样同时作为 MSAA resolve 目标」的反馈环；wgpu 画布档同样先 `CopyTextureToTexture` 到独立快照纹理，再读快照写 MSAA（层档直接用层内容副本作快照）。GL 侧 `material_backdrop_filter` 场景离屏实测 **0 px**（预算 64，见 §8.8）；wgpu 侧共用同一基线，容差带按同值申报。
- **折射的 GPU 对齐**：单遍片元与软件的「形状覆盖度 + 朝盒心双线性重采样 + 色散」逐项同式——按形状 SDF 覆盖度只对形状内像素取样（形状外写回效果前快照原值），位移强度沿「到边界内侧深度」线性衰减，双线性四邻钳到裁剪后区域内、`+0.5` 截断量化回整数域，合成 `p + trunc(cov × (s − p))` 向零截断；`chromatic_shift ≠ 0` 时 R/B 沿位移方向各多走一档、G/A 保持主位移。GL 侧 `program_refract` 以 `gl_FragCoord` 取帧缓冲像素再按 `u_target_h − 1 − y` 翻回 top-down 行号，源纹素再按 `u_canvas.y − 1 − c.y` 翻回 GL 纹理行；wgpu 侧 `fs_refraction` 的 framebuffer 行 0 在顶部，绝对设备像素直接取自 `in.fb.xy`，无需翻转。GL 画布档把区域内容从 resolve 纹理拷入只读快照、wgpu 画布档先 `CopyTextureToTexture` 到 `fx_snap` 快照纹理再读快照写 MSAA，二者均规避「采样同时作为 resolve 目标」的反馈环；层档读层 aux 副本。GL 侧 `material_refraction` 场景离屏实测 **0 px**（预算 64，见 §8.8）；wgpu 侧共用同一基线，容差带按同值申报。
- **形状阴影 / 渐变描边 / 椭圆族的 GPU 对齐**：三者作为几何管线（批式，非区域 pass）与软件逐公式同构。形状阴影在圆角盒 SDF 上按设备像素求距离——外阴影 `d > 0` 用 `max(0, 1 − d/blur)`、`d ≤ 0` 用 `saturate(0.5 − d)` 填充 AA，内阴影仅 `d < 0` 用 `saturate(1 + d/blur)`，`blur ≤ 0` 退化为圆角填充；`spread` 与偏移在翻译期烘进盒几何，quad 外扩 `2 × blur`（软档）或 1px（硬边）。渐变描边沿用软件的环带式 `saturate(t/2 + 0.5 − abs(d + t/2))` 与投影轴 `t = 0.5 + dot(p − c, axis) × (0.5 / extent)`，源色经既有 256×1 LUT 半像素对齐采样；非法渐变形态回落 Border 纯色管线。椭圆填充 / 描边复用 `detail::sd_ellipse` 的归一化近似（`(‖n‖ − 1) × min(rx, ry)`）与 `saturate(0.5 − d)` / `saturate(t/2 + 0.5 − abs(d))`。三者在 GL 与 wgpu 取距离的位置分别为 `v_pos × scale` 与 `in.fb.xy`（设备像素），与软件物理像素采样口径一致；GL 侧 `material_shadow_sdf` / `material_border_gradient` / `material_ellipse` 三场景离屏容差 golden 已过（预算 320 / 256 / 256，见 §8.8），wgpu 侧共用同一基线。

### 11.4 效果原语像素语义与退化等价

软件路径是效果命令的唯一像素基准，八枚原语的算术都收敛到 `src/aurora/render/detail/effect_kernel.h` 的纯函数（通道混合 `blend_channel`、颜色矩阵 `apply_color_matrix`、噪声哈希 `noise_byte`、椭圆距离场 `sd_ellipse`）+ `painter.cpp` 里的区域循环。**共同的确定性口径**：区域盒按 DPR 放大后与画布求交（左/上 `floor`、右/下 `ceil`），再与裁剪栈求交；形状覆盖度与 `ClipRegion::coverage` 的圆角分支同式（整数像素坐标采样、`saturate(0.5 − sd)` 的 1px 羽化）；强度混合一律 `p + int(s × (n − p))`（向零截断，`s >= 1` 直写）。

| 原语 | 像素语义 | 退化档判据（单测逐位钉住） |
|:---|:---|:---|
| `color_matrix_region` | 归一化 sRGB 域逐像素乘加，夹取后 `int(v × 255 + 0.5)` 量化 | 恒等阵 / `strength = 0` 逐位不变 |
| `backdrop_filter_region` | 模糊 → 颜色调整 → 染色三段依次，各段按覆盖度折算强度；形状档先快照、把覆盖度为 0 的像素清成透明供模糊核采样，再按覆盖度从快照还原 | `corner_radius = 0` 时与 `blur_region` + `color_matrix_region` + `blend_region` 串联逐位一致 |
| `refract_region` | 位移 = `strength × (1 − 内侧深度 / edge_width)`，方向指向盒心，双线性取样自效果前快照并钳到区域内；`chromatic_shift` 给 R / B 各加一档反向位移 | `strength <= 0` 或 `edge_width <= 0` 逐位不变；形状外不写 |
| `draw_shadow(ShadowSpec)` | 投影域 = 形状按 `spread` 外扩后偏移；外阴影内部整块填、外侧按圆角盒距离场线性衰减，内阴影只写内侧并按内侧深度衰减 | 直角 + 无 `spread` + 外阴影时与既有矩形阴影逐位一致 |
| `draw_rounded_border(BorderSpec)` | 带状覆盖度沿用单色版（中心线 `width/2`、两侧 1px 羽化、像素中心采样），源色沿 `angle_deg` 轴在盒内投影取渐变样 | 纯色档与「色标不足两枚 / 停靠长度不等」时与既有单色描边逐位一致 |
| `noise_region` | 胞元按**绝对物理像素**切分（`cell_size` dp，<1 视同 1），哈希取灰度，逐通道用 `blend_channel(mode, grain, dst)` 混合、强度取 `intensity`；alpha 不参与（与区域混合族一致） | `intensity = 0` 逐位不变；同 seed 同输出、异 seed 异输出、同胞元同值 |
| `fill_ellipse` / `stroke_ellipse` | 归一化椭圆半径差 × 短半轴作近似距离，覆盖度 `saturate(0.5 − d)`（填充）/ `saturate(width/2 + 0.5 − |d|)`（环带），写口走 `set_pixel` 故自动吃裁剪与 `global_alpha` | 正圆档与解析距离场判据一致（`|dist − r| ≤ r` 两侧阈值内全实 / 全空） |

**不做的事**：效果不参与 `global_alpha` 的**区域类**原语（背景滤镜 / 折射 / 颜色矩阵 / 噪声）与既有 `blend_region` / `mask_region` 同口径——它们只受矩形裁剪收缩与圆角裁剪覆盖度影响；几何类（阴影 / 描边 / 椭圆）走 `set_pixel`，因此全局透明度照常生效。效果缓存与 GPU 着色器另案（见 §11.5）。

### 11.5 明确不做

- **像素级效果缓存**：背景效果读取「此刻缓冲内容 + 外部裁剪」，固化后无法保证「脏区重绘 == 整帧重绘」。缓存以「缓存参数 / 几何」或「新命令延时解释」实现，属后续提案。
- **`PushClipPath` 与任意路径裁剪**：异形用 `Mask`。
- **形状化命中**：命中仍按布局盒与 `on_hit_test` 扩展点，效果参数不参与命中。
