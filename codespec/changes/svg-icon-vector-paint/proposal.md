# CHG-179 SVG 图标矢量直绘：消除「光栅化→位图重采样」链路

| 字段 | 值 |
|:---|:---|
| 变更编号 | CHG-179 |
| 提出日期 | 2026-12-21 |
| 当前状态 | 实施中 |
| 关联需求 | 无 |
| 影响面 | `include/aurora/render/painter.h` + `src/aurora/render/painter.cpp`（新增 `fill_polygon` 公共图元：立即模式 / DisplayList 录制 / GL RHI 回放）、`include/aurora/render/display_list.h`（`CmdKind::PolygonFill`）、`src/aurora/render/gpu/gpu_gl_rhi.cpp`（`PolygonFill` 回放：耳切三角化首版降级）、`include/aurora/core/`（新头暴露 SVG 形状解析产物 `parse_svg_shapes`）、`src/aurora/core/image_svg.cpp`（解析段重构为可复用入口，`load_image_svg` 行为不变）、`include/aurora/icon/icon_svg.h` + `src/aurora/icon/icon_svg.cpp`（缓存由位图 LRU 改为解析结果 LRU）、`src/aurora/icon/icon.cpp`（`paint_icon_data` 的 SVG 分支改矢量直绘）、`aurora_api.json`（刷新）；**不改** `paint_icon_data` 签名、`IconData` / `SvgIcon` 值语义、`Image::load` 的 SVG 光栅化路径（图像资产解码语义保持） |

## 动机

1. **模糊根因是重采样，不是光栅器**：`demo_button` 的 icon_only 钮在高 DPI 屏上模糊。链路为「矢量 → 逻辑尺寸位图（`paint_icon_data` 按 `box.size.width` 光栅出 18×18）→ `draw_image` 双线性重采样」。`draw_image` 先 `scale_rect(dest, scale_)` 把位图放大到物理像素（125%/150% DPI 即 1.25/1.5 倍上采样），Button 整组居中的小数落点又使 1:1 直拷快路径失效（快路径要求整数锚点），半像素插值把整张图标糊掉。
2. **内置 SVG 光栅器本身支持无损缩放**：`load_image_svg` 按目标尺寸把像素映射回 viewBox 做几何解析（点内测试 + 边缘 8×8 超采样），换尺寸即重栅。问题只在「栅成位图后再交给 `Painter` 重采样」这最后一环。
3. **按设备像素重栅（治标）仍有残留**：即便按物理尺寸光栅，位图化仍丢掉 `Painter` 几何管线的连续覆盖解析；且 `SvgIconCache` 按（内容、尺寸、tint）三维缓存位图，DPR / 尺寸 / 着色任一变化都整张重栅。
4. **矢量直绘一次消解三类问题**：几何在设备空间解析（DPR 天然锐利）、小数落点由抗锯齿平滑表达（不再是插值糊）、tint 变成颜色参数（零重栅）。`Painter` 已具备 rect / rounded-rect / ellipse / polyline / arc 图元，唯一缺口是**通用多边形填充**——SVG path 展平产物是任意简单多边形，无此图元则 path 类图标（Material 风格主力）无法直绘。

## 变更内容

### 新图元：`Painter::fill_polygon`

1. 签名 `fill_polygon(const std::vector<Point> &pts, Color c)`：偶奇规则填充简单多边形（凸 / 凹 / 含共线边；自交按偶奇口径，不承诺非零绕组）。
2. 立即模式：扫描线 + 逐行解析交点，行内覆盖按交点区间解析（对齐 `fill_ellipse` 的解析覆盖口径，非逐像素点内测试）；尊重 `scale_`、矩形 / 圆角裁剪栈、`global_alpha_`、gamma 混合，与既有图元同管线。
3. DisplayList 录制：`CmdKind::PolygonFill`，点集经既有 `point_pool_`（`pt_idx`）引用，`color` 承载颜色。
4. GL RHI 回放：耳切三角化 + `Pipeline::Solid` 三角形。与 `Polyline` 的既有先例同口径——首版降级只保证结构正确（无抗锯齿、顶点级覆盖），GPU 与软件的逐位对齐由后续「容差 golden」阶梯收口。
5. 退化输入口径：点数 < 3 或面积退化（共线）时 no-op；`c.a == 0` no-op——与 `fill_ellipse` 一致。

### core：暴露 SVG 形状解析产物

1. 新公共头（`aurora/core/` 下）定义 `SvgShapeDoc{ view_box; std::vector<SvgShape> }`；`SvgShape` 为值语义描述符：`rect(x,y,w,h,rx,ry)` / `ellipse(cx,cy,rx,ry)` / `line(x1,y1,x2,y2)` / `polygon(pts, closed)` 四形态，各带 `fill` / `stroke` / `stroke_width`（`Color`，`alpha=0` 表 none）。
2. `parse_svg_shapes(const std::vector<std::uint8_t> &buf) -> Result<SvgShapeDoc>`：白名单校验（复用既有子集口径）+ 解析 + 展平（path 的曲线 / 弧段按固有尺寸自适应展平），返回用户坐标下的形状表。`image_svg.cpp` 内部解析段重构为该入口的复用者，`load_image_svg` 逐字节行为不变（既有 golden / 单测不回归）。
3. 上限口径沿袭：形状数 ≤ 4096、单 path 展平点数 ≤ 65536，超限返回结构化错误。

### icon：矢量直绘与缓存改造

1. `paint_icon_data` 的 SVG 分支：按内容哈希查解析缓存得 `SvgShapeDoc`，把 viewBox 映射到 `box`（与 `rasterize` 同口径：`x' = box.x + (x - vb_x) / vb_w * box.w`，y 同理；非等比拉伸语义保持），逐形状调 `Painter` 图元：
   - 填充：rect → `fill_rounded_rect`（rx>0）/ `fill_rect`；ellipse → `fill_ellipse`；polygon → `fill_polygon`；line 无填充。
   - 描边：line / polyline / polygon → `stroke_polyline`（闭合多边形首点回填收口）；rect → `draw_rounded_border`（rx>0）/ `stroke_polyline` 四边；ellipse → `stroke_ellipse`。描边宽度按 `box.w / vb_w` 缩放（描边随几何同比）。
   - tint：从「逐像素重着色位图」改为对每形状 fill / stroke 颜色做通道乘法（白色 tint = 原色，语义与 `apply_tint` 等价）。
2. `SvgIconCache` 改为**解析结果缓存**：键 = 内容哈希（尺寸 / tint 维度删除——矢量直绘与二者解耦），值 = `SvgShapeDoc`，LRU 字节口径改按形状点数近似。`get_or_rasterize` 由返回 `Result<Image>` 改为返回 `Result<SvgShapeDoc>` 的解析入口（公共 API 变化，schema 同批刷新）。
3. 解析失败（白名单 / 解析错误）口径不变：`AURORA_LOG_WARN` + 不绘制、不崩溃。

## 验收判据

- `utest_painter`（或就近 Painter 单测文件）补 `fill_polygon`：凸 / 凹多边形覆盖、裁剪栈生效、退化输入 no-op、DisplayList 录制往返。
- `utest_icon` 补：SVG 图标经矢量直绘后有非背景像素落点（HeadlessSurface 像素断言）；tint 非白时像素为 tint 乘色；解析失败路径不崩。
- 既有 `itest_svg_image` / `utest_icon` / `utest_button` 全绿（`Image::load` 路径逐字节不变）。
- `demo_button` 的 icon_only 钮在 150% DPI 下边缘锐利（人工核对，HeadlessSurface 像素级断言覆盖 DPR 缩放路径）。
- `aurora_api_json` 刷新后 `check_api_schema_sync` / `check_naming_conventions` / `check_doc_comments` / `check_core_layer_boundary` / `format-check` 绿；lint 改动文件绿。

## 回写落点

- `codespec/ARCHITECTURE.md`：渲染章节的图元清单补 fill_polygon；图标绘制数据流由「光栅化 + 位图缓存」改述为「矢量直绘 + 解析缓存」。
- `codespec/specification/03-layout-render.md`：paint_icon_data 的绘制管线描述同步。
- 公共头注释与变更记录（非 codespec 落点，随代码同批提交）：include/aurora/icon/icon_svg.h 与 icon.h 的 SvgIconCache / SvgIcon 注释（「按目标尺寸重光栅化」→「矢量直绘」）；仓库根 CHANGELOG.md 的 Unreleased / Added 记 fill_polygon 与 SVG 图标矢量直绘、Unreleased / Changed 记 SvgIconCache 解析入口契约变化并给迁移句子。
