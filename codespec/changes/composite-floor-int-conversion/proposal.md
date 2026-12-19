# CHG-135 一般仿射合成落点取整去掉 libm floor

| 字段 | 值 |
|:---|:---|
| 变更编号 | CHG-135 |
| 提出日期 | 2026-11-29 |
| 当前状态 | 已归档 |
| 关联需求 | 无 |
| 影响面 | `src/aurora/render/painter.cpp`（`Painter::composite_pixels` 一般仿射路径）、`tests/unit/utest_painter.cpp`（新增逐像素映射基准用例）。公共 API 与 `aurora_api.json` 无差异 |
| 前置 | CHG-121（一般仿射预计算列 / 行乘项）、CHG-127（过渡带取整改用整数等价换算） |

## 动机

`composite_pixels` 的旋转 / 斜切路径已把列中心、列乘项与行乘项提出循环，但逐像素仍对映射后的两个坐标各调用一次 `std::floor`。基线构建（SSE2）下 `std::floor(float)` 是 libm 调用，而每个像素要算两个落点坐标，构成单像素成本的大头（1920×1080 的 30° 旋转合成 0.31 ms，遍历约 19 万目标像素）。

## 变更内容

1. 一般仿射路径的 `static_cast<int>(std::floor(lpx * sscale))` / `static_cast<int>(std::floor(lpy * sscale))` 改为与圆角填充同一口径的整数等价换算 `floor_to_int`（向零截断后按差值补一）。
2. 映射坐标已由 `lpx >= 0 && lpx < lw` / `lpy >= 0 && lpy < lh` 判界收在源尺寸内，`floor_to_int` 在该范围内与 `std::floor` 逐值相同，故落点不变。
3. 其它表达式、分支次序与写出口径均不动。

## 验收判据

1. 逐位一致：新增 `utest_painter.composite_general_affine_matches_per_pixel_mapping`，以「逐像素 `apply_to_point` + `std::floor` + `blend_pixel`」的直译基准比对 30° 旋转合成（源色覆盖全透明 / 中间 alpha / 不透明），要求 0 像素差异；全部 golden 不变。
2. 性能：同机同构建交错 A/B，`composite_rot_scale` 各缩放档下降，其余场景在噪声内。
3. 门禁：`ctest --preset ninja-test` 全绿、`format-check`、改动 TU 的 `lint`；`aurora_api.json` 无差异。

## 回写落点

- `codespec/specification/03-layout-render.md` §8.1：补「一般仿射落点取整用整数等价换算，不得在内层循环用 `std::floor`」。
- `codespec/ARCHITECTURE.md` §10.5：在「离屏合成的逐像素映射」约束中补落点取整要求与实测。

## 实施记录

已归档。落地内容与实测：

- 两处 `std::floor` 改为 `floor_to_int`；新增逐像素映射基准用例。
- 同机同构建交错 A/B（各跑三次取最小值；Release，MinGW GCC，`simd_level=2`）：

| 场景 | 1280×720@1.0 | 1920×1080@1.0 | 2560×1440@1.0 |
|:---|:---|:---|:---|
| `composite_rot_scale` | 0.31 → 0.24 ms | 0.31 → 0.25 ms | 0.31 → 0.24 ms |

| 场景 | 1280×720@1.5 | 1920×1080@1.5 | 2560×1440@1.5 |
|:---|:---|:---|:---|
| `composite_rot_scale` | 0.70 → 0.56 ms | 0.72 → 0.55 ms | 0.68 → 0.55 ms |

| 场景 | 1280×720@2.0 | 1920×1080@2.0 | 2560×1440@2.0 |
|:---|:---|:---|:---|
| `composite_rot_scale` | 1.25 → 0.97 ms | 1.28 → 0.97 ms | 1.25 → 0.97 ms |

- 门禁：`ctest --preset ninja-test` 489/489 全绿（含 golden 与全部 `check_*`）；`format-check` 0 差异；
  改动 TU clang-tidy 0 告警；`aurora_api.json` 无差异。
