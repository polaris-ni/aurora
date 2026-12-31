// Visual effects demo (expanded):
//   1 Default      - original blend_mode (Multiply + blue tint), shader_mask LinearFade, cache_layer blocks preserved
//   verbatim on top. 2 Options      - blur, backdrop_filter (both overloads + BackdropFilterSpec fields), refraction +
//   RefractionSpec,
//                    color_matrix factories + strength, noise + NoiseSpec, blend_mode all 8 BlendMode values,
//                    shader_mask all 3 ShaderMaskKind values, cache_layer.
//   3 Combinations - effect stacks (backdrop + noise + tint, refraction + blend, matrix + mask) and cache invalidation
//   note.
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "demo_common.h"

namespace {

auto effect_panel(const std::string &text, const au::Modifier &m, float w = 280.0F, float h = 40.0F) -> au::Node {
    auto t = std::make_shared<au::Text>(au::LocalizedString{text});
    t->set_modifier(m.size(w, h));
    return au::Node{t};
}

auto stripes(float h) -> au::Node {
    const au::Color cols[] = {au::Color{239, 68, 68}, au::Color{245, 158, 11}, au::Color{34, 197, 94},
                              au::Color{59, 130, 246}, au::Color{168, 85, 247}};
    std::vector<au::Node> cells;
    for (const auto &c : cols) {
        auto cell = std::make_shared<au::Text>(au::LocalizedString{""});
        cell->set_modifier(au::Modifier{}.size(56.0F, h).background(c));
        cells.emplace_back(cell);
    }
    return au::Node{std::make_shared<au::Row>(std::move(cells))};
}

auto glass_stack(const au::Modifier &m, const std::string &label, float h = 72.0F) -> au::Node {
    auto card = effect_panel(label, m, 280.0F, h);
    return au::Node{std::make_shared<au::Stack>(std::vector<au::Node>{stripes(h), std::move(card)})};
}

}  // namespace

// NOLINTNEXTLINE(bugprone-exception-escape)
auto main() -> int {
    // 1 Default: exact original first-screen nodes.
    au::Text blend{au::LocalizedString{"blend_mode: Multiply + blue tint"}};
    blend.set_modifier(au::Modifier{}
                           .padding(12.0F)
                           .background(au::Color{255, 255, 255})
                           .blend_mode(au::BlendMode::Multiply, au::Color::blue()));

    au::Text fade{au::LocalizedString{"shader_mask: LinearFade top bright -> bottom fade"}};
    fade.set_modifier(au::Modifier{}
                          .size(300.0F, 56.0F)
                          .background(pal::AURORA_ACCENT)
                          .shader_mask(au::ShaderMaskKind::LinearFade, 1.0F));

    au::Text cached{au::LocalizedString{"cache_layer: subtree offscreen cache (reused while size unchanged)"}};
    cached.set_modifier(au::Modifier{}
                            .padding(12.0F)
                            .background(pal::AURORA_PRIMARY_SOFT)
                            .border(1.0F, pal::AURORA_BORDER)
                            .cache_layer());

    au::Node default_body = au::Column{
        GradientTitle{"Visual Effects"},
        gap(10),
        std::move(blend),
        gap(10),
        std::move(fade),
        gap(10),
        std::move(cached),
    };

    // 2 Options
    std::vector<au::Node> props;
    props.push_back(demo_prop_label("2 Options - all Modifier visual effects"));
    props.emplace_back(au::Text{"1) blur(float radius): gaussian blur of the element content (radius dp)."});
    props.push_back(effect_panel("blur(2.0) - soft text",
                                 au::Modifier{}.background(au::Color{255, 235, 190, 255}).blur(2.0F), 280.0F, 40.0F));
    props.push_back(effect_panel("blur(0) - no blur",
                                 au::Modifier{}.background(au::Color{255, 235, 190, 255}).blur(0.0F), 280.0F, 40.0F));
    props.emplace_back(
        au::Text{"2) backdrop_filter(float radius) and backdrop_filter(const BackdropFilterSpec&). Spec fields: "
                 "blur_radius=0, adjust(ColorAdjust{saturation=1, brightness=0, contrast=1}), tint, tint_strength=0, "
                 "tint_mode=BlendMode::Overlay, corner_radius=0, respect_shape=true. Requires colorful backdrop."});
    props.emplace_back(au::Text{"backdrop_filter(6.0F) over stripes:"});
    props.push_back(glass_stack(au::Modifier{}.backdrop_filter(6.0F), "backdrop_filter(6.0F)", 64.0F));
    {
        au::BackdropFilterSpec spec;
        spec.blur_radius = 5.0F;
        spec.adjust = au::ColorAdjust{.saturation = 0.6F, .brightness = 0.10F, .contrast = 1.2F};
        spec.tint = au::Color::blue();
        spec.tint_strength = 0.35F;
        spec.tint_mode = au::BlendMode::Overlay;
        spec.corner_radius = 20.0F;
        spec.respect_shape = true;
        props.emplace_back(
            au::Text{"backdrop_filter(BackdropFilterSpec{blur_radius=5, saturation=0.6, brightness=0.1, contrast=1.2, "
                     "blue tint 0.35 Overlay, corner_radius=20, respect_shape=true}):"});
        props.push_back(glass_stack(au::Modifier{}.backdrop_filter(spec), "spec glass", 72.0F));
    }
    props.emplace_back(
        au::Text{"3) refraction(RefractionSpec{corner_radius=0, edge_width=14, strength=10, chromatic_shift=0, "
                 "respect_shape=true}): edge displacement lens."});
    {
        au::RefractionSpec refr;
        refr.corner_radius = 18.0F;
        refr.edge_width = 14.0F;
        refr.strength = 10.0F;
        refr.chromatic_shift = 1.5F;
        refr.respect_shape = true;
        props.push_back(glass_stack(au::Modifier{}.refraction(refr), "refraction lens", 72.0F));
    }
    props.emplace_back(
        au::Text{"4) color_matrix(ColorMatrix matrix, float strength = 1.0F): ColorMatrix has array<float,20> m "
                 "(row-major 4x5) and static factories identity(), saturation(s), brightness(b), contrast(c). "
                 "Saturation 0=grayscale, 1=identity. strength interpolates identity->matrix (0.0 / 0.5 / 1.0)."});
    props.emplace_back(au::Row{
        effect_panel(
            "matrix saturation(0) strength 0.0",
            au::Modifier{}.background(pal::AURORA_ACCENT).color_matrix(au::ColorMatrix::saturation(0.0F), 0.0F), 190.0F,
            40.0F),
        effect_panel(
            "strength 0.5",
            au::Modifier{}.background(pal::AURORA_ACCENT).color_matrix(au::ColorMatrix::saturation(0.0F), 0.5F), 130.0F,
            40.0F),
        effect_panel(
            "strength 1.0 gray",
            au::Modifier{}.background(pal::AURORA_ACCENT).color_matrix(au::ColorMatrix::saturation(0.0F), 1.0F), 170.0F,
            40.0F),
    });
    {
        au::ColorMatrix custom = au::ColorMatrix::identity();
        custom.m[0] = 1.2F;  // R gain
        custom.m[6] = 0.8F;  // G gain
        custom.m[12] = 0.6F;  // B gain
        custom.m[4] = 0.05F;  // R offset
        props.emplace_back(au::Text{"custom 4x5 matrix example (R*1.2+0.05, G*0.8, B*0.6) + brightness(0.15):"});
        props.emplace_back(au::Row{
            effect_panel("custom matrix", au::Modifier{}.background(pal::AURORA_ACCENT).color_matrix(custom, 1.0F),
                         160.0F, 40.0F),
            effect_panel(
                "brightness(0.15)",
                au::Modifier{}.background(pal::AURORA_ACCENT).color_matrix(au::ColorMatrix::brightness(0.15F), 1.0F),
                170.0F, 40.0F),
            effect_panel(
                "contrast(1.5)",
                au::Modifier{}.background(pal::AURORA_ACCENT).color_matrix(au::ColorMatrix::contrast(1.5F), 1.0F),
                160.0F, 40.0F),
        });
    }
    props.emplace_back(
        au::Text{"5) noise(NoiseSpec{intensity [0,1], cell_size=1.0, seed=0 deterministic <=16777215, "
                 "mode=BlendMode::Overlay}): intensity 0 matches original bit-for-bit; same seed reproducible."});
    props.emplace_back(au::Row{
        effect_panel(
            "noise intensity 0",
            au::Modifier{}
                .background(pal::AURORA_PRIMARY)
                .noise(au::NoiseSpec{.intensity = 0.0F, .cell_size = 1.0F, .seed = 0, .mode = au::BlendMode::Overlay}),
            170.0F, 40.0F),
        effect_panel(
            "noise .35 cell 1 seed 7",
            au::Modifier{}
                .background(pal::AURORA_PRIMARY)
                .noise(au::NoiseSpec{.intensity = 0.35F, .cell_size = 1.0F, .seed = 7, .mode = au::BlendMode::Overlay}),
            190.0F, 40.0F),
        effect_panel(
            "noise .5 cell 3 seed 42",
            au::Modifier{}
                .background(pal::AURORA_PRIMARY)
                .noise(au::NoiseSpec{.intensity = 0.5F, .cell_size = 3.0F, .seed = 42, .mode = au::BlendMode::Screen}),
            190.0F, 40.0F),
    });
    props.emplace_back(
        au::Text{"6) blend_mode(BlendMode, Color tint, float strength=1.0): all 8 BlendMode values on a white panel "
                 "with blue tint strength 0.8."});
    {
        const std::pair<au::BlendMode, const char *> modes[] = {
            {au::BlendMode::Normal, "Normal"},         {au::BlendMode::Multiply, "Multiply"},
            {au::BlendMode::Screen, "Screen"},         {au::BlendMode::Overlay, "Overlay"},
            {au::BlendMode::Darken, "Darken"},         {au::BlendMode::Lighten, "Lighten"},
            {au::BlendMode::Difference, "Difference"}, {au::BlendMode::Exclusion, "Exclusion"},
        };
        std::vector<au::Node> row;
        for (const auto &[mode, name] : modes) {
            row.push_back(effect_panel(
                std::string{name},
                au::Modifier{}.background(au::Color{255, 255, 255}).blend_mode(mode, au::Color::blue(), 0.8F), 120.0F,
                34.0F));
        }
        props.emplace_back(au::Row{std::move(row)});
    }
    props.emplace_back(au::Text{
        "7) shader_mask(ShaderMaskKind, float strength=1.0): all 3 ShaderMaskKind values (LinearFade top bright -> "
        "bottom fade, LinearRise bottom bright -> top fade, RadialFade center bright -> edge fade)."});
    props.emplace_back(au::Row{
        effect_panel("LinearFade",
                     au::Modifier{}.background(pal::AURORA_ACCENT).shader_mask(au::ShaderMaskKind::LinearFade, 1.0F),
                     150.0F, 48.0F),
        effect_panel("LinearRise",
                     au::Modifier{}.background(pal::AURORA_ACCENT).shader_mask(au::ShaderMaskKind::LinearRise, 1.0F),
                     150.0F, 48.0F),
        effect_panel("RadialFade",
                     au::Modifier{}.background(pal::AURORA_ACCENT).shader_mask(au::ShaderMaskKind::RadialFade, 1.0F),
                     150.0F, 48.0F),
    });
    props.emplace_back(
        au::Text{"8) cache_layer(): no-arg offscreen layer cache. Reused while size/content unchanged; dynamic "
                 "property changes (color/opacity/text) invalidate the cache and re-record the layer; "
                 "transforms/scroll outside the cache do not invalidate it."});
    props.push_back(
        effect_panel("cache_layer() static panel",
                     au::Modifier{}.background(pal::AURORA_PRIMARY_SOFT).border(1.0F, pal::AURORA_BORDER).cache_layer(),
                     280.0F, 40.0F));

    // 3 Combinations
    std::vector<au::Node> comb;
    comb.push_back(demo_prop_label("3 Combinations - stacked effects"));
    comb.emplace_back(au::Text{"backdrop_filter(spec glass) + noise(0.2, seed 99) + shader_mask(RadialFade, 0.85):"});
    {
        au::BackdropFilterSpec spec;
        spec.blur_radius = 4.0F;
        spec.tint = au::Color{255, 255, 255};
        spec.tint_strength = 0.25F;
        spec.corner_radius = 16.0F;
        au::NoiseSpec noise{.intensity = 0.2F, .cell_size = 2.0F, .seed = 99, .mode = au::BlendMode::Overlay};
        comb.push_back(glass_stack(
            au::Modifier{}.backdrop_filter(spec).noise(noise).shader_mask(au::ShaderMaskKind::RadialFade, 0.85F),
            "stacked glass+noise+mask", 80.0F));
    }
    comb.emplace_back(au::Text{"refraction(chromatic_shift=2.5) + blend_mode(Screen, white, 0.6) + cache_layer():"});
    {
        au::RefractionSpec refr;
        refr.edge_width = 12.0F;
        refr.strength = 12.0F;
        refr.chromatic_shift = 2.5F;
        comb.push_back(glass_stack(au::Modifier{}
                                       .refraction(refr)
                                       .blend_mode(au::BlendMode::Screen, au::Color{255, 255, 255}, 0.6F)
                                       .cache_layer(),
                                   "refraction+screen+cache", 76.0F));
    }
    comb.emplace_back(
        au::Text{"color_matrix(saturation(0.2) -> strength 1) + blur(1.5) + shader_mask(LinearFade) on accent card:"});
    comb.push_back(effect_panel("desaturated + blurred + faded",
                                au::Modifier{}
                                    .background(pal::AURORA_ACCENT)
                                    .color_matrix(au::ColorMatrix::saturation(0.2F), 1.0F)
                                    .blur(1.5F)
                                    .shader_mask(au::ShaderMaskKind::LinearFade, 1.0F),
                                300.0F, 60.0F));

    return run_sections_demo(std::move(default_body), demo_group(std::move(props), 6.0F),
                             demo_group(std::move(comb), 8.0F), "Visual Effects · Aurora Demo", 560.0F, 420.0F,
                             "visual_effects");
}
