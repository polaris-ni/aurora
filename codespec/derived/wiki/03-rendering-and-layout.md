# 布局、渲染、几何与资产管线

> 衍生物（LLM 编译层）· 非契约 · 快照 2026-12-30 · 权威来源见文末

## 1 布局

- 布局是自顶向下的约束求解：父级下发 `Constraints`，子级回报尺寸，支持 Flex 与 Grid 算法。
- **强类型几何**：`Length` / `Color` / `Size` / `Point` 为强类型；禁止 `Length(int)` 隐式转换。字面量经 `au::literals` 使用（`100_dp`、`16_ms`、`0xRRGGBB_rgb`），`px(100)` 与 `100_dp` 互补；禁止头文件全局 `using`，字面量只在 TU 内按需引入。
- **几何权威在 `Node`**：`Widget` 不持有几何缓存；布局结果与绘制、命中共享同一几何真源。
- **`RelayoutBoundary` 语义**：置位控件成为显式重排边界，布局脏冒泡在边界截断并走局部重排；但布局缓存的向上失效一路到根。`Scroll` 不得无条件置此标志，否则内容切换的脏冒泡会被截断。

## 2 渲染管线

- 控件树 → 布局 → 录制 `DisplayList`（绘制命令唯一来源）→ `RhiBackend` 回放 → `Surface`。
- 纯软件 `Painter` 经 `SoftwareRhi` 消费命令，是像素输出的唯一参考实现（golden SSOT）；GPU 后端（OpenGL 3.3 core 的 `GpuGlRhi`、经 wgpu-native 的 `WgpuRhi`）默认 OFF，与软件路径逐公式同源，失败自动回退软件。
- 确定性契约：相同控件树 + 尺寸 → 相同像素输出；`HeadlessSurface` 提供可比对的快照，用于 golden 回归。
- 文字渲染由内置字体引擎负责（字体加载、字形栅格、排版与回退）；图像编解码、缩放与缓存属于 `image/`。

## 3 音频与媒体

`media/` 下的音频层采用 Web Audio 语义节点图（源、滤波、混合、分析等节点与图调度），设备层覆盖 WASAPI / ALSA / CoreAudio / 浏览器 Web Audio 四端；由 `AURORA_ENABLE_AUDIO` 开关控制。

## 4 资产管线（`asset/`）

- 逻辑路径 + 清单 schema 1：资源请求按变体打分选择，`AssetLease` 管理生命周期与缓存，支持热重载与适配器（render / i18n / icon / `ImageView::from_asset`）。
- `AUPK v1` 是打包格式（固定 magic bytes，manifest 记录字节数），由 `aurora_assets scan / pack / embed / verify / list / extract / watch` 工具链与 `AuroraAssets.cmake` 助手消费。
- `AssetRequest` 是值类型；`tags` 匹配语义为「请求集合 ⊆ 条目集合」。

## 5 权威来源

- [`03-layout-render.md`](../../specification/03-layout-render.md)：布局协议、Flex/Grid、Painter、字体引擎、Surface 与后端、音频图。
- [`10-asset.md`](../../specification/10-asset.md)：资产路径、清单、AUPK、生命周期、热重载、适配器与工具。
- [`ARCHITECTURE.md`](../../ARCHITECTURE.md) §8 渲染与布局、§11 设计不变量。
- [`CODING_STANDARDS.md`](../../CODING_STANDARDS.md) 中的强类型几何与字面量纪律。
