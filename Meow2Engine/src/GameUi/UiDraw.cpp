/// @file
/// @brief Building the UI's quads (UiDraw.h).

#include <Meow2/GameUi/UiDraw.h>
#include <Meow2/GameUi/UiRichText.h>
#include <Meow2/GameUi/UiWidgets.h>

#include <algorithm>
#include <array>
#include <cmath>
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

/// @brief Adds an arc's quad: the square around its circle, with a pixel more for the smooth edge.
void addArc(const UiArc& arc, const Math::Color& color, const UiElement& element, std::vector<UiQuad>& out)
{
    constexpr float c_turn = 360.0F;
    const float outer = std::min(element.box.width, element.box.height) * 0.5F;
    const float sweep = std::clamp(arc.sweep, -c_turn, c_turn) * std::clamp(arc.fill, 0.0F, 1.0F);
    if (!(outer > 0.0F) || !(std::abs(sweep) > 0.01F))
    {
        return;
    }
    // Always clockwise from here: an anticlockwise arc starts where it would end.
    const float start = arc.startAngle + element.turn + std::min(sweep, 0.0F);
    const float inner = arc.thickness > 0.0F ? std::max(outer - arc.thickness * element.scale, 0.0F) : 0.0F;
    const float reach = outer + 1.0F;
    const UiQuad quad{.box = {.x = element.box.x + element.box.width * 0.5F - reach,
                              .y = element.box.y + element.box.height * 0.5F - reach,
                              .width = reach * 2.0F,
                              .height = reach * 2.0F},
                      .uv0 = {-reach, -reach},
                      .uv1 = {reach, reach},
                      .color = color,
                      .kind = UiQuadKind::Arc,
                      .clip = element.clip,
                      .entity = static_cast<std::uint32_t>(element.entity),
                      .arc = {inner, outer, Math::toRadians(start), Math::toRadians(std::abs(sweep))}};
    if (visible(quad.box, quad.clip))
    {
        out.push_back(quad);
    }
}

/// @brief Adds a frame's four corners: two solid quads each.
void addBrackets(const UiBrackets& brackets, const Math::Color& color, const UiElement& element,
                 std::vector<UiQuad>& out)
{
    const UiBox& box = element.box;
    // A small frame keeps gaps between its corners, or it would close into a box.
    const float across = std::min(brackets.length * element.scale, box.width / 3.0F);
    const float up = std::min(brackets.length * element.scale, box.height / 3.0F);
    const float thick = std::min({brackets.thickness * element.scale, across, up});
    const float right = box.x + box.width;
    const float bottom = box.y + box.height;
    // The arms up and down stop where the ones across are, so a see-through colour isn't drawn twice at the corners.
    const float arm = up - thick;
    for (const UiBox& part : {UiBox{.x = box.x, .y = box.y, .width = across, .height = thick},
                              UiBox{.x = right - across, .y = box.y, .width = across, .height = thick},
                              UiBox{.x = box.x, .y = bottom - thick, .width = across, .height = thick},
                              UiBox{.x = right - across, .y = bottom - thick, .width = across, .height = thick},
                              UiBox{.x = box.x, .y = box.y + thick, .width = thick, .height = arm},
                              UiBox{.x = right - thick, .y = box.y + thick, .width = thick, .height = arm},
                              UiBox{.x = box.x, .y = bottom - up, .width = thick, .height = arm},
                              UiBox{.x = right - thick, .y = bottom - up, .width = thick, .height = arm}})
    {
        const UiQuad quad{.box = part,
                          .color = color,
                          .kind = UiQuadKind::Solid,
                          .clip = element.clip,
                          .entity = static_cast<std::uint32_t>(element.entity)};
        if (visible(quad.box, quad.clip))
        {
            out.push_back(quad);
        }
    }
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

/// @brief Bold letters' edge moves out by this share of their size.
constexpr float c_boldDilation = 0.035F;

/// @brief Italic letters lean this far right per unit of height (about 11 degrees).
constexpr float c_italicSlant = 0.2F;

/// @brief Lays out a text in its element (rich text parsed into `rich` and `runs`, sizes scaled to pixels).
/// @return The font, or nothing when it can't be had or there's nothing to lay out.
std::optional<UiFont> layoutTextOf(const UiText& text, const UiElement& element, const UiFontLookup& fonts,
                                   UiRichText& rich, std::vector<UiTextRun>& runs, UiTextLayout& layout)
{
    layout = {};
    runs.clear();
    if (text.size <= 0.0F)
    {
        return std::nullopt;
    }
    std::optional<UiFont> font = fonts(text.font);
    if (!font || font->data == nullptr)
    {
        return std::nullopt;
    }
    const float pixelSize = text.size * element.scale;
    std::string_view plain = text.text;
    if (text.richText)
    {
        // Sizes in tags are canvas units like the UiText's own, so the runs are scaled to pixels for layout.
        parseRichText(text.text, {.color = text.color, .size = text.size}, rich);
        plain = rich.plain;
        for (UiTextRun run : rich.runs)
        {
            run.style.size *= element.scale;
            runs.push_back(run);
        }
    }
    layoutText(*font->data, plain,
               {.size = pixelSize,
                .boxWidth = element.box.width,
                .boxHeight = element.box.height,
                .alignX = text.alignX,
                .alignY = text.alignY,
                .wrap = text.wrap,
                .lineSpacing = text.lineSpacing},
               layout, runs);
    return font;
}

/// @brief Buffers reused from text to text, so drawing text doesn't allocate per element once warm.
struct TextScratch
{
    UiTextLayout layout;         ///< The laid-out text.
    UiRichText rich;             ///< The text with its tags taken out.
    std::vector<UiTextRun> runs; ///< The runs with sizes in pixels.
};

/// @brief Adds a text's quads: its shadow's glyphs and lines (if it has one), then its own.
void addText(const UiText& text, const UiElement& element, const UiFontLookup& fonts, TextScratch& scratch,
             std::vector<UiQuad>& out)
{
    const std::optional<UiFont> font = layoutTextOf(text, element, fonts, scratch.rich, scratch.runs, scratch.layout);
    if (!font || text.text.empty())
    {
        return;
    }
    const float pixelSize = text.size * element.scale;
    UiTextLayout& layout = scratch.layout;
    const UiBox clip = text.overflow == UiOverflow::Clip ? intersect(element.clip, element.box) : element.clip;
    const float outlineUnits = text.outlineWidth * element.scale / pixelSize; // the outline as a share of the size
    const auto styleOf = [&](std::uint32_t run) -> const UiTextStyle*
    {
        return scratch.runs.empty() ? nullptr : &scratch.runs[run].style;
    };
    // shadow: the shadow's colour, with each run's opacity (a faded run casts a faded shadow).
    const auto add = [&](float offsetX, float offsetY, const Math::Color* shadow)
    {
        for (const UiGlyphQuad& glyph : layout.glyphs)
        {
            const UiTextStyle* style = styleOf(glyph.run);
            Math::Color color = style != nullptr ? style->color : text.color;
            Math::Color outlineColor = text.outlineColor;
            if (shadow != nullptr)
            {
                color = {shadow->r, shadow->g, shadow->b, shadow->a * (style != nullptr ? style->color.a : 1.0F)};
                outlineColor = color;
            }
            const float size = glyph.size > 0.0F ? glyph.size : pixelSize;
            const bool bold = style != nullptr && style->bold;
            const bool italic = style != nullptr && style->italic;
            // The outline and bold together can't reach past the distance the atlas stores (its spread).
            const float spreadPixels = font->data->spread * size / font->data->sdfSize;
            const float dilate = bold ? std::min(c_boldDilation * size, spreadPixels * 0.5F) : 0.0F;
            const float outline = std::clamp(outlineUnits * size, 0.0F, std::max(spreadPixels - dilate, 0.0F));
            // Italic letters lean right above the baseline and left below it, so the box grows on both sides.
            const float lean = italic ? c_italicSlant * glyph.height : 0.0F;
            UiQuad quad{.box = {.x = element.box.x + glyph.x + offsetX,
                                .y = element.box.y + glyph.y + offsetY,
                                .width = glyph.width,
                                .height = glyph.height},
                        .uv0 = {glyph.u0, glyph.v0},
                        .uv1 = {glyph.u1, glyph.v1},
                        .color = color,
                        .texture = font->heapIndex,
                        .kind = UiQuadKind::Text,
                        .distanceScale = textDistanceScale(*font->data, size),
                        .outlineWidth = outline,
                        .outlineColor = outlineColor,
                        .clip = clip,
                        .entity = static_cast<std::uint32_t>(element.entity),
                        .dilate = dilate,
                        .slant = italic ? c_italicSlant : 0.0F,
                        .baseline = element.box.y + glyph.baseline + offsetY};
            // visible() is checked on the box grown by the lean, so a slanted letter at a clip edge isn't dropped.
            const UiBox reach{.x = quad.box.x - lean,
                              .y = quad.box.y,
                              .width = quad.box.width + (2.0F * lean),
                              .height = quad.box.height};
            if (visible(reach, quad.clip))
            {
                out.push_back(quad);
            }
        }
        // Underlines and strikethroughs: solid bars in their run's colour (or the shadow's).
        for (const UiTextDecoration& line : layout.decorations)
        {
            const UiTextStyle* style = styleOf(line.run);
            Math::Color color = style != nullptr ? style->color : text.color;
            if (shadow != nullptr)
            {
                color = {shadow->r, shadow->g, shadow->b, shadow->a * color.a};
            }
            const UiQuad quad{.box = {.x = element.box.x + line.x + offsetX,
                                      .y = element.box.y + line.y + offsetY,
                                      .width = line.width,
                                      .height = line.height},
                              .color = color,
                              .kind = UiQuadKind::Solid,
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
        add(text.shadowX * element.scale, -text.shadowY * element.scale, &text.shadowColor);
    }
    add(0.0F, 0.0F, nullptr);
}
} // namespace

namespace
{
/// @brief Where the caret goes for a display offset in laid-out text: its left edge, top and height, relative to the
///        element. Empty text puts it where the first line would start.
UiBox caretBox(const UiTextLayout& layout, const UiText& text, const UiElement& element, const Assets::FontData& font,
               std::size_t offset)
{
    const float width = std::max(1.0F, 2.0F * element.scale);
    if (layout.lineBoxes.empty())
    {
        const float pixelSize = text.size * element.scale;
        const float height = font.sdfSize > 0.0F ? (font.ascent - font.descent) * pixelSize / font.sdfSize : pixelSize;
        float x = 0.0F;
        if (text.alignX == UiAlignX::Center)
        {
            x = element.box.width * 0.5F;
        }
        else if (text.alignX == UiAlignX::Right)
        {
            x = element.box.width - width;
        }
        float y = 0.0F;
        if (text.alignY == UiAlignY::Middle)
        {
            y = (element.box.height - height) * 0.5F;
        }
        else if (text.alignY == UiAlignY::Bottom)
        {
            y = element.box.height - height;
        }
        return {.x = x, .y = y, .width = width, .height = height};
    }
    float x = 0.0F;
    std::size_t line = layout.lineBoxes.size() - 1;
    bool found = false;
    for (const UiTextCharacter& character : layout.characters)
    {
        if (character.offset >= offset)
        {
            x = character.x;
            line = character.line;
            found = true;
            break;
        }
    }
    if (!found)
    {
        // At the end: after the last character, or at the start of the empty line a final break began.
        line = layout.lineBoxes.size() - 1;
        x = layout.lineBoxes[line].x;
        if (!layout.characters.empty() && layout.characters.back().line == line)
        {
            x = layout.characters.back().x + layout.characters.back().advance;
        }
    }
    const UiTextLine& box = layout.lineBoxes[line];
    return {.x = x, .y = box.top, .width = width, .height = box.height};
}

/// @brief The selection's rectangles between two display offsets, one per stretch of a line, relative to the element.
void selectionBoxes(const UiTextLayout& layout, std::size_t from, std::size_t to, std::vector<UiBox>& out)
{
    for (const UiTextCharacter& character : layout.characters)
    {
        if (character.offset < from || character.offset >= to)
        {
            continue;
        }
        const UiTextLine& line = layout.lineBoxes[character.line];
        // A selected line break shows as a little room at the line's end, as text editors do.
        const float width = character.advance > 0.0F ? character.advance : line.height * 0.3F;
        if (!out.empty() && std::abs(out.back().y - line.top) < 0.5F &&
            std::abs(out.back().x + out.back().width - character.x) < 0.5F)
        {
            out.back().width += width;
            continue;
        }
        out.push_back({.x = character.x, .y = line.top, .width = width, .height = line.height});
    }
}
} // namespace

bool layoutElementText(const UiText& text, const UiElement& element, const UiFontLookup& fonts, UiTextLayout& out)
{
    UiRichText rich;
    std::vector<UiTextRun> runs;
    return layoutTextOf(text, element, fonts, rich, runs, out).has_value();
}

namespace
{
/// @brief Adds the selection behind (at `textStart`) and the caret after an edited field's text quads.
void addEditing(const UiInputField& field, const UiText& text, const UiElement& element, const UiFontLookup& fonts,
                const UiTextLayout& layout, const UiStates& states, std::size_t textStart, std::vector<UiQuad>& out)
{
    const std::optional<UiFont> font = fonts(text.font);
    if (!font || font->data == nullptr)
    {
        return;
    }
    const UiBox clip = intersect(element.clip, element.box);
    const auto entity = static_cast<std::uint32_t>(element.entity);
    const std::size_t caret = inputFieldDisplayOffset(field, states.caret);
    const std::size_t anchor = inputFieldDisplayOffset(field, states.selectionAnchor);
    if (caret != anchor)
    {
        std::vector<UiBox> boxes;
        selectionBoxes(layout, std::min(caret, anchor), std::max(caret, anchor), boxes);
        std::vector<UiQuad> quads;
        for (const UiBox& box : boxes)
        {
            const UiQuad quad{.box = {.x = element.box.x + box.x,
                                      .y = element.box.y + box.y,
                                      .width = box.width,
                                      .height = box.height},
                              .color = field.selectionColor,
                              .clip = clip,
                              .entity = entity};
            if (visible(quad.box, quad.clip))
            {
                quads.push_back(quad);
            }
        }
        out.insert(out.begin() + static_cast<std::ptrdiff_t>(textStart), quads.begin(), quads.end());
    }
    if (states.caretVisible)
    {
        const UiBox box = caretBox(layout, text, element, *font->data, caret);
        const UiQuad quad{
            .box = {.x = element.box.x + box.x, .y = element.box.y + box.y, .width = box.width, .height = box.height},
            .color = field.caretColor,
            .clip = clip,
            .entity = entity};
        if (visible(quad.box, quad.clip))
        {
            out.push_back(quad);
        }
    }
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
    // An element's colour with the tints of the widgets that target it.
    const auto tinted = [&tints](entt::entity entity, Math::Color own)
    {
        for (const auto& [target, color] : tints)
        {
            if (target == entity)
            {
                own = {own.r * color.r, own.g * color.g, own.b * color.b, own.a * color.a};
            }
        }
        return own;
    };
    TextScratch scratch; // reused, so its buffers aren't allocated per text
    for (const UiElement& element : elements)
    {
        if (const UiImage* image = registry.try_get<UiImage>(element.entity))
        {
            UiImage shown = *image;
            shown.color = tinted(element.entity, image->color);
            addImage(shown, element, textures, out);
        }
        if (const UiArc* arc = registry.try_get<UiArc>(element.entity))
        {
            addArc(*arc, tinted(element.entity, arc->color), element, out);
        }
        if (const UiBrackets* brackets = registry.try_get<UiBrackets>(element.entity))
        {
            addBrackets(*brackets, tinted(element.entity, brackets->color), element, out);
        }
        if (const UiText* text = registry.try_get<UiText>(element.entity))
        {
            const std::size_t textStart = out.size();
            addText(*text, element, fonts, scratch, out);
            if (states != nullptr && registry.valid(states->editing))
            {
                const UiInputField* field = registry.try_get<UiInputField>(states->editing);
                if (field != nullptr && field->textElement == element.entity)
                {
                    addEditing(*field, *text, element, fonts, scratch.layout, *states, textStart, out);
                }
            }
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
