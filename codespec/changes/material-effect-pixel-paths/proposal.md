# CHG-157 材质效果原语的像素路径落地

| 字段 | 值 |
|:---|:---|
| 变更编号 | CHG-157 |
| 提出日期 | 2026-12-02 |
| 当前状态 | 已归档 |
| 关联需求 | SPEC.FEAT.RENDER.MATERIAL-EFFECTS.001 |
| 影响面 | `src/aurora/render/painter.cpp`（七枚效果原语由「记录一次 `Warn` 后跳过」改为实际落像素，删除一次性告警助手）、`include/aurora/render/painter.h`（新增私有 `std::vector<std::uint8_t> effect_scratch_`，与既有 `blur_scratch_` 同形态）、`src/aurora/render/detail/`（新增效果内核头）、`tests/unit/utest_render_effects.cpp`、`tests/golden/`（新增效果基线）。**公共 API 签名零变化**：不改 `effects.h` 的参数语义、不改 `CmdKind` / `PaintKind` / `RhiCapabilities`，`aurora_api.json` 预期无差异 |

## 动机

`codespec/changes/material-effects-core/proposal.md` 只落契约层，其「范围拆分」一节把七枚原语的像素实现留给后续提案。当前实状（逐处核对）：

1. `color_matrix_region` 有完整像素实现；其余七枚（形状背景滤镜 / 折射 / 形状阴影 / 渐变描边 / 噪声 / 椭圆填充 / 椭圆描边）在直绘路径 `Warn` 后原样返回，`include/aurora/render/effects.h` 里逐字段冻结的参数与 `src/aurora/widget/widget.cpp` 的绘制分派都成了空转——修饰链能声明、命令能录制回放，但屏幕上什么都没有。
2. 一次性告警助手用的是**整个进程只报第一枚**的形态（单个 `static bool`，首次触发后置位）：七枚原语共享一个开关，实际只有一枚会得到告警，剩下六枚静默降级。这与「不静默产出错误画面」的初衷相悖。
3. `include/aurora/render/effects.h` 各字段已写死形状语义（`respect_shape` 的「形状外不写、不多采」、`spread` 的正负、`edge_width` 的带宽、`inner` 的内侧限定），契约越具体，空转的代价越高：调用方无从区分「参数被忽略」与「效果本就无视觉」。

本提案承接该拆分，把七枚原语的像素实现补齐，并同批删除契约层的降级分支。效果缓存与 GPU 着色器不在本提案范围（见「明确不做」）。

## 变更内容

### 文件布局：修正前序提案的假设

前序提案设想像素实现放独立源文件（`src/aurora/render/effects/`）。落地时该假设不成立：效果原语必须直接读写 `Painter` 的私有帧缓冲与裁剪栈（`pixels_` / `width_` / `scale_` / `clip_stack_` / `has_rounded_clip_` / `shrink_to_clips`），跨翻译单元要么提公开访问器（污染公共 API 面、被 `check_api_budget` 与 `aurora_api_json` 记账），要么加 `friend`（为纯内部切分而扩信任面）。因此沿用仓库既有的第三种形态——**纯函数内核进 `src/aurora/render/detail/` 头，区域循环留在 `painter.cpp`**（同 `src/aurora/render/detail/glyph_blit.h` 与 `include/aurora/render/detail/painter_simd.h` 的分工）：

- `src/aurora/render/detail/effect_kernel.h`：圆角矩形与椭圆的符号距离场、噪声确定性整数哈希、通道混合公式与颜色矩阵的循环不变展开。
- 通道混合公式从 `blend_region` 的 LUT 构造中提出为单一 inline 函数，使 `blend_region` 与噪声档共用同一算式（两条路径不可能口径漂移）。

### 逐原语像素语义

以下「覆盖度」= 形状覆盖度 × 裁剪覆盖度，「退化档」指参数退化为旧原语入参形态时与旧原语**逐位一致**，是每枚原语的第一判据。

1. **形状背景滤镜**：区域盒内依次做「背景模糊 → 颜色调整 → 染色混合」，三步各按覆盖度折算强度；`corner_radius > 0` 且 `respect_shape` 时先快照区域、模糊后按覆盖度把形状外像素还原（形状外不写、不多采）。退化：`corner_radius = 0` 时等价于既有 `blur_region` + `blend_region` 串联。
2. **背景折射**：按「指向盒心的方向 × 边缘带位移」重采样快照，位移在边界处取 `strength`、向内随 `edge_width` 线性衰减到 0；双线性取样并钳制到盒内；`chromatic_shift` 给 R / B 各加 ± 位移。退化：`strength = 0` 或盒面积非法时逐位不变。
3. **形状阴影**：`corner_radius = 0` 且 `spread = 0` 且非内阴影时**直接委托既有矩形阴影**（保证零行为变更）；其余走形状距离场——外阴影按形状外距离衰减、内阴影只写内侧并按内侧深度衰减，`spread` 参与形状外扩。
4. **渐变描边**：`colors` 为空时委托既有单色描边；渐变档按 `angle_deg` 求盒内投影轴，环内像素取渐变样、乘环覆盖度；色标与停靠长度不等或停靠非降序时回落纯色档（不猜意图）。
5. **噪声颗粒**：确定性整数哈希按 `(seed, cell_x, cell_y)` 取灰度值，`cell_size` 决定胞元边长（<1 视同 1），逐通道用与 `blend_region` 同一算式与 `mode` 混合、强度取 `intensity`。退化：`intensity = 0` 逐位不变；同 seed 同参数同输出。
6. **椭圆填充 / 描边**：归一化椭圆距离 `sqrt(nx² + ny²) - 1` 折算到像素距离，覆盖度 `saturate(0.5 - dist)` 与既有扇形/描边同一抗锯齿量化；描边取环带。

### 确定性与观测口径

- 全程 float 逐像素算式固定求值顺序，不引入随机与容器遍历序；效果缓存、并行分带不在本批。
- 直绘路径的「未实现」告警随实现一并删除；`SoftwareRhi` 回放在本批后与直绘**同源同像素**（回放解释点本就是转发回这些原语）。
- GPU 后端对未申报能力位的效果命令必须**可观测**：跳过时让 `FrameStats::skipped_cmds` 自增，并按命令种类各告警一次（前序提案的降级承诺与既有 `skipped_cmds` 字段目前都是空头，本批一并收口）。

### 明确不做

- **像素级效果缓存**：读取「此刻缓冲内容 + 外部裁剪」的效果一旦固化，无法保证「脏区重绘 == 整帧重绘」；仍以独立设计另案处理。
- **GPU 侧效果着色器**：本批只让 GL / wgpu 的降级可观测，不实现任何 GPU 效果路径。
- **`aurora_api.json` 公共面变化**：无新增公共符号，能力位与枚举不动。

## 验收判据

1. 七枚原语各有一条「退化档与既有等价原语逐位一致」或「参数为零/非法时逐位不变」的单测，且**注入一枚会改变输出的变异后该用例必须转红**（等价改写不算有效变异）。
2. 同一命令流经 `replay(Painter &)` 与 `replay(rhi::RhiBackend &)`（`SoftwareRhi`）逐位一致；`utest_render_effects` 原有「跳过 + 像素不变」用例被像素判据替换，不得残留对未实现分支的断言。
3. `tests/golden/` 新增材质效果场景基线（至少覆盖形状背景滤镜、折射、内/外形状阴影、渐变描边、噪声、椭圆填充与描边），默认判据（`AURORA_GOLDEN_MAX_PIXELS = 0`、`AURORA_GOLDEN_MAX_DIFF = 0`）下逐位回归；**既有 golden 全部不变**。
4. 直绘路径不再出现「效果未实现」告警（源码内该助手与其全部调用点一并删除，不留死代码）。
5. GPU 后端：能力位未申报时效果命令使 `skipped_cmds` 自增且逐命令种类告警一次；既有帧统计判据不被削弱。
6. `--target aurora_api_json` 后 `check_api_schema_sync` 无差异；`check_doc_comments`、`check_no_cjk_literals`、`check_code_doc_sync`、`check_change_proposals`、`format-check`、改动 TU 的 `lint` 与全量 `ctest --preset ninja-test` 全绿。

## 回写落点

- `codespec/specification/03-layout-render.md` §11：把「像素实现待后续提案 / 记录一次 `Warn` 后跳过」改为已落地口径，并补七枚原语的像素语义、退化等价与确定性算式；§8 原语表同步。
- `codespec/ARCHITECTURE.md` §11 不变量 22 与 §14.6 门禁矩阵行：效果命令族从「契约」扩到「像素实现 + golden」。
- `codespec/specification/04-widget.md` §6.4、`codespec/specification/07-environment-modifier.md` §7：效果修饰节点的实际视觉语义（不再空转）。
- 根目录 CHANGELOG.md 的 Unreleased 节：新增能力与行为变更（原先静默无效果，现在会落像素）。
- `codespec/changes/material-effects-core/proposal.md`：状态流转与「像素实现由后续提案承接」的指认。
