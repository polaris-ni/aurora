#include "aurora/widget/data_widgets.h"

#include <utility>

#include "aurora/core/diagnostics.h"
#include "aurora/theming/theme_scope.h"

namespace aurora {

auto DataTable::describe_static() -> WidgetDescriptor {
    return WidgetDescriptor{
        .name = "DataTable",
        .properties =
            {
                {.name = "columns",
                 .type = "vector<DataColumn>",
                 .default_value = "[]",
                 .required = true,
                 .note = "Column descriptions",
                 .json_type = "array"},
                {.name = "row_count",
                 .type = "int",
                 .default_value = "0",
                 .required = false,
                 .note = "Row count (read-only)",
                 .json_type = "integer",
                 .enum_values = {},
                 .min_value = "0"},
                {.name = "selected_row",
                 .type = "int",
                 .default_value = "-1",
                 .required = false,
                 .note = "Selected row (-1 = none)",
                 .json_type = "integer"},
                {.name = "sort_column",
                 .type = "int",
                 .default_value = "-1",
                 .required = false,
                 .note = "Sort column (-1 = none)",
                 .json_type = "integer"},
            },
        .events = {"on_sort", "on_select"},
        .children_policy = "none",
        .invariants = {"row_count >= 0"},
        .examples = {R"(au::DataTable({{"Name", 120}, {"Age", 60}}, {{"Alice", "30"}}))"},
    };
}

auto DataTable::on_pointer_event(MouseEvent &e) -> void {
    if (e.action != MouseAction::Press) {
        Widget::on_pointer_event(e);
        return;
    }
    // 表头
    if (e.local_position.y < AURORA_HEADER_HEIGHT) {
        float x = 0.0F;
        for (std::size_t i = 0; i < columns_.size(); ++i) {
            const float w = column_extent(i);
            if (e.local_position.x >= x && e.local_position.x < x + w) {
                sort_by(static_cast<int>(i));
                break;
            }
            x += w;
        }
        e.is_handled = true;
        return;
    }
    // 数据行
    const int row = static_cast<int>((e.local_position.y - AURORA_HEADER_HEIGHT) / AURORA_ROW_HEIGHT);
    if (row >= 0 && std::cmp_less(row, rows_.size())) {
        select_row(row);
    }
    e.is_handled = true;
}

auto DataTable::serialize_props(Json &props) const -> void {
    Widget::serialize_props(props);
    Json cols = Json::array();
    for (const auto &c : columns_) {
        Json jc = Json::object();
        // 容器类型无法本地确证为顺序容器，operator[] 与 .at() 语义不同（map/json 的 [] 会插入键）
        // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-avoid-unchecked-container-access)
        jc.set("label", c.label);
        // 容器类型无法本地确证为顺序容器，operator[] 与 .at() 语义不同（map/json 的 [] 会插入键）
        // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-avoid-unchecked-container-access)
        jc.set("width", c.width);
        // 容器类型无法本地确证为顺序容器，operator[] 与 .at() 语义不同（map/json 的 [] 会插入键）
        // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-avoid-unchecked-container-access)
        jc.set("sortable", Json{c.sortable});
        cols.push_back(jc);
    }
    // 容器类型无法本地确证为顺序容器，operator[] 与 .at() 语义不同（map/json 的 [] 会插入键）
    // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-avoid-unchecked-container-access)
    props.set("columns", cols);
    // 容器类型无法本地确证为顺序容器，operator[] 与 .at() 语义不同（map/json 的 [] 会插入键）
    // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-avoid-unchecked-container-access)
    props.set("row_count", static_cast<int>(rows_.size()));
    // 容器类型无法本地确证为顺序容器，operator[] 与 .at() 语义不同（map/json 的 [] 会插入键）
    // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-avoid-unchecked-container-access)
    props.set("selected_row", selected_row_.get());
    // 容器类型无法本地确证为顺序容器，operator[] 与 .at() 语义不同（map/json 的 [] 会插入键）
    // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-avoid-unchecked-container-access)
    props.set("sort_column", sort_column_);
}

auto DataTable::on_layout(const Constraints &c, const BuildContext & /*ctx*/) -> Size {
    // 声明列宽之和：负值按 0 处理（与绘制侧同口径，避免出现「布局按负宽算、绘制按 0 画」的错位）。
    float declared = 0.0F;
    for (const auto &col : columns_) {
        declared += std::max(0.0F, col.width);
    }
    // 口径：盒子先按父约束收口，再由同一份约束收口列宽——绘制/命中都不再越过 bounds。
    // 可用宽度无限（如置于 Scroll 的纵向内容轴）时 declared <= avail 恒成立，列宽原样保留。
    const float avail = c.max.width;
    effective_widths_.assign(columns_.size(), 0.0F);
    if ((declared <= avail) || (declared <= 0.0F)) {
        for (std::size_t i = 0; i < columns_.size(); ++i) {
            // 容器类型无法本地确证为顺序容器，operator[] 与 .at() 语义不同（map/json 的 [] 会插入键）
            // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-avoid-unchecked-container-access)
            effective_widths_[i] = std::max(0.0F, columns_[i].width);
        }
    } else {
        const float shrink = avail / declared;  // 0 <= shrink < 1
        for (std::size_t i = 0; i < columns_.size(); ++i) {
            // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-avoid-unchecked-container-access)
            effective_widths_[i] = std::max(0.0F, columns_[i].width) * shrink;
        }
    }
    const float h = AURORA_HEADER_HEIGHT + (static_cast<float>(rows_.size()) * AURORA_ROW_HEIGHT);
    return c.constrain(Size{.width = std::min(declared, avail), .height = h});
}

auto DataTable::column_extent(std::size_t col) const -> float {
    if (effective_widths_.size() == columns_.size()) {
        // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-avoid-unchecked-container-access)
        return effective_widths_[col];
    }
    // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-avoid-unchecked-container-access)
    return std::max(0.0F, columns_[col].width);
}

auto DataTable::on_paint(Painter &p, const Rect &bounds, const BuildContext &ctx) -> void {
    const auto &roles = inherit_theme(ctx).roles;
    Font f;
    f.family = inherit_font_family(ctx);
    f.size_pt = 12.0F;
    // 行数多于可达高度、或列宽之和大于盒宽时，行背景/单元格会画到盒外：一律裁到自身 bounds
    // （与上一级容器的裁剪口径一致，避免覆盖相邻兄弟）。
    p.push_clip(bounds);
    // 表头
    const Rect head{.origin = bounds.origin, .size = Size{.width = bounds.size.width, .height = AURORA_HEADER_HEIGHT}};
    p.fill_rect(head, roles.surface_container_low);
    float x = bounds.origin.x;
    for (std::size_t i = 0; i < columns_.size(); ++i) {
        const auto &col = columns_[i];
        std::string label = col.label;
        if (sort_column_ >= 0 && std::cmp_equal(sort_column_, i)) {
            label += sort_order_ == SortOrder::Ascending ? " ^" : " v";
        }
        const float w = column_extent(i);
        p.draw_text(Rect{.origin = Point{.x = x + 8.0F, .y = head.origin.y + 8.0F},
                         .size = Size{.width = std::max(0.0F, w - 12.0F), .height = AURORA_HEADER_HEIGHT - 12.0F}},
                    label, f, roles.on_surface_variant);
        x += w;
    }
    // 行
    const int sel = selected_row_.get();
    for (std::size_t r = 0; r < rows_.size(); ++r) {
        const float ry = bounds.origin.y + AURORA_HEADER_HEIGHT + (static_cast<float>(r) * AURORA_ROW_HEIGHT);
        if (std::cmp_equal(r, sel)) {
            p.fill_rect(Rect{.origin = Point{.x = bounds.origin.x, .y = ry},
                             .size = Size{.width = bounds.size.width, .height = AURORA_ROW_HEIGHT}},
                        roles.primary.with_alpha(30));
        } else if (r % 2 == 1) {
            p.fill_rect(Rect{.origin = Point{.x = bounds.origin.x, .y = ry},
                             .size = Size{.width = bounds.size.width, .height = AURORA_ROW_HEIGHT}},
                        roles.surface_container_lowest);
        }
        float cx = bounds.origin.x;
        for (std::size_t ci = 0; ci < columns_.size(); ++ci) {
            const float w = column_extent(ci);
            p.draw_text(Rect{.origin = Point{.x = cx + 8.0F, .y = ry + 6.0F},
                             .size = Size{.width = std::max(0.0F, w - 12.0F), .height = AURORA_ROW_HEIGHT - 10.0F}},
                        cell(r, ci), f, roles.on_surface);
            cx += w;
        }
    }
    p.pop_clip();
}

auto TreeView::describe_static() -> WidgetDescriptor {
    return WidgetDescriptor{
        .name = "TreeView",
        .properties =
            {
                {.name = "selected_row",
                 .type = "int",
                 .default_value = "-1",
                 .required = false,
                 .note = "Selected visible row (-1 = none)",
                 .json_type = "integer"},
            },
        .events = {"on_select", "on_toggle"},
        .children_policy = "none",
        .examples = {R"(au::TreeView({ {"root", {{"child"}}} }))"},
    };
}

auto TreeView::on_pointer_event(MouseEvent &e) -> void {
    if (e.action != MouseAction::Press) {
        Widget::on_pointer_event(e);
        return;
    }
    const int row = static_cast<int>(e.local_position.y / AURORA_ROW_HEIGHT);
    if (row >= 0 && std::cmp_less(row, visible_count())) {
        const float indent = static_cast<float>(visible_depth(row)) * AURORA_INDENT;
        if (e.local_position.x >= indent && e.local_position.x < indent + AURORA_ARROW_ZONE) {
            toggle(row);
        } else {
            select(row);
        }
    }
    e.is_handled = true;
}

auto TreeView::serialize_props(Json &props) const -> void {
    Widget::serialize_props(props);
    // 容器类型无法本地确证为顺序容器，operator[] 与 .at() 语义不同（map/json 的 [] 会插入键）
    // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-avoid-unchecked-container-access)
    props.set("selected_row", selected_.get());
    // 容器类型无法本地确证为顺序容器，operator[] 与 .at() 语义不同（map/json 的 [] 会插入键）
    // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-avoid-unchecked-container-access)
    props.set("visible_count", static_cast<int>(visible_count()));
}

auto TreeView::on_layout(const Constraints &c, const BuildContext & /*ctx*/) -> Size {
    const float w = c.max.has_finite_width() ? c.max.width : 240.0F;
    return c.constrain(Size{.width = w, .height = static_cast<float>(visible_count()) * AURORA_ROW_HEIGHT});
}

auto TreeView::on_paint(Painter &p, const Rect &bounds, const BuildContext &ctx) -> void {
    const auto &roles = inherit_theme(ctx).roles;
    Font f;
    f.family = inherit_font_family(ctx);
    f.size_pt = 12.0F;
    int row = 0;
    const int sel = selected_.get();
    std::function<void(const TreeItem &, int)> draw = [&](const TreeItem &item, int depth) -> void {
        const float y = bounds.origin.y + (static_cast<float>(row) * AURORA_ROW_HEIGHT);
        if (row == sel) {
            p.fill_rect(Rect{.origin = Point{.x = bounds.origin.x, .y = y},
                             .size = Size{.width = bounds.size.width, .height = AURORA_ROW_HEIGHT}},
                        roles.primary.with_alpha(30));
        }
        const float indent = bounds.origin.x + (static_cast<float>(depth) * AURORA_INDENT);
        if (!item.is_leaf()) {
            p.draw_text(Rect{.origin = Point{.x = indent + 4.0F, .y = y + 5.0F},
                             .size = Size{.width = 14.0F, .height = AURORA_ROW_HEIGHT - 8.0F}},
                        item.expanded ? "v" : ">", f, roles.on_surface_variant);
        }
        p.draw_text(Rect{.origin = Point{.x = indent + AURORA_ARROW_ZONE, .y = y + 5.0F},
                         .size = Size{.width = bounds.size.width - indent - AURORA_ARROW_ZONE,
                                      .height = AURORA_ROW_HEIGHT - 8.0F}},
                    item.label, f, roles.on_surface);
        ++row;
        if (item.expanded) {
            for (const auto &ch : item.children) {
                draw(ch, depth + 1);
            }
        }
    };
    for (const auto &r : roots_) {
        draw(r, 0);
    }
}

auto ListView::describe_static() -> WidgetDescriptor {
    return WidgetDescriptor{
        .name = "ListView",
        .properties =
            {
                {.name = "items",
                 .type = "vector<string>",
                 .default_value = "[]",
                 .required = true,
                 .note = "Row data",
                 .json_type = "array"},
                {.name = "multi_select",
                 .type = "bool",
                 .default_value = "false",
                 .required = false,
                 .note = "Multi-selection mode",
                 .json_type = "boolean"},
            },
        .events = {"on_select", "on_remove"},
        .children_policy = "none",
        .examples = {R"(au::ListView({"Alpha", "Beta"}))"},
    };
}

auto ListView::on_pointer_event(MouseEvent &e) -> void {
    if (e.action == MouseAction::Press) {
        const int row = static_cast<int>(e.local_position.y / AURORA_ROW_HEIGHT);
        if (row >= 0 && std::cmp_less(row, items_.size())) {
            select(row);
        }
        e.is_handled = true;
        return;
    }
    Widget::on_pointer_event(e);
}

auto ListView::serialize_props(Json &props) const -> void {
    Widget::serialize_props(props);
    Json items = Json::array();
    for (const auto &s : items_) {
        items.push_back(s);
    }
    // 容器类型无法本地确证为顺序容器，operator[] 与 .at() 语义不同（map/json 的 [] 会插入键）
    // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-avoid-unchecked-container-access)
    props.set("items", items);
    // 容器类型无法本地确证为顺序容器，operator[] 与 .at() 语义不同（map/json 的 [] 会插入键）
    // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-avoid-unchecked-container-access)
    props.set("multi_select", Json{multi_});
}

auto ListView::deserialize_props(const Json &props) -> void {
    Widget::deserialize_props(props);
    if (props.contains("items")) {
        // 容器类型无法本地确证为顺序容器，operator[] 与 .at() 语义不同（map/json 的 [] 会插入键）
        // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-avoid-unchecked-container-access)
        const auto *items_val = props.at("items");
        if (items_val != nullptr && items_val->is_array()) {
            items_.clear();
            // 容器类型无法本地确证为顺序容器，operator[] 与 .at() 语义不同（map/json 的 [] 会插入键）
            // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-avoid-unchecked-container-access)
            for (const auto &s : *items_val) {
                if (s.is_string()) {
                    items_.push_back(s.as_or<std::string>(""));
                } else {
                    Diagnostics::degraded("items array elements must be strings",
                                          {.where = type_name(), .code = "invalid-prop-value"});
                }
            }
        } else {
            Diagnostics::degraded("items expects array", {.where = type_name(), .code = "invalid-prop-value"});
        }
    }
    if (props.contains("multi_select")) {
        // 容器类型无法本地确证为顺序容器，operator[] 与 .at() 语义不同（map/json 的 [] 会插入键）
        // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-avoid-unchecked-container-access)
        const auto *ms = props.at("multi_select");
        if (ms != nullptr && ms->is_bool()) {
            // 容器类型无法本地确证为顺序容器，operator[] 与 .at() 语义不同（map/json 的 [] 会插入键）
            // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-avoid-unchecked-container-access)
            multi_ = ms->as_or<bool>(false);
        } else {
            Diagnostics::degraded("multi_select expects boolean", {.where = type_name(), .code = "invalid-prop-value"});
        }
    }
}

auto ListView::on_layout(const Constraints &c, const BuildContext & /*ctx*/) -> Size {
    const float w = c.max.has_finite_width() ? c.max.width : 200.0F;
    return c.constrain(Size{.width = w, .height = static_cast<float>(items_.size()) * AURORA_ROW_HEIGHT});
}

auto ListView::on_paint(Painter &p, const Rect &bounds, const BuildContext &ctx) -> void {
    const auto &roles = inherit_theme(ctx).roles;
    Font f;
    f.family = inherit_font_family(ctx);
    f.size_pt = 12.0F;
    for (std::size_t i = 0; i < items_.size(); ++i) {
        const float y = bounds.origin.y + (static_cast<float>(i) * AURORA_ROW_HEIGHT);
        if (is_selected(static_cast<int>(i))) {
            p.fill_rect(Rect{.origin = Point{.x = bounds.origin.x, .y = y},
                             .size = Size{.width = bounds.size.width, .height = AURORA_ROW_HEIGHT}},
                        roles.primary.with_alpha(30));
        }
        p.draw_text(Rect{.origin = Point{.x = bounds.origin.x + 10.0F, .y = y + 5.0F},
                         .size = Size{.width = bounds.size.width - 16.0F, .height = AURORA_ROW_HEIGHT - 8.0F}},
                    // 容器类型无法本地确证为顺序容器，operator[] 与 .at() 语义不同（map/json 的 [] 会插入键）
                    // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-avoid-unchecked-container-access)
                    items_[i], f, roles.on_surface);
    }
}

}  // namespace aurora