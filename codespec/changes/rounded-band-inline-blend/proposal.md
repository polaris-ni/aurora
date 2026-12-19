# CHG-146 单圆角裁剪的过渡带像素内联特化（量化外提 + 按下标直写）

| 字段 | 值 |
|:---|:---|
| 变更编号 | CHG-146 |
| 提出日期 | 2026-11-29 |
| 当前状态 | 已归档 |
| 关联需求 | 无 |
| 影响面 | `src/aurora/render/painter.cpp`（`fill_rect_slow_path` 的过渡带写入）、`codespec/specification/03-layout-render.md` §8.1、`codespec/ARCHITECTURE.md` §10.5 |
| 前置 | CHG-124（过渡带迭代域收缩）、CHG-136（直边段行窗口缓存）、CHG-145（y 无关几何预计算） |

## 动机

库外探针把圆角填充拆成四档（同几何、同尺寸、各 20000 次取五次最小值）：

| 尺寸 | 圆角 AA | 同裁剪关抗锯齿 | 矩形裁剪 + 填充 | 直接填充 |
|:---|:---|:---|:---|:---|
| 50×27 r8 | 1784 ns | 643 ns | 194 ns | 184 ns |
| 60×32 r8 | 2052 ns | 707 ns | 227 ns | 196 ns |
| 200×100 r8 | 7361 ns | 1743 ns | 1595 ns | 1402 ns |

AA 打开比关闭多 1.1–5.6 µs，即过渡带的逐像素写入占圆角填充的六成以上；而这一路径上每个像素都要
重新做「判界 + 遍历裁剪栈 + 圆角 SDF 求根 + 全局透明度量化（double 取整）+ 三通道 gamma 混合」。

## 变更内容

`fill_rect_slow_path` 在「裁剪栈只有一项且就是圆角裁剪」时（chip / 卡片背景的最常见形态）把过渡带
写入换成内联特化：

1. 全局透明度量化结果提到行循环外（`quantize_global_alpha` 与像素无关）；
2. 像素下标按 `y * width + x` 直算，省掉 `set_pixel` 的判界与圆角分支；
3. 覆盖度只取该唯一圆角裁剪的 `coverage()`（少一层裁剪栈遍历与连乘）；
4. 取整表达式、`blend_srgb_over` 调用与 A 通道写 `255` 与 `set_pixel` 的圆角分支逐字相同——
   包括 `a8 == 0` 时仍写回 A = 255 的行为。

裁剪栈含多项时仍走原 `set_pixel`。

## 验收判据

1. 逐位一致：900×700 的 25 组 `fill_rounded_rect` + 26 组圆角裁剪（AA / 硬边 / 嵌套两层 + 半透明源）
   dump 整幅 SHA-256 与改动前相同；`utest_painter` 的圆角填充逐像素基准与全部 golden 不变。
2. 性能：`fill_rounded` 50×27 r8 1784 → 1518 ns（-15%）、60×32 r8 2052 → 1753 ns（-15%）、
   200×100 r8 7361 → 5013 ns（-32%）。
3. 门禁：`ctest --preset ninja-test` 489/489、`format-check` 0 差异、改动 TU clang-tidy 0 告警、
   `aurora_api.json` 无差异。

## 回写落点

- `codespec/specification/03-layout-render.md` §8.1：圆角填充段补「过渡带内联特化的适用条件与实测」。
- `codespec/ARCHITECTURE.md` §10.5：补「过渡带逐像素混合可内联，但算式与 set_pixel 必须逐字复刻」。

## 实施记录

已归档。落地与验证：

- 内联特化只在 `rounded_count == 1 && clip_stack_.size() == 1` 生效，其余形态零改动；顺带删掉一处
  重复的「退化行改 x0」分支（同值死代码）。
- 逐字节一致：`fill` / `clip` 两组 dump 与改动前 IDENTICAL；`utest_painter` 的圆角填充逐像素基准
  （含 AA / 硬边 / 非整数锚点）与全部 golden 不变；489/489 全绿。
- 性能（探针，五次取最小、连跑两组同值）：50×27 r8 1784 → 1518 ns（-15%）、60×32 r8 2052 → 1753 ns
  （-15%）、200×100 r8 7361 → 5013 ns（-32%）。整帧 A/B 因本轮机器负载抖动（对照项 `fill_alpha_full`
  在 0.62–2.10 ms 间跳）不可用，以探针口径为准。
- 门禁：`format-check` 0 差异（`format` 目标顺带把本文件存量格式差异一并归零）、改动 TU clang-tidy
  0 告警、`aurora_api.json` 无差异。
