# CHG-158 材质效果的 GPU 路径

| 字段 | 值 |
|:---|:---|
| 变更编号 | CHG-158 |
| 提出日期 | 2026-12-03 |
| 当前状态 | 已归档 |
| 关联需求 | SPEC.FEAT.RENDER.MATERIAL-EFFECTS.001 |
| 影响面 | `src/aurora/render/gpu/gpu_gl_rhi.cpp`、`src/aurora/render/gpu/wgpu_rhi.cpp`（八类效果命令由「按能力位降级跳过」补齐为实路径）、`include/aurora/render/rhi/rhi_backend.h`（能力位注释口径，字段不变）、`codespec/specification/03-layout-render.md` §8.7 / §8.8 / §11、`codespec/ARCHITECTURE.md` §14.6、`tests/unit/utest_rhi.cpp`、`tests/unit/utest_wgpu_rhi.cpp`、`tests/integration/itest_gl_golden.cpp`、`tests/integration/itest_wgpu_golden.cpp`、`tests/support/gpu_golden_scenes.h`、根目录 `CHANGELOG.md`。公共 API 形状不变，`aurora_api.json` 预期无差异 |

## 动机

材质效果的命令契约与软件像素路径均已落地：`include/aurora/render/effects.h` 冻结参数，`src/aurora/render/painter.cpp` 与 `src/aurora/render/detail/effect_kernel.h` 给出软件基准，`DisplayList` 可录制回放。GPU 侧仍停在「可观测降级」：`GpuGlRhi` / `WgpuRhi` 对 `BackdropFilter` / `Refraction` / `ColorMatrix` / `Noise` / `ShadowSDF` / `BorderGradient` / `Ellipse` / `EllipseStroke` 一律计入 `FrameStats::skipped_cmds` 后跳过，`RhiCapabilities` 的四个区域效果位恒 `false`。应用在 GPU 上屏路径上只能整族降级，与「一份 spec、两端同源解释」的目标相差最后一环。

本提案只补 GPU 解释路径，不改公共参数、不改软件语义、不做效果缓存。

## 变更内容

### 通路复用

- **GL 3.3 core（无 compute）**：沿用既有区域效果 pass 机制——`flush_and_resolve` 把 MSAA 内容 resolve 成可采样纹理，`draw_effect_quad` 即时绘制单 quad，`canvas_blend_mask` / `layer_blend_mask` 承担画布与层重定向两档。新增的每个效果是 `Pipeline` 之外独立的片元程序（与 Blur / Blend / Mask 同形态），uniform 走既有逐命令上传路径。
- **wgpu**：沿用 `PipeId` + `canvas_blend_mask` / `layer_blend_mask` 双档。区域效果优先复用 compute 区域 dispatch（`cs_*`，`fx_compute_pipe_of` 分发），compute 不可用（GLES 后端 / 管线创建失败）时回落片元 A/B 两遍结构，与 Blur / Blend / Mask 的既有分工一致。
- 两类后端都不改批切分、不改 MSAA 目标结构、不改层捕获协议；效果命令仍是「先 flush 再执行」。

### 逐效果实现

- **颜色矩阵**：作为参考效果先闭环。片元/计算内核按 `ColorMatrix::m` 的 20 个系数做 sRGB 域乘加、`clamp [0,1]`、`+0.5` 截断量化，强度按 `p + int(s × (n − p))` 向零截断插值；区域与裁剪口径同软件 `color_matrix_region`。GL 与 wgpu 两侧都以它验证「命令 → 区域 pass → 回写 → 像素对齐」的整条链。
- **噪声**：GLSL / WGSL 以 `uint` 复刻 `detail::mix_u32` 与 `noise_byte` 的混淆算式（`seed / cell_x / cell_y` 三输入、最高字节取值），逐通道用 `detail::blend_channel` 同式的整数混合；胞元坐标按绝对物理像素求，保证同一区域不随脏区收缩位移。
- **背景滤镜**：复用既有两遍 box blur 产生模糊快照，再以「颜色调整 → 染色混合」的复合片元程序按覆盖度折算三段强度；`respect_shape` 的形状外像素不写、不参与模糊采样，与软件的快照口径一致。
- **折射**：以效果前快照为源做「指向盒心 × 边缘带衰减」双线性重采样，`chromatic_shift` 给 R / B 各加 ± 位移；`strength = 0` 或非法区域走逐位不变早退。
- **形状阴影 / 渐变描边**：`ShadowSDF` 在既有 Shadow 管线上扩形状距离场（圆角、`spread`、`inner` 内侧限定）；`BorderGradient` 在既有 Border / Grad 的色标池之上按 `angle_deg` 求投影轴，非法停靠回落纯色档，与软件退化档逐位等价。
- **椭圆填充 / 描边**：以盒内 SDF 片元输出覆盖度 `saturate(0.5 − dist)`，距离口径复用 `detail::sd_ellipse` 的归一化近似；描边取环带，抗锯齿量化与既有扇形 / 圆角盒同一形式。

### 能力位与降级

`RhiCapabilities` 的四个区域效果位按**逐效果**翻真：某一效果在 GL 与 wgpu 两条实路径都通过像素判据后才置 `true`；尚未完成的效果位保持 `false`，继续走既有 `skipped_cmds` 自增与逐 `CmdKind` 一次 `Warn` 的可观测降级。软件后端恒 `true` 的口径不变。`ShadowSDF` / `BorderGradient` / `Ellipse*` 没有独立能力位，随对应几何管线的实现一并生效。

### 像素口径

- 软件 golden 仍是唯一 SSOT，既有基线逐位不变；GPU 判据走 `golden::compare_gpu_tolerance`（单通道容差 `tol = 48`，差异像素预算按场景显式申报），GPU 输出永不回写基线。
- 新增材质效果场景进 `tests/support/gpu_golden_scenes.h` 的共享装配，`itest_gl_golden` 与 `itest_wgpu_golden` 共用同一场景来源，避免两后端各写一份。

### 明确不做

- **像素级效果缓存**：与软件侧同一理由，缓存一致性需独立设计，不在本提案。
- **修改软件像素语义**：GPU 只追软件基准；任何「GPU 更好看」的差异都按容差预算显式申报，不反向改软件公式。
- **批切分 / MSAA / 层捕获重构**：效果命令沿用现有 flush 边界，不引入新的帧结构。
- **性能门槛与材质基准**：本提案只保正确性与可观测性，性能数字另案。

## 验收判据

1. 颜色矩阵参考闭环：GL 与 wgpu 离屏读回帧与软件基线在 `compare_gpu_tolerance` 的申报容差与预算内；恒等矩阵与 `strength = 0` 逐位不变。
2. 每完成一枚区域效果，其能力位在两条 GPU 路径都置 `true`；未完成的效果位仍 `false`，`skipped_cmds` 与首次 `Warn` 判据不被削弱（`utest_rhi` 的 FakeGl 桩、`utest_wgpu_rhi` 的离屏设备帧用例）。
3. `itest_gl_golden` / `itest_wgpu_golden` 新增材质效果场景，场景装配与预算单源；既有 GPU 场景与全部软件 golden 不变。
4. 层重定向档（`layer_stack` 非空）与画布档走了同一效果语义，至少各有一条用例覆盖。
5. `check_api_schema_sync` 无差异；`check_doc_comments`、`check_code_doc_sync`、`check_change_proposals`、`format-check`、改动 TU 的 `lint` 全绿；`ctest --preset ninja-test` 全绿（无 GPU 设备的腿按既定 `AURORA_TEST_SKIP` 口径）。

## 回写落点

- `codespec/specification/03-layout-render.md` §11：效果能力的 GPU 申报矩阵与逐效果实路径口径；§8.7 / §8.8：GL / wgpu 的效果 pass 结构与 compute / 片元兜底分工。
- `codespec/ARCHITECTURE.md` §14.6：效果命令族门禁矩阵补 GPU 像素判据。
- `codespec/specification/08-tooling.md` §8：材质效果场景进 GPU 容差层与场景预算表。
- 根目录 CHANGELOG.md 的 Unreleased 节：按实际翻真的能力位逐条记账。
- `codespec/changes/material-effects-core/proposal.md` 与 `codespec/changes/material-effect-pixel-paths/proposal.md`：状态与后续承接指认同步。
