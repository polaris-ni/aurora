# CHG-165 flex 主轴槽位改为既定值、显示器查询面据实取数、DataTable 收口列宽

| 字段 | 值 |
| :--- | :--- |
| 变更编号 | CHG-165 |
| 提出日期 | 2026-12-08 |
| 当前状态 | 已提议 |
| 关联需求 | 无 |
| 影响面 | `src/aurora/layout/flex_layouter.cpp`（`measure_pass` 的 flex 分支改下发给子项的**主轴约束为既定槽位** `min == max == alloc`）、`src/aurora/widget/widget.cpp`（`measure_at` 的 base case 对 `LengthKind::WrapContent` 轴抬到内侧约束的 `min` 地板）、`src/aurora/app/display_win32.cpp`（`primary_display()` / `list_displays()` 改走 `MonitorFromPoint` / `EnumDisplayMonitors`，共用同一套 `to_display()`、`monitor_dpi` 降级链，读取前 `enable_dpi_awareness()`）、`src/aurora/window/detail/win32_dpi.h`（`shcore` 由 `GetModuleHandleA` 改为按需 `LoadLibraryA`）、`src/aurora/window/win32_host.cpp`（建窗期工作区裁剪统一到逻辑 dp）、`include/aurora/widget/data_widgets.h` + `src/aurora/widget/data_widgets.cpp`（`DataTable` 生效列宽 `column_extent` / `on_layout` 收口 / `on_paint` 裁剪 / 表头命中同取）、`codespec/specification/03-layout-render.md`（§3.4 flex 分支）、`codespec/specification/04-widget.md`（§3.4 `DataTable` 行）、`codespec/specification/06-app-platform.md`（「z 序、显示器与 DPI」新增查询面小节）。新增成员与私有方法 ⇒ 无公共签名变化，`aurora_api.json` 预期零差异；`data_widgets.h` 被多 TU include，`DataTable` 布局尺寸变化，需全量重编 |

## 动机

1. **flex 子项只被钉 `max`，定位 pass 却按返回尺寸记账，兄弟因此前移并重叠**：`FlexLayouter::measure_pass` 给 `flex > 0` 的子项下发 `cc.main.min = 0, max = alloc`，子项（尤其按内容测量、不读 `min` 的 `Text`）返回更小的尺寸；定位 pass 用这个返回值推进游标，于是「槽位空出的宽度」既没被子项占、也没被后继兄弟吃下——后继兄弟只是前移。`Row{定宽侧栏 224, expand 条目区, 定宽详情 288}` 的实际表现是：侧栏落位正确、条目区只占内容宽、详情被挤到侧栏右边并与条目区重叠（详情面板整块不可见）。同样的组合放进 `Splitter` 时第二栏同样不可见。纵向同构的表现是 `expand` 内容区不撑满视口、底部状态栏停在内容末尾——写死内容区高度只是绕开现象，根因仍在槽位记账。**这条不是「父约束无限」**：父约束有限（实测 1180 / 700 都有确定值），缺的是子项在槽位内占满的约束。
2. **槽位语义必须两侧同时落地**：只改 `FlexLayouter` 下发 `min == max` 仍不够——`Text::on_layout` 等叶子不读 `min` 就返回内容尺寸。故 `Widget::layout` 需在修饰链**内侧**（`measure_at` 的 base case）为未声明显式尺寸的轴抬 `min` 地板。判定点必须在内侧：`Modifier::size` 已把自己的 `min/max` 写进 `inner`，显式盒仍优先；只抬 `min` 不压 `max`，内容大于约束的溢出语义（`OverflowStrategy::Scroll` / `Clip`）拿到的是真实内容尺寸。
3. **`primary_display()` 在 Win32 上是合成桩，与 `list_displays()` 不同源**：前者恒返回 1920×1080 @ scale 1.0，后者走 `EnumDisplayMonitors` 给真实显示器。应用在 `WindowOptions::size` 上填逻辑 dp 时依赖前者换算，在 150% 缩放下就整体偏一个 scale 倍；`primary_display()` 的 `id` 与 `list_displays()` 的任何一项都不匹配，「当前屏」与「屏列表」两个 API 互相矛盾。
4. **DPI 查询在建窗期结构上不可用**：`GetDpiForMonitor` 来自 `shcore.dll`，进程启动时通常尚未加载，原实现用 `GetModuleHandleA` 取模块——建窗期（此时 DPI 必须按落位显示器取）取不到，只能退回系统 DPI，混合缩放多屏首帧因此错尺寸；此外未声明 DPI 感知的进程里 `GetDpiForMonitor` / `GetMonitorInfoW` 被系统虚拟化到 96 DPI / 逻辑坐标，即便查询成功也读到 `scale = 1.0`。
5. **建窗期工作区裁剪的单位错配**：`SPI_GETWORKAREA` 给的是物理像素，请求尺寸是逻辑 dp，此前直接比较——150% 下「逻辑 1000 dp 对物理 1280 px 工作区」被误判为放得下，实际要占 1500 px。
6. **`DataTable` 只收口盒子、不收口绘制**：`on_layout` 把盒子 `constrain` 到父约束，绘制仍按声明列宽逐列累加 x。列宽合计 990 的表格放进 640 宽的槽位时盒子是 640，内容画到 990 并覆盖相邻兄弟（运行表现是表格压住右侧详情面板）。表头命中与单元格文字宽度同源，故三处必须共用同一份生效列宽，否则「看到的列」与「点得到的列」再次分叉。

## 变更内容

1. **flex 分支改下发既定槽位**：`measure_pass` 中 `flex > 0` 的子项，主轴 `set_main(min, alloc)` 与 `set_main(max, alloc)` 各写一次（与 Flutter `RenderFlex` 对 flex 子项的 tight 主轴约束同构），交叉轴保持原 `min/max`。定位 pass 仍用返回尺寸记账 —— 此时返回值必然等于 `alloc`，记账不再有偏差。字形与「内容大于槽位」的溢出由子项自身的 `OverflowStrategy` 处理（`min == max` 不阻止内容超出，只保证盒子占槽位）。
2. **`Widget::layout` 内侧抬 `min` 地板**：`measure_at` 的 base case（`index >= nodes.size()`）里，对 `LengthKind::WrapContent` 的轴执行 `s.width = std::max(s.width, inner.min.width)`（高度同式）。`Expand` / `Fixed` / `Fraction` 三轴不动——它们已由修饰链写死 `min == max` 或由父级下发。`Modifier::size` 写的显式盒在内侧，优先级天然高于外层 tight 约束，`stack_fit_expand_reruns_layout_with_tight_bbox` 一类「显式盒应优先」的用例因此保持绿。
3. **试错结论记入提案（避免重走）**：① 在 `Widget::layout` 末尾整体 `size_ = c.constrain(size_)` → 破坏 `utest_stack` 两条（显式 Fixed 盒被 tight 约束压住）；② 只对 `WrapContent` 轴 `std::clamp(size, c.min, c.max)` → 破坏 `itest_overflow_strategy` 三条（滚动范围算成 0）与 `etest_interaction_flow` 的 win32 一条（`Switch.size(44,24)` 被行 Stretch 的 `min` 撑高，盖住采样点）。故最终形态是「内侧 + 只抬 `min`」。
4. **`primary_display()` 真实化**：`MonitorFromPoint({0,0}, MONITOR_DEFAULTTOPRIMARY)` + `GetMonitorInfoW` + `monitor_dpi`，与 `list_displays()` 共用 `to_display(HMONITOR)`；`id` 用 HMONITOR 句柄值（与 `Surface::display_id()` 同源），`name` 由 `WideCharToMultiByte` 转 UTF-8，`bounds` / `work_area` 保持物理像素。两条入口读取前都先调幂等的 `aurora::enable_dpi_awareness()`。
5. **`monitor_dpi` 三级降级**：`GetDpiForMonitor(MDT_EFFECTIVE_DPI)` → `GetDpiForSystem` → `GetDeviceCaps(hdcMonitor, LOGPIXELSX)` → 96，判据是「返回值 > 0 才算成功」而非「调用未报错」。`resolve_get_dpi_for_monitor()` 用 `LoadLibraryA("shcore.dll")`（不用 `GetModuleHandle`）。
6. **`win32_dpi.h` 同款修正**：`resolve_dpi_api()` 的 `shcore` 取模块改「`GetModuleHandleA` 有则用，否则 `LoadLibraryA`」，使建窗期按落位显示器取 DPI 那一级真正可达。
7. **建窗期工作区裁剪统一单位**：`Win32Host::Impl` 构造里把 `refresh_scale(&wa)` 前移，`SPI_GETWORKAREA` 的物理像素工作区先按 `creation_scale` 折回逻辑再与请求比较。
8. **`DataTable` 收口列宽**：新增私有成员 `effective_widths_` 与私有方法 `column_extent(col)`（未布局时退回声明列宽）；`on_layout` 在声明列宽合计超过 `c.max.width` 时按同一比例收口（`shrink = avail / declared`）并把生效列宽缓存，盒子返回 `c.constrain({min(declared, avail), h})`；`on_paint` 的列宽与文本宽度、表头排序命中的列反查全部改取 `column_extent`，并全程 `push_clip(bounds)` / `pop_clip()`。
9. **不做**：不改 GLFW / X11 / Wayland / macOS 的显示器查询（已在各自后端实现，本批只补 Win32）；不改动 `WindowOptions::size` 的 dp 口径与各后端的换算路径（实测已正确，缺陷只在「建窗前查询不到真实 scale」）；不新增公共 API、不改 `aurora_api.json`；不引入「Win32 显示器查询」的自动化真机门禁（跨显示器 DPI 只能在真机证明，本批以单测的「`primary_display()` 与 `list_displays()` 逐字段自洽」作可回归判据）。

## 验收判据

1. `ninja -C build aurora_test_runner` 通过；`utest_flex_layouter`、`utest_containers`、`utest_data_widgets`、`utest_display`、`utest_stack`、`utest_splitter`、`utest_scroll`、`itest_overflow_strategy`、`etest_interaction_flow` 逐套件全绿。
2. 新增回归用例全绿：(a) `flex_slot_is_tight_so_fixed_siblings_keep_their_place`（Row 300 = 定宽 60 + flex(1) 内容 10 + 定宽 80 → 中间 160、右项 x=220）；(b) `column_flex_slot_fills_so_tail_sits_at_bottom`（Column 100 → 中间 70、尾项 y=90）；(c) `row_expanding_child_keeps_its_slot_between_fixed_siblings`（1180 → 条目 668、详情 x=892 宽 288）；(d) `column_expanding_body_pushes_bottom_bars_to_the_bottom`（700 → 内容区 626、状态栏 y=674）；(e) `data_table_columns_shrink_to_parent_width`（声明和 990、约束 640 → size 640）；(f) `data_table_paint_stays_inside_its_bounds`（800×200 画布，x=700 处底色仍为 255、x=600 处非白）。
3. `primary_display_appears_in_listing` 在 `id >= 0` 分支追加 `bounds` 宽高与 `scale_factor` 与列表中同 id 项逐字段相等的断言；无头环境下 `id < 0` 回退合成屏的既有断言不变。
4. 全量 `aurora_test_runner` 的红项与改动前基线逐条一致（既有顺序相关 flaky 清单不新增一项）：`utest_net_engine`、`utest_inspector_server`、`utest_drag_payload`×2、`utest_coroutine`×4、`utest_async`、`itest_api_json_integrity`。
5. 真机口径（3840×2160 @150%）：`primary_display()` 报 `scale_factor = 1.5`、`bounds = 3840×2160`、`work_area = 3840×2088`、`id` 与 `list_displays()` 的首项相等；请求 1180×760 逻辑的窗口客户区为 1770×1140 物理、`Surface::size()` 为 1180×760。
6. `check_change_proposals`、`check_codespec_xref`、`check_doc_comments`、`check_dpi_single_source`、`check_api_budget`、`check_api_schema_sync`、`check_nolint_layout` 全绿；`clang-format` 与增量 `clang-tidy` 对改动文件零 findings。

## 回写落点

- `codespec/specification/03-layout-render.md`（§3.4 flex 分支的 `cc.main` 取值与「既定槽位 + 两侧落地」说明）
- `codespec/specification/04-widget.md`（§3.4 控件表的 `DataTable` 行：列宽收口与绘制裁剪）
- `codespec/specification/06-app-platform.md`（「z 序、显示器与 DPI」表后新增「显示器与 DPI 的查询面」小节：同源、`scale_factor` 口径、DPI 感知前置、无头回退）
- `codespec/SPECIFICATIONS.md`（若 §5 特性表存在涉及 `DataTable` / 显示器查询的现状行，按其原文口径复核；本批不新增需求编号）
- 版本与发布记录：`Changed` 一条（flex 槽位语义，属行为可见变化）+ `Fixed` 两条（`primary_display()` / 建窗期单位、`DataTable` 收口与裁剪），落 CHANGELOG 的 `[Unreleased]` 节；该文档不属 codespec 树，按 AGENTS.md 硬规则不列为回写落点，本批不单独升 alpha 号。
