# CHG-184 render 公共头加固：错误码语义、根盒几何、缓存线程安全与诊断接口内收

| 字段 | 值 |
| :--- | :--- |
| 变更编号 | CHG-184 |
| 提出日期 | 2026-12-26 |
| 当前状态 | 已归档 |
| 关联需求 | 无 |
| 影响面 | `include/aurora/render/png.h`（尺寸非法与写入不完整改返回图像域错误码）、`include/aurora/render/offscreen.h`（`render_to_image` 根盒尺寸改取 `root->size()`）、`include/aurora/render/image_cache.h`（`max_bytes` / `hit_count` 查询持锁）、`include/aurora/render/painter.h` 与 `include/aurora/render/detail/paint_timing.h`（光栅耗时排查接口移入 `aurora::detail`，并修正 `paint_timing_scene_last` 读取上一帧快照）、`include/aurora/render/display_list.h` / `include/aurora/render/rhi/rhi_backend.h` / `include/aurora/render/rhi/software_rhi.h`（注释事实校正）、`tests/unit/utest_png.cpp` / `utest_offscreen.cpp` / `utest_image_cache.cpp` / `utest_painter.cpp`（补判据用例） |

## 动机

1. **错误码语义错位**：PNG 尺寸非法返回布局域 `LayoutInvalidConstraints`、写入不完整返回 `IOFileNotFound`，而 `ErrorCode` 已有对应图像域枚举 `IOImageInvalidDimensions` / `IOImageEncodeFailed`；按错误码分支的消费者会被误导。
2. **根盒几何来源不一致**：`render_to_image` 布局后把根 `Node` 盒写成画布尺寸，而同文件的 `render_to_logical_snapshot` 取 `root->size()`；根控件小于画布时 Node 几何失真。
3. **线程安全缺口**：`ImageCache` 承诺线程安全且写路径持锁，但 `max_bytes()` / `hit_count()` 裸读成员，与并发写入构成数据竞争。
4. **诊断接口占用公共面**：三个 `aurora` 根命名空间的光栅耗时排查自由函数仓内零调用、无规格无测试，却在伞头与公共枚举面暴露；同时 `paint_timing_scene_last()` 读取当前帧累加器（提交后恒为 0）而非上一帧快照。

## 变更内容

1. **`png.h`**：`write_png_to_memory` 尺寸/空指针校验改返回 `ErrorCode::IOImageInvalidDimensions`；`write_png` 写入不完整改返回 `ErrorCode::IOImageEncodeFailed`；打不开文件仍为 `IOFileNotFound`。
2. **`offscreen.h`**：`render_to_image` 的 `root.set_bounds` 尺寸改为 `root->size()`，与 `render_to_logical_snapshot` 及根盒语义一致；paint 传入的画布矩形不变。
3. **`image_cache.h`**：`mutex_` 改为 `mutable`，`max_bytes()` / `hit_count()` 以 `std::scoped_lock` 读取；`hit_count` 注释明确 `clear` 不重置。
4. **`include/aurora/render/painter.h` / `include/aurora/render/detail/paint_timing.h` / `src/aurora/render/painter.cpp`**：删除根命名空间三个余留排查函数的公共声明，移入 `aurora::detail`；`paint_timing_scene_last` 改读 `g_pt_last.scene`。
5. **注释一致性**：`display_list.h` 纠正 `composite` 不录制的旧注释；`rhi_backend.h` 与规格 §8.6 的绘制原语计数 18 → 32；`software_rhi.h` 章节引用补仓库相对路径；`painter.h` 的 API 名与 OpenGL 描述校正。
6. **测试**：`utest_png` 锁新错误码；`utest_offscreen` 锁根盒尺寸；`utest_image_cache` 补并发读写用例；`utest_painter` 补 `blend_rect` 别名契约与耗时排查上一帧快照用例。
7. **不做**：不改 `BitmapFont::AURORA_CELL` / `DirtyRegionTracker::AURORA_MAX_RECTS`（`CODING_STANDARDS.md` §2 要求类内 `static constexpr` 常量使用 `AURORA_` 前缀）；不改 `add_default_face` 定位（`font_discovery.h` 已在伞头清单登记为字体引擎内部）；不改 `DirtyRegionTracker::max_rects_` 的进程级配置形态。

## 验收判据

1. `utest_png` / `utest_offscreen` / `utest_image_cache` / `utest_painter` 全绿；全量 `ctest --preset ninja-test` 通过。
2. 新增用例能区分旧行为：错误码断言失败于旧码；根盒尺寸断言失败于画布尺寸；`paint_timing_scene_last` 断言失败于读取当前帧。
3. `check_api_schema_sync`、`check_api_budget`、`check_doc_comments`、`check_codespec_xref`、`check_code_doc_sync`、`format-check` 对改动文件通过。

## 回写落点

- `codespec/specification/03-layout-render.md`（§8.4 根盒几何口径、§8.6 命令计数校正）
