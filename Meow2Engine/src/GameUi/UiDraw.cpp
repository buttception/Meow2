/// @file
/// @brief Building the UI's quads (UiDraw.h).

#include <Meow2/GameUi/UiDraw.h>
#include <Meow2/GameUi/UiWidgets.h>

#include <algorithm>
#include <array>
#include <utility>
#include <vector>

namespace Meow2::GameUi
{
namespace
{
/// @brief The overlap of two boxes (zero-sized when they don't overlap).
UiBox intersect(const UiBox& a, const UiBox& b) noexcept
{
    const float left = std::max(a.x, b.x);
    const float top = std::max(a.y, b.y);
    const float right = std::min(a.x + a.width, b.x + b.width);
    const float bottom = std::min(a.y + a.height, b.y + b.height);
    return {.x = left, .y = top, .width = std::max(right - left, 0.0F), .height = std::max(bottom - top, 0.0F)};
}

/// @brief Whether a quad would draw anything: a size, and some of it inside its clip.
bool visible(const UiBox& box, const UiBox& clip) noexcept
{
    const UiBox overlap = intersect(box, clip);
    return box.width > 0.0F && box.height > 0.0F && overlap.width > 0.0F && overlap.height > 0.0F;
}

/// @brief Adds an image's quads: one (Simple, or a solid colour), or up to nine (Sliced).
void addImage(const UiImage& image, const UiElement& element, const UiTextureLookup& textures, std::vector<UiQuad>& out)
{
    const UiQuad base{.color = image.color, .clip = element.clip, .entity = static_cast<std::uint32_t>(element.entity)};
    if (!image.texture.isValid())
    {
        UiQuad quad = base;
        quad.box = element.box;
        quad.kind = UiQuadKind::Solid;
        if (visible(quad.box, quad.clip))
        {
            out.push_back(quad);
        }
        return;
    }
    const std::optional<UiTexture> texture = textures(image.texture);
    if (!texture || texture->width == 0 || texture->height == 0)
    {
        return;
    }
    // The region in texture pixels, clamped to the texture (0 width or height: the whole texture).
    const auto textureWidth = static_cast<std::int32_t>(texture->width);
    const auto textureHeight = static_cast<std::int32_t>(texture->height);
    const std::int32_t regionX = std::clamp(image.regionX, 0, textureWidth);
    const std::int32_t regionY = std::clamp(image.regionY, 0, textureHeight);
    const std::int32_t regionWidth =
        image.regionWidth > 0 ? std::min(image.regionWidth, textureWidth - regionX) : textureWidth - regionX;
    const std::int32_t regionHeight =
        image.regionHeight > 0 ? std::min(image.regionHeight, textureHeight - regionY) : textureHeight - regionY;
    if (regionWidth <= 0 || regionHeight <= 0)
    {
        return;
    }
    const auto u = [&](float pixel)
    {
        return pixel / static_cast<float>(textureWidth);
    };
    const auto v = [&](float pixel)
    {
        return pixel / static_cast<float>(textureHeight);
    };
    UiQuad textured = base;
    textured.texture = texture->heapIndex;
    textured.kind = UiQuadKind::Image;

    if (image.mode == UiImageMode::Simple)
    {
        UiBox box = element.box;
        if (image.preserveAspect)
        {
            // Fitted inside, centred: the region's proportions kept.
            const float aspect = static_cast<float>(regionWidth) / static_cast<float>(regionHeight);
            const float width = std::min(box.width, box.height * aspect);
            const float height = width / aspect;
            box = {.x = box.x + (box.width - width) * 0.5F,
                   .y = box.y + (box.height - height) * 0.5F,
                   .width = width,
                   .height = height};
        }
        textured.box = box;
        textured.uv0 = {u(static_cast<float>(regionX)), v(static_cast<float>(regionY))};
        textured.uv1 = {u(static_cast<float>(regionX + regionWidth)), v(static_cast<float>(regionY + regionHeight))};
        if (visible(textured.box, textured.clip))
        {
            out.push_back(textured);
        }
        return;
    }

    // Sliced: three columns and three rows. The borders keep their size on screen (pixels × borderScale units), shrunk
    // in proportion when the box is smaller than both borders together.
    const float unit = element.scale * std::max(image.borderScale, 0.0F);
    const auto border = [](std::int32_t value, std::int32_t limit)
    {
        return static_cast<float>(std::clamp(value, 0, limit));
    };
    const float left = border(image.borderLeft, regionWidth);
    const float right = border(image.borderRight, regionWidth - static_cast<std::int32_t>(left));
    const float top = border(image.borderTop, regionHeight);
    const float bottom = border(image.borderBottom, regionHeight - static_cast<std::int32_t>(top));
    const UiBox& box = element.box;
    const float shrinkX = left + right > 0.0F ? std::min(1.0F, box.width / ((left + right) * unit)) : 1.0F;
    const float shrinkY = top + bottom > 0.0F ? std::min(1.0F, box.height / ((top + bottom) * unit)) : 1.0F;
    const std::array<float, 4> xs{box.x, box.x + left * unit * shrinkX, box.x + box.width - right * unit * shrinkX,
                                  box.x + box.width};
    const std::array<float, 4> ys{box.y, box.y + top * unit * shrinkY, box.y + box.height - bottom * unit * shrinkY,
                                  box.y + box.height};
    const auto fx = static_cast<float>(regionX);
    const auto fy = static_cast<float>(regionY);
    const std::array<float, 4> us{u(fx), u(fx + left), u(fx + static_cast<float>(regionWidth) - right),
                                  u(fx + static_cast<float>(regionWidth))};
    const std::array<float, 4> vs{v(fy), v(fy + top), v(fy + static_cast<float>(regionHeight) - bottom),
                                  v(fy + static_cast<float>(regionHeight))};
    for (std::size_t row = 0; row < 3; ++row)
    {
        for (std::size_t column = 0; column < 3; ++column)
        {
            UiQuad quad = textured;
            quad.box = {
                .x = xs[column], .y = ys[row], .width = xs[column + 1] - xs[column], .height = ys[row + 1] - ys[row]};
            quad.uv0 = {us[column], vs[row]};
            quad.uv1 = {us[column + 1], vs[row + 1]};
            if (visible(quad.box, quad.clip))
            {
                out.push_back(quad);
            }
        }
    }
}

/// @brief Adds a text's quads: its shadow's glyphs (if it has one), then its own.
void addText(const UiText& text, const UiElement& element, const UiFontLookup& fonts, UiTextLayout& layout,
             std::vector<UiQuad>& out)
{
    if (text.text.empty() || text.size <= 0.0F)
    {
        return;
    }
    const std::optional<UiFont> font = fonts(text.font);
    if (!font || font->data == nullptr)
    {
        return;
    }
    const float pixelSize = text.size * element.scale;
    layoutText(*font->data, text.text,
               {.size = pixelSize,
                .boxWidth = element.box.width,
                .boxHeight = element.box.height,
                .alignX = text.alignX,
                .alignY = text.alignY,
                .wrap = text.wrap,
                .lineSpacing = text.lineSpacing},
               layout);
    const UiBox clip = text.overflow == UiOverflow::Clip ? intersect(element.clip, element.box) : element.clip;
    const float distanceScale = textDistanceScale(*font->data, pixelSize);
    // The outline can't reach past the distance the atlas stores (its spread), so it's capped there.
    const float maxOutline = font->data->spread * pixelSize / font->data->sdfSize;
    const float outline = std::clamp(text.outlineWidth * element.scale, 0.0F, maxOutline);
    const auto add = [&](float offsetX, float offsetY, const Math::Color& color, const Math::Color& outlineColor)
    {
        for (const UiGlyphQuad& glyph : layout.glyphs)
        {
            UiQuad quad{.box = {.x = element.box.x + glyph.x + offsetX,
                                .y = element.box.y + glyph.y + offsetY,
                                .width = glyph.width,
                                .height = glyph.height},
                        .uv0 = {glyph.u0, glyph.v0},
                        .uv1 = {glyph.u1, glyph.v1},
                        .color = color,
                        .texture = font->heapIndex,
                        .kind = UiQuadKind::Text,
                        .distanceScale = distanceScale,
                        .outlineWidth = outline,
                        .outlineColor = outlineColor,
                        .clip = clip,
                        .entity = static_cast<std::uint32_t>(element.entity)};
            if (visible(quad.box, quad.clip))
            {
                out.push_back(quad);
            }
        }
    };
    if (text.shadowX != 0.0F || text.shadowY != 0.0F)
    {
        // The shadow takes the outline's shape too, so an outlined text casts an outlined shadow. Y up in units,
        // down on screen.
        add(text.shadowX * element.scale, -text.shadowY * element.scale, text.shadowColor, text.shadowColor);
    }
    add(0.0F, 0.0F, text.color, text.outlineColor);
}
} // namespace

float textDistanceScale(const Assets::FontData& font, float pixelSize) noexcept
{
    if (font.sdfSize <= 0.0F)
    {
        return 0.0F;
    }
    // A stored value of 128 is the outline and each 128 / spread is an atlas pixel, so one unit of the sampled 0..1
    // value is 255 / 128 × spread atlas pixels, and an atlas pixel is pixelSize / sdfSize screen pixels.
    return 255.0F / 128.0F * font.spread * pixelSize / font.sdfSize;
}

void buildUiQuads(const Scene::Scene& scene, std::span<const UiElement> elements, const UiTextureLookup& textures,
                  const UiFontLookup& fonts, std::vector<UiQuad>& out, const UiStates* states)
{
    out.clear();
    const Scene::Scene::Registry& registry = scene.registry();
    // Each tint's colour for its target, found once per frame rather than per element (tints are few).
    std::vector<std::pair<entt::entity, Math::Color>> tints;
    const UiStates noStates{};
    for (const auto [widget, tint] : registry.view<const UiColorTint>().each())
    {
        tints.emplace_back(tint.target != entt::null ? tint.target : widget,
                           tintColor(tint, scene, widget, states != nullptr ? *states : noStates));
    }
    UiTextLayout layout; // reused, so its glyph list isn't allocated per text
    for (const UiElement& element : elements)
    {
        if (const UiImage* image = registry.try_get<UiImage>(element.entity))
        {
            UiImage tinted = *image;
            for (const auto& [target, color] : tints)
            {
                if (target == element.entity)
                {
                    tinted.color = {tinted.color.r * color.r, tinted.color.g * color.g, tinted.color.b * color.b,
                                    tinted.color.a * color.a};
                }
            }
            addImage(tinted, element, textures, out);
        }
        if (const UiText* text = registry.try_get<UiText>(element.entity))
        {
            addText(*text, element, fonts, layout, out);
        }
    }
}

entt::entity elementAt(std::span<const UiElement> elements, float x, float y) noexcept
{
    for (auto it = elements.rbegin(); it != elements.rend(); ++it)
    {
        if (it->depth == 0)
        {
            continue;
        }
        const UiBox area = intersect(it->box, it->clip);
        if (x >= area.x && x < area.x + area.width && y >= area.y && y < area.y + area.height)
        {
            return it->entity;
        }
    }
    return entt::null;
}
} // namespace Meow2::GameUi
