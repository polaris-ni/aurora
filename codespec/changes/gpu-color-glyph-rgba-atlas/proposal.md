# CHG-181 GPU 后端彩色字形原生渲染：RGBA8 图集页与独立彩色管线

| 字段 | 值 |
|:---|:---|
| 变更编号 | CHG-181 |
| 提出日期 | 2026-12-22 |
| 当前状态 | 实施中 |
| 关联需求 | 无 |
| 影响面 | `src/aurora/render/gpu/gpu_gl_rhi.cpp`（双格式字形页、彩色页字节预算池、TextColor program/管线、片元 `.bgra` swizzle、发射回调彩色分支）、`src/aurora/render/gpu/wgpu_rhi.cpp`（同口径 WGSL / `PipeId::TextColor` / `RGBA8Unorm` 页与字节预算池）、`tests/unit/utest_gpu_gl_rhi.cpp` + `tests/unit/utest_wgpu_rhi.cpp`（fake 驱动桩断言）、`tests/support/gpu_golden_scenes.h` + `tests/integration/itest_gl_golden.cpp` + `tests/integration/itest_wgpu_golden.cpp`（彩色字形容差场景）；**不改** `include/aurora/` 下任何公共头、`RhiCapabilities` 能力位、`GlyphAtlas` 接口、`FontEngine` 彩色判定与缓存分键、软件混合路径、`aurora_api.json` |

## 动机

1. **三后端观感不一致**：软件 `Painter` / `HeadlessSurface` / 离屏导出已完整兑现彩色字形（用字形自身颜色、CBDT 按最近 strike 重采样、预乘 BGRA 线性空间混合），但 GL 与 wgpu 两个 GPU 后端仍明确降级——取 alpha 当覆盖度、用文字色填成单色剪影。同一段 emoji 文本在软件路径是彩色、在有 GPU 的窗口里是单色，属于用户可见的功能缺口。
2. **根因是图集与管线只有 A8 一种形态**：GPU 字形页纹理固定为 R8（wgpu 为 `R8Unorm`），Text 片元采样 `.r` 乘顶点色；`emit_text_glyphs` 发射回调对 `Mode::Color` 条目逐像素抽 alpha 构造伪灰度条目，颜色在进入 GPU 前已被丢弃。软件路径的彩色语义（预乘源、不乘文字色、不进 LCD、不合成粗体）已经定稿，GPU 侧缺的只是承载同一份 BGRA 位图的页格式与混合管线。
3. **现成结构使改动可局部化**：字形槽键在 `FontEngine` 构造时已含模式位（Gray/Lcd/Color），彩色与灰度天然不会互相命中；GPU 页式架式打包、LRU 淘汰、跨页断批、超大字形专用页均已实现，只需让页携带格式、按模式分池，并追加一条不乘文字色的管线。无需触碰公共 API、能力位或软件路径。
4. **对齐既有容差策略**：GPU 与软件本就不是逐位关系（AA 与 resolve 口径不同），仓库已有「软件逐位 SSOT + GPU 容差 golden」双层判据和按后端各自申报预算的先例。彩色字形沿用同一策略：验色相与「文字色不改变像素」的语义，不承诺与软件逐位一致。

## 变更内容

### GL 后端：双格式页 + TextColor 管线

1. `Pipeline` 枚举尾部追加 `TextColor`（不改既有值）；新增独立 program 与 GLSL 片元，沿用 `u_atlas` / `u_clip` / `u_clip_ctl` uniform 集及既有圆角裁剪 SDF 与物理像素 1:1 采样（NEAREST、texel 中心）；`flush_batch` 增 `TextColor` 分支负责绑定 program 与 uniform。片元语义明确定为**忽略 `v_color.rgb`、仅取 `v_color.a`**：`vec4 tex = texture(u_atlas, v_uv).bgra; float f = v_color.a * cov; out = vec4(tex.rgb * f, tex.a * f);`。依据：全局 `global_alpha_` 与图层 alpha 已由 `bake_alpha(cmd.color, alpha)` 写入 `v_color.a`，若整条忽略 `v_color`，`set_alpha()` 与 `Layer` 透明度会静默失效。
2. 混合走既有 PMA 语义（`ONE` / `ONE_MINUS_SRC_ALPHA`）而非直色 `SRC_ALPHA`：`BatchKey` 只增可区分 `TextColor` 的管线标识并复用既有 `blend_pma = true`（Image 管线断批先例），不新增 PMA 字段，避免两份 PMA 语义漂移；字体颜色在彩色路径不参与任何通道运算。
3. `GlyphPage` 扩格式字段；`acquire_glyph_slot` 按 `Mode::Color` 选 RGBA8 页、按 `Mode::Gray` 选 R8 页。上传**字节原样直传、零重排**：页建 RGBA8 纹理，BGRA 字节按原序写入，由片元 `.bgra` swizzle 还原（GLSL ES 3.0 / WGSL 均支持，现代 GPU 免费）；不需要 `GL_BGRA` 外部格式，命中路径零拷贝、未命中路径是纯 `memcpy`，无任何 CPU 交换循环或暂存状态。
4. 页面几何与失败口径：页容量（1024 / 上限 2048）、LRU、超大字形专用页与「放不下即放弃、pen 照常推进」与 R8 页一致；淘汰页时清掉该页全部槽位，重建时按新格式重定义纹理存储。**彩色页池以字节预算封顶**：「彩色图集总内存 ≤ 16 MB」，任何页型（1024 常规页 4 MB / 2048 超大专用页 16 MB）放置后若超预算即按 LRU 淘汰最旧页直到回到预算内（不淘汰本次刚放入的页；单页 2048² × 4 B 恰为 16 MB ⇒ 超大页独占预算，其余页被淘汰）。灰度池维持既有 8 页上限（8 MB）不动，两池独立互不挤占。
5. 发射回调：`Mode::Color` 不再抽 alpha 构造伪灰度条目，直接以原 `Entry` 取彩色槽位并切 `TextColor`；`Mode::Gray` 走原路径逐位不变；`Mode::Lcd` 仍跳过（GPU 恒 Supersample 发射）。
6. `pitch` 契约：`FontEngine` 彩色条目 `pitch` 取自 FreeType `bitmap.pitch`（仅 CBDT 重采样路径显式设 `dst_w * 4`），FreeType 契约只保证 `pitch >= width * 4`（实践恒等）。**生产路径**遇到不满足者放弃该字形、pen 照常推进（与超大字形失败口径对齐），不崩溃也不越界读；`pitch == width * 4` 断言只存在于测试 / fake 桩中。

### wgpu 后端：同口径镜像

1. `PipeId` 在 `Count` 之前末尾追加 `TextColor`（不改既有枚举值）；`AURORA_PIPE_SPECS` 追加对应项（`fs = "fs_text_color"`、`blend = 2` 即 PMA）；`BasePipe` 与 `BatchKey` / 管线表接线同步补齐；WGSL `fs_text_color` 绑定 `rgba8unorm` 纹理与采样器，语义同 GL：`textureSample(...).bgra`、忽略顶点色 rgb、`f = v_color.a * clip_cov`、输出预乘色。
2. `GlyphPage` 扩格式，`make_tex` 按彩色选 `RGBA8Unorm`；上传字节原样直传（仅未命中时一次，命中零拷贝），沿用既有 `write_texture` 助手的 256 字节行对齐口径；`pitch` 契约与 GL 同（生产路径放弃该字形、pen 照常推进）；`BatchKey` 的 pipeline 与页 view 参与断批。
3. 彩色页字节预算（≤ 16 MB、按 LRU 淘汰到预算内、2048 超大页独占预算），发射回调、空字形、超大字形、页淘汰与跨页断批口径与 GL 侧逐条对齐，避免两后端语义漂移。

### 共同纪律

1. 彩色语义完全继承软件路径：用字形自身颜色，不受文字色、ClearType、合成粗体影响；模式判定仍在 `FontEngine`，本提案不改判定口径。
2. 不新增公共 API、不新增能力位、不改 `GlyphAtlas` 接口、不改 `aurora_api.json`。GL 与 wgpu 同时兑现后，规格中「GPU 明确降级」的表述改为「两个 GPU 后端已兑现，其余后端按实现降级」，降级逻辑本身不删（未来后端仍可只报 A8）。
3. 软件路径与 `utest_color_glyph` 的像素基线逐位不变；本次只扩 GPU 侧能力，不触碰字形发射的核心判定与缓存。
4. 色彩空间差异如实登记：软件路径在 sRGB 解码后的线性空间混合，GPU 文本管线在帧缓冲空间直接混合，半透明边缘存在可预期残差；验收以语义不变量为主，容差预算按后端实测申报，不照搬现有文本场景预算。

### 非目标

- TUI 终端不适用（走字符路径，无彩色字形概念）。
- 软件 `Painter` / `HeadlessSurface` / 离屏导出路径保持不动。
- 不新增或暴露 `RhiCapabilities` 能力位（不做彩色字形的运行期可查询性；未来有查询需求再单开提案）。
- 不做 SVG / COLR 表级解析或直接栅格化：继续依赖 FreeType 归一后的 BGRA 输出，不引入字体表级分叉。
- 不改 `FontEngine` 的彩色判定、分键与缓存口径。
- **已知边界（不视为缺陷）**：超大彩色字形（> 2048）在 GPU 侧放弃不画（页内承载不了，与灰度超大字形同契约），而软件 `Painter` 直绘无页限制、任意大都能画——该三后端不一致属既有设计边界，写入规格与测试注释，验收不按缺陷处理。

## 验收判据

- `utest_gpu_gl_rhi` / `utest_wgpu_rhi` 补：彩色字形落在 RGBA8 页且走 `TextColor` 管线；同字形同字号下 Color 与 Gray 不共用槽位且彩色页不占灰度 8 页配额、不淘汰灰度页；`TextColor` 与 Solid/Text 断批；页淘汰、翻页、超大字形失败路径全绿；fake GL / wgpu 桩断言新纹理格式、上传字节为原始 BGRA 原序（零重排）且未命中上传一次、命中零拷贝；`pitch == width * 4` 测试断言命中；字节预算用例（放入 2048 超大页后其余彩色页被 LRU 淘汰至 ≤ 16 MB）通过。
- `utest_gpu_gl_rhi` / `utest_wgpu_rhi` 补 alpha 与裁剪断言：彩色字形在 `set_alpha` 半透明下按比例变淡、圆角裁剪 coverage 生效、`Layer` 透明度一致（覆盖 `v_color.a * cov` 语义）。
- `itest_gl_golden` / `itest_wgpu_golden` 补一条彩色 emoji 场景，**同进程对照、不引固定 PNG 基线**：场景锁定仓库夹具字体 `third_party/harfbuzz/test/api/fonts/NotoColorEmoji.subset.multiple_size_tables.ttf`（注册到测试专用族名）并锁定其中唯一带非零 BGRA 内容的码点 **U+2049**（码点 0x38 / 0x39 / 0xAE / 0x2049 在 cmap 内，实测仅 U+2049 产出彩色位图，子集不含 U+1F600；夹具缺失时按既有 SKIP 口径跳过）；读回像素存在真实色相（最大通道差 ≥ 40），且分别在红、蓝文字色下绘制时读回像素相同；`gpu_gl_rhi` 单测同口径覆盖 RGBA8 页 / 文字色不改变像素 / `set_alpha` / 圆角裁剪 / 换色合批；不追加软件逐位对照（色彩空间残差已登记）。无头环境按后端 SKIP；装了字体却仍是单色则必须转红。
- `utest_color_glyph` 三用例、`utest_font_engine`、`utest_glyph_atlas`、既有 GPU 单测与 `itest_*golden` 场景全绿；软件路径像素基线零变化。
- 全量 `ctest` 与全部 `check_*` 门禁通过、`format-check` 与改动文件 lint 无新增 finding；无公共 API 变化 ⇒ `aurora_api.json` 零差异。
- 无头 Linux 下 GPU 集成用例按环境 SKIP 不计为通过证据；GL 与 wgpu 的运行期兑现由 CI 的 GLFW / wgpu 后端分片提供，节点内注释与规格描述同步更新，不再保留「GL/wgpu 明确降级」的旧句。

## 回写落点

- `codespec/specification/03-layout-render.md`：§8.2 彩色字形段落将 GPU 降级改为已兑现口径，补记 RGBA8 图集页、按模式分池、彩色页字节预算（16 MB，LRU 淘汰到预算内）与超大页独占预算、PMA 混合与 `v_color.a` 缩放、字节原样直传 + 片元 `.bgra` swizzle、sRGB/帧缓冲色彩空间残差、超大彩色字形 GPU 放弃 vs 软件直绘的已知边界。
- `codespec/ARCHITECTURE.md`：渲染后端章节补记 GL/wgpu 彩色字形的数据流（BGRA 字节直传 → RGBA8 页 → `.bgra` swizzle → TextColor 管线）与字节预算式 LRU 分池口径。
- `codespec/BUILD_OPTIONS.md`：在 PNG 链段落补一句「GPU 彩色页统一 RGBA8、片元 `.bgra` swizzle」，说明与 `FT_DISABLE_PNG` 的关系边界（PNG 链负责解码，页格式负责承载）。
- 非 codespec 落点（随代码同批提交）：仓库根 CHANGELOG.md 的 Unreleased / Changed 记 GPU 彩色字形兑现；两个后端 TU 内的降级注释同步改写。
