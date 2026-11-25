# CHG-093 X11Surface 补齐窗口拖拽移动与边缘缩放覆写

| 字段 | 值 |
|:---|:---|
| 变更编号 | CHG-093 |
| 提出日期 | 2026-11-25 |
| 当前状态 | 已归档 |
| 关联需求 | 无 |
| 影响面 | `include/aurora/window/x11_surface.h` 新增两枚 `Surface` 覆写声明；`src/aurora/window/x11_surface.cpp` 的 `Impl::send_moveresize` 提取与两枚公共方法实现；`codespec/specification/07-environment-modifier.md` 的 CSD「控件侧消费现状」段与 `codespec/specification/06-app-platform.md` 的 GPU 上屏面现状段；根目录变更记录的 Unreleased Fixed 条目。不改 CSD 热区既有路径、不改公共类型、不改其它后端。 |

## 动机

1. **CSD 控件发起的拖拽在 X11 上静默失效。** `TitleBar` 空白区调 `WindowChrome::begin_move`、`WindowResizeGrip` 调 `begin_resize`，二者经 `Window`/`Surface` 虚方法下到后端；Win32 / Wayland / macOS / `WgpuWin32Surface` 都已覆写，`X11Surface` 与 `WgpuX11Surface` 落 `surface.h` 的基类空实现——X11 上有 CSD 自绘装饰却拖不动窗、拖边无反应。规格 `07-environment-modifier.md` 已如实记「X11 仍未覆写」为真实缺口，本批兑现它。
2. **X11 已有现成协议通道，只差公共面接线。** `Impl` 早已 intern `_NET_WM_MOVERESIZE` 原子、CSD 自绘标题栏的 Press 派发栈内就在用它发移动/八向缩放请求（lambda `csd_send_moveresize`）。把这条通道收敛为 `Impl::send_moveresize` 方法后，公共两槽可直接复用，不引入第二套协议代码。

## 变更内容

### 1 提取 `Impl::send_moveresize`

把构造函数内的 `csd_send_moveresize` lambda 原样提为 `X11Surface::Impl::send_moveresize(int direction, int x_root, int y_root) const`，构造内的调用点改为转调该方法。ClientMessage 的组装与发送逐字不变（仅 `d.` 前缀去掉），CSD 既有路径行为零变化。

### 2 公共两槽覆写

`X11Surface::begin_window_move()` / `begin_window_resize(WindowResizeEdge)` 在 `dpy`/`win` 已建成时，用 `XQueryPointer` 现取指针屏幕坐标，经 `send_moveresize` 发请求：移动用方向码 8；缩放按 `WindowResizeEdge` 紧凑序映射到 EWMH `_NET_WM_MOVERESIZE` 方向码（TL=0 / T=1 / TR=2 / RIGHT=3 / BR=4 / BOTTOM=5 / BL=6 / LEFT=7，freedesktop wm-spec §4.3），与 CSD 热区 `zone_to_moveresize` 同口径。`None` 越界值与窗口/连接未建成时安全 no-op。

两项都由控件在 Press 派发栈内同步调用，指针位置即触发键位置，`XQueryPointer` 现取与 CSD 路径用 `ev.xbutton.x_root` 同源；`XQueryPointer` 返回 `False`（指针不在该窗口所在屏幕）时不发请求。

### 3 回写规格与变更记录

`07-environment-modifier.md` CSD 段把「X11 仍未覆写两槽」改为「已覆写、经 `_NET_WM_MOVERESIZE` 转发」。Unreleased Fixed 记一条。

### 4 不变面

不改 CSD 自绘标题栏/内缘热区的既有拖拽路径（只把 lambda 提成方法），不改 `WindowResizeEdge` / `WindowChrome` 公共契约，不改 `WgpuX11Surface`（其转发 `X11Surface` 宿主，自动继承本能力）。

## 验收判据

1. **覆写真实编译**：以 `AURORA_BACKEND_X11=ON` 构建 `aurora`，`x11_surface.cpp` 真编通过；obj 符号表含 `X11Surface::begin_window_move` / `begin_window_resize` 与 `Impl::send_moveresize`。
2. **公共入口接线**：`utest_window_chrome.chrome_forwards_move_and_resize_edge` 全绿（控件→`Surface` 转发路径不变），`utest_native_surfaces.window_resize_edge_enum_order_contract` 全绿（映射所依赖的枚举序未变）。
3. **方向码口径**：`begin_window_resize` 的映射表逐槽等于 EWMH 标准方向码（对照 wm-spec §4.3 与 CSD `zone_to_moveresize` 同一组值），`None` 与越界值 no-op。
4. 格式 dry-run 通过；文档门禁（`check_codespec_xref` / `check_code_doc_sync` / `check_change_proposals`）全绿；增量 clang-tidy 改动 TU 零 finding。

## 回写落点

- `codespec/specification/07-environment-modifier.md` CSD「控件侧消费现状」段与 `Surface` 覆写分布段：X11 两槽从缺口改为已覆写。
- `codespec/specification/06-app-platform.md` §2「GPU 上屏面的窗口模式转发现状」段：X11 宿主拖拽两槽由「未覆写」改为「已覆写、GPU 面经宿主继承」。
- 根目录变更记录 Unreleased Fixed 节记一条。
- 本提案在判据齐备后流转至已归档。

## 实施记录（2026-11-25）

- `src/aurora/window/x11_surface.cpp`：`Impl::send_moveresize` 提取自构造内 lambda；新增 `begin_window_move` / `begin_window_resize` 两枚覆写，经 `XQueryPointer` 取指针屏幕坐标后发 `_NET_WM_MOVERESIZE`。
- `include/aurora/window/x11_surface.h`：两枚覆写声明。
- 方向码依据：freedesktop wm-spec §4.3（`_NET_WM_MOVERESIZE` 常量表）；与本文件 CSD `zone_to_moveresize` 同组值。
- 判据证据：见工作日志。
