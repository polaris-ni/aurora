#pragma once

#include <cstdint>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "aurora/core/image.h"
#include "aurora/render/display_list.h"
#include "aurora/render/rhi/rhi_backend.h"

namespace aurora {

class Painter;  // 前置声明（完整定义见 render/painter.h），避免 rhi/ ↔ painter.h 头耦合

namespace rhi {

/// @brief 软件 RHI 后端：把 `DisplayList` 命令**逐条转发**回 `Painter` 的对应原语。
///
/// 它是 RHI 抽象的首个实现（当前另有 GPU 实现 `GpuGlRhi`，见 `codespec/specification/03-layout-render.md`
/// §8.7），语义上等价于 D 轨抽取前的 `DisplayList::replay(Painter&)`：每条命令映射到同一个 `Painter`
/// 原语调用、参数逐字段一致， 因此 **DC 像素输出逐位不变**（golden 回归红线）。存在的意义是给 `DisplayList` 一个
/// 「后端无关的回放目标」，使 GPU 后端成为第二个平级消费者，而不必改动 `DisplayList`。
///
/// 绑定目标绘制器由调用方负责：`Surface::rhi()` 默认绑定 `Surface::painter()`；
/// 未绑定时 `submit` 为 no-op（不崩溃，便于测试构造空后端）。
///
/// 层命令（BeginLayer/EndLayer/DrawLayer）仿真：捕获 → 离屏定稿 → 层位图存储。
/// 默认落**进程级全局存储**（GPU 录制的 DL 回放至软件时逐帧构造临时实例——回退帧与
/// 离屏渲染共用一份存储，干净帧 DrawLayer 才能跨帧命中）；容量上限 64 条，超限清空
/// 并 bump 层代际（下帧全量重录，正确性不变）；DrawLayer 未命中同样 bump（单帧缺口自愈）。
class SoftwareRhi final : public RhiBackend {
  public:
    SoftwareRhi() = default;
    /// @brief 绑定绘制器构造：命令提交即转发给 `painter`。
    /// @param painter 目标绘制器引用；生命周期须覆盖本实例使用期。
    explicit SoftwareRhi(Painter &painter) : painter_(&painter) {}
    /// @brief 离屏回放构造：与父实例**共享层存储**（嵌套层经内层 DrawLayer 命中外层刚定稿的内容）。
    /// @param painter 目标绘制器引用。
    /// @param shared_store 外部层位图存储指针（键 → 直色 RGBA 位图）；nullptr 视为使用进程级全局默认。
    SoftwareRhi(Painter &painter, std::unordered_map<std::uint64_t, Image> *shared_store)
        : painter_(&painter), layer_store_(shared_store) {}

    /// @brief 绑定目标绘制器。可重复调用（`Surface::rhi()` 每次取用都重绑，保证与当前
    ///        `painter()` 一致）；`Painter` 生命周期与所属 `Surface` 一致。
    /// @param painter 新的目标绘制器引用；覆盖先前绑定。
    auto bind(Painter &painter) -> void { painter_ = &painter; }

    /// @brief 当前绑定的绘制器（未绑定时为 `nullptr`）。
    /// @return 目标 `Painter` 裸指针；nullptr = 未绑定，`submit` 将走 no-op 分支。
    [[nodiscard]] auto painter() const -> Painter * { return painter_; }

    /// @brief 后端标识：诊断与自检用。
    /// @return 静态字符串视图 `"software"`。
    [[nodiscard]] auto name() const -> std::string_view override { return "software"; }

    /// @brief 能力位：软件路径可兑现全部效果命令。
    /// 效果位（backdrop_filter / refraction / color_matrix / noise）恒 `true`——软件路径
    /// 是这些命令的像素基准；硬件类位（gpu / native_surface_import / compute）保持 false。
    /// @return 效果四位置 true 的能力位。
    [[nodiscard]] auto capabilities() const -> RhiCapabilities override {
        RhiCapabilities caps;
        caps.backdrop_filter = true;
        caps.refraction = true;
        caps.color_matrix = true;
        caps.noise = true;
        return caps;
    }

    /// @brief 执行一条命令（未绑定绘制器时为 no-op）。
    /// @param cmd 待执行的绘制命令（几何/颜色/标量已内联）。
    /// @param data 命令引用的变长数据（文本/字体/渐变/图像/矩阵/点集；不引用者字段为 nullptr）。
    auto submit(const DrawCmd &cmd, const CmdData &data) -> void override;

  private:
    /// @brief 层捕获帧：BeginLayer 起缓冲命令，EndLayer 时离屏重放定稿层位图。
    struct LayerCapture {
        std::uint64_t key = 0;  ///< 层缓存键（BeginLayer 时分配，EndLayer 定稿写入层存储）
        int width = 0;  ///< 层逻辑宽（dp）
        int height = 0;  ///< 层逻辑高（dp）
        std::vector<std::pair<DrawCmd, CmdData>> cmds;  ///< 捕获期间的命令 + 变长数据序列，EndLayer 时逐条重放
    };

    Painter *painter_ = nullptr;
    /// @brief 层位图存储覆盖（键 → 直色 RGBA 位图）。空 = 用进程级全局层存储（默认）；
    /// 显式共享指针供离屏子实例与测试隔离场景（嵌套层经内层 DrawLayer 命中外层刚定稿的内容）。
    std::unordered_map<std::uint64_t, Image> *layer_store_ = nullptr;
    /// @brief DrawLayer 未命中告警去重（键级一次性，避免逐帧刷屏）。
    std::unordered_set<std::uint64_t> layer_miss_warned_;
    std::vector<LayerCapture> layer_captures_;  ///< 嵌套层捕获栈（空 = 不在层内）

    /// @brief 定稿捕获栈顶层：离屏重放捕获命令为层位图并入存储（嵌套层内层先定稿）。
    auto finalize_layer_capture() -> void;
};

}  // namespace rhi
}  // namespace aurora
