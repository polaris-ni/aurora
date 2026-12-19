# CHG-156 材质效果原语与效果命令契约

| 字段 | 值 |
|:---|:---|
| 变更编号 | CHG-156 |
| 提出日期 | 2026-12-01 |
| 当前状态 | 已归档 |
| 关联需求 | SPEC.FEAT.RENDER.MATERIAL-EFFECTS.001 |
| 影响面 | 新增公共头 effects.h（计划新增于 include/aurora/render/）；`include/aurora/render/painter.h` 声明、`include/aurora/modifier/modifier_base.h` 的 `PaintKind`、`include/aurora/modifier/modifier.h` 工厂、`include/aurora/render/display_list.h` 命令与数据池、`include/aurora/render/rhi/rhi_backend.h` 能力位；`src/aurora/render/painter.cpp`、`src/aurora/render/display_list.cpp`、`src/aurora/render/rhi/software_rhi.cpp`、`src/aurora/widget/widget.cpp` 分派。全部为加法：不改既有符号签名，既有 `golden` 逐位不变，`aurora_api.json` 只增不改 |

## 动机

现有 API 能拼出玻璃的近似外观，但拼不出可声明、可回放、可跨后端对齐的材质效果。缺口逐条对应当前头文件，不含推测：

1. **背景模糊只吃矩形。** `Painter::blur_region(const Rect &, float)` 与 `Modifier::backdrop_filter(float)` 只有矩形与半径，圆角或胶囊形背景只能扩大模糊区再叠遮罩，边缘会带出矩形外像素。
2. **没有颜色调整。** `BlendMode` 现有八个值（Normal / Multiply / Screen / Overlay / Darken / Lighten / Difference / Exclusion），表达不了饱和度、亮度、对比度这类通道级变换。
3. **阴影没有形状语义。** `Painter::draw_shadow(const Rect &, float, float, float, Color)` 与 `Modifier::shadow(...)` 只接收矩形，圆角卡片的投影仍是方角；没有内阴影，也没有 `spread`。
4. **描边只有单色。** `Painter::draw_rounded_border(const Rect &, float, float, Color)` 与 `Modifier::border(float, Color)` 无法表达渐变描边或双色强调边。
5. **缺少折射、噪声与椭圆原语。** `refract_region` / `noise_region` / `fill_ellipse` / `stroke_ellipse` 在 `include/` 与 `src/` 均无定义。
6. **效果参数无法进入命令流。** 上述能力即便补齐，若只停留在 `Painter` 直绘，就无法经 `DisplayList` 录制回放，也无法让 GPU 后端与软件路径解释同一份参数。

目标是把「效果参数」提升为可回放的公共契约：一份 `spec`、一条命令、两端同源解释，软件路径作为唯一像素基准。像素级缓存、各效果的 GPU 着色器与性能基准不在本提案范围，见「变更内容」末尾的拆分说明。

## 变更内容

### 范围拆分

本提案只落**契约层**：公共参数类型、`Painter` 声明、`Modifier` 工厂、`PaintKind` / `CmdKind` 扩展、双端回放骨架、后端能力位，并用色彩矩阵作为参考效果证明闭环。各效果的像素实现与 GPU 路径由后续两份提案承接（待建，不在本次落库）：

- 效果实现：形状背景滤镜、折射、形状阴影、渐变描边、噪声、椭圆。
- 缓存与观测：效果缓存、材质基准、性能门槛。

这样拆的原因是共享文件（`display_list.h`、`modifier_base.h`、`rhi_backend.h`）必须一次改完并冻结；若把十一个并行工作包塞进一份提案，任何一处参数补漏都会迫使全体重开共享文件。

### 共享文件冻结与实现分文件

契约层一次性完成以下改动，此后视为冻结：

- `display_list.h`：追加全部新 `CmdKind` 与 `DrawCmd` 所需索引字段，大参数走既有 `float_pool`（`add_floats`）与 `color_pool`（`add_colors`），不新增通用 blob 通道。
- `modifier_base.h`：`PaintKind` **只追加**，不改既有枚举值（`utest_modifier_base` 钉死 0–10 的数值）。
- `rhi_backend.h`：`RhiCapabilities` 追加能力位。
- `widget.cpp`：绘制分派对全部新 `PaintKind` 一次写全。

各效果的像素实现由后续提案承接（已落地，见 codespec/changes/material-effect-pixel-paths/proposal.md），且落地形态不是独立源文件而是 detail 纯函数内核加 painter.cpp 的区域循环——理由与判据见该提案的「文件布局」一节；共享文件未再改动。契约层未实现的命令在直绘路径记录一次 `Warn` 并跳过（不画、不改像素），**不做 Debug 断言**——断言会击穿 DisplayList 回放 GPU 录制命令的场景，避免静默产出错误画面即可。

### 公共类型（草案，评审后定稿）

新增公共头 effects.h（计划新增于 include/aurora/render/），进伞头与 umbrella 基线：

```cpp
namespace aurora {

/// @brief sRGB 空间 4x5 颜色矩阵（行主序，第 5 列为偏移），共 20 个标量。
struct ColorMatrix {
    std::array<float, 20> m{};
    [[nodiscard]] static auto identity() -> ColorMatrix;
    [[nodiscard]] static auto saturation(float s) -> ColorMatrix;
    [[nodiscard]] static auto brightness(float b) -> ColorMatrix;
    [[nodiscard]] static auto contrast(float c) -> ColorMatrix;
};

struct ColorAdjust {
    float saturation = 1.0F;
    float brightness = 0.0F;
    float contrast = 1.0F;
    [[nodiscard]] auto matrix() const -> ColorMatrix;
};

struct BackdropFilterSpec {
    float blur_radius = 0.0F;
    ColorAdjust adjust{};
    Color tint{};
    float tint_strength = 0.0F;
    BlendMode tint_mode = BlendMode::Overlay;
    float corner_radius = 0.0F;
    bool respect_shape = true;
};

struct RefractionSpec {
    float corner_radius = 0.0F;
    float edge_width = 14.0F;
    float strength = 10.0F;
    float chromatic_shift = 0.0F;
    bool respect_shape = true;
};

struct ShadowSpec {
    float offset_x = 0.0F;
    float offset_y = 2.0F;
    float blur = 4.0F;
    float spread = 0.0F;
    float corner_radius = 0.0F;
    bool inner = false;
    Color color{0, 0, 0, 64};
};

struct BorderSpec {
    float width = 1.0F;
    float radius = 0.0F;
    Color color{};
    std::vector<Color> colors{};
    std::vector<float> stops{};
    float angle_deg = 0.0F;
};

struct NoiseSpec {
    float intensity = 0.0F;
    float cell_size = 1.0F;
    std::uint32_t seed = 0;
    BlendMode mode = BlendMode::Overlay;
};

}  // namespace aurora
```

编码口径：四个 `ColorMatrix` 行即 20 个标量，全部进 `float_pool`，不做「前置若干 + 剩余标量」的混合编码——混合编码会在回放端引入第二套解析路径，与「同一命令流、同一解释点」相悖。

### `Painter` 声明

```cpp
auto backdrop_filter_region(const Rect &region, const BackdropFilterSpec &spec) -> void;
auto refract_region(const Rect &region, const RefractionSpec &spec) -> void;
auto color_matrix_region(const Rect &region, const ColorMatrix &matrix, float strength = 1.0F) -> void;
auto noise_region(const Rect &region, const NoiseSpec &spec) -> void;
auto draw_shadow(const Rect &shape, const ShadowSpec &spec) -> void;
auto draw_rounded_border(const Rect &shape, const BorderSpec &spec) -> void;
auto fill_ellipse(const Rect &bounds, Color color) -> void;
auto stroke_ellipse(const Rect &bounds, float thickness, Color color) -> void;
```

全部为新增重载，既有 `blur_region` / `draw_shadow` / `draw_rounded_border` 签名与语义不动。旧调用与新 `spec` 的等价关系：`ShadowSpec{}` 与 `Modifier::shadow()` 的默认值一致（偏移 0/2、模糊 4、`Color(0,0,0,64)`），`BorderSpec{}.width = 1.0F` 与 `border(1.0F, c)` 对应。

### `Modifier` 工厂

```cpp
[[nodiscard]] auto backdrop_filter(const BackdropFilterSpec &spec) const -> Modifier;
[[nodiscard]] auto refraction(const RefractionSpec &spec) const -> Modifier;
[[nodiscard]] auto color_matrix(const ColorMatrix &matrix, float strength = 1.0F) const -> Modifier;
[[nodiscard]] auto noise(const NoiseSpec &spec) const -> Modifier;
[[nodiscard]] auto shadow(const ShadowSpec &spec) const -> Modifier;
[[nodiscard]] auto inner_shadow(const ShadowSpec &spec) const -> Modifier;
[[nodiscard]] auto border(const BorderSpec &spec) const -> Modifier;
```

均为 `Paint` 类节点（`kind() == Kind::Paint`），不参与测量、不新增子节点，因此不触碰布局父链与 `child_nodes()` 的引用返回契约。

### 命令与双端回放

`CmdKind` 追加 `BackdropFilter`、`Refraction`、`ColorMatrix`、`Noise`、`ShadowSDF`、`BorderGradient`、`Ellipse`、`EllipseStroke`。形状半径、`spread`、`inner`、`strength` 等标量沿用 `f0..f3`；矩阵、色标、停靠走 `float_pool` / `color_pool`。

`DisplayList::replay(rhi::RhiBackend &)` 与 `replay(Painter &)` 都经 `SoftwareRhi::submit`，故只需在 `SoftwareRhi` 补齐 `switch` 分支，两条回放路径自动同源。GPU 后端按能力位解释，未实现时跳过并 `Warn`。

### 能力位与降级

`RhiCapabilities` 追加 `backdrop_filter`、`refraction`、`color_matrix`、`noise` 四位。这里有一个必须同批处理的既有约定：该结构注释写着「软件后端全 false」，但新能力位的语义是「后端能否兑现该效果」，`SoftwareRhi` 必须为 `true`。落地时同批更新该注释，并在 `SoftwareRhi::capabilities()` 中显式置位，否则软件路径会被自己的降级逻辑跳过。

`Surface` 层不新增查询入口：现状只有 `gpu_backend()` 二值挂点，能力位由 `RhiBackend::capabilities()` 提供，调用方先拿到后端指针再查询。

降级矩阵：能力位为 `false` 时命令跳过并记录一次 `Warn`（沿用现有后端 bool 位或键集合的一次性告警做法，不引入时间窗限流器）；几何与渐变不受影响。软件后端恒为 `true`，故软件 `golden` 不经过降级分支。

### 明确不做

- **像素级效果缓存。** 背景效果读取的是「此刻缓冲内容 + 外部裁剪」，固化后无法保证「脏区重绘 == 整帧重绘」。缓存须以「缓存参数/几何」或「新命令延时解释」实现，留待第二份提案，并先定义与 `cache_layer`、DisplayList 缓存的优先级。
- **`PushClipPath` 与任意路径裁剪。** 与既有非目标一致：异形用 `Mask`。现有 `push_clip` / `push_clip_rounded` 已由 `Window::run_paint` 注入脏区裁剪并配套 `skip_dl_record`，不在其上再叠一层。
- **形状化命中。** 命中仍按布局盒与 `on_hit_test` 扩展点，效果参数不参与命中。原草案「命中只认效果形状」的表述删除。
- **新增门禁脚本。** 验证走现有 `utest_*` / `itest_*` / `golden`，不新增 `check_*`，也不改 `declared_gates.txt`。
- **独立 Metal / D3D12 后端。** 仓库只有 `GpuGlRhi` 与 `WgpuRhi`，后者经枚举选择底层 API；本提案只对这两条路径提要求。
- **语言规则。** 注释与 `codespec/` 文档用中文，代码字面量一律英文（`CODING_STANDARDS.md` §14 LIT-1）。

## 验收判据

1. `check_change_proposals`、`check_api_schema_sync`、`check_umbrella_header`、`check_no_cjk_literals`、`check_doc_comments` 全绿；`aurora_api.json` 差异仅新增项。
2. `tests/golden/` 下现有基线在默认判据（`AURORA_GOLDEN_MAX_PIXELS=0`、`AURORA_GOLDEN_MAX_DIFF=0`）下逐位不变。
3. `utest_modifier_base` 中 `PaintKind` 的 0–10 数值断言不变，新值只出现在 11 及之后。
4. 色彩矩阵参考效果：`ColorMatrix::identity()` 与 `ColorAdjust{}` 输出逐位不变；`saturation(0)` 三通道相等；LUT 与整数公式逐位一致；越界夹取有负向用例。
5. 同一命令流经 `replay(Painter &)` 与 `replay(rhi::RhiBackend &)`（`SoftwareRhi`）输出逐位一致。
6. 契约层未实现的命令直绘路径记录一次 `Warn` 且像素不变（含 Debug 构建，不设断言）；有单测覆盖该分支。
7. `SoftwareRhi::capabilities()` 四位为 `true`；GL / wgpu 未实现时置 `false`，降级路径有单测且 `Warn` 只发一次。
8. 新增头可被消费者单独 include 并编译，进伞头基线后 `check_umbrella_header` 通过。

## 回写落点

- `codespec/specification/03-layout-render.md`：新增效果命令与参数、双端回放、能力位与降级矩阵、颜色矩阵的 sRGB 与 LUT 口径。
- `codespec/specification/04-widget.md`：修饰链新属性、绘制管线归属、命中仍按布局盒的明确表述。
- `codespec/specification/07-environment-modifier.md`：三段式绘制中新增效果节点的位置与链序语义。
- `codespec/ARCHITECTURE.md`：设计不变量（效果区域级、只写一次、不回采）与门禁矩阵。
- `codespec/SPECIFICATIONS.md`：§5 特性表新增需求行，并把本提案「关联需求」回填为真实 `SPEC.*` 编号。
- `codespec/CONCEPTS.md`：与 Flutter `BackdropFilter`、Win2D Acrylic 的语义对照与差异说明。
