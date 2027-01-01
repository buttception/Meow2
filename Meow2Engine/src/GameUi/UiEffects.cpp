/// @file
/// @brief UiEffects (UiEffects.h): the numbers the shader gets, and the lens the other way round.

#include "Meow2/GameUi/UiEffects.h"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <unordered_map>

namespace Meow2::GameUi
{
namespace
{
/// @brief How often a second glitches jump.
constexpr float c_glitchRate = 12.0F;
/// @brief How many slices a page is cut into for glitches.
constexpr float c_glitchSlices = 24.0F;
/// @brief Glitching slices' colours come apart by this share of the jump (`effectSource` in UiShapes.hlsli).
constexpr float c_glitchSplit = 0.25F;
/// @brief A pinch stronger than a third would fold the picture over itself at the corners.
constexpr float c_leastLens = -0.3F;

/// @brief A finite number within limits; 0 for one that isn't finite.
float limited(float value, float low, float high) noexcept
{
    return std::isfinite(value) ? std::clamp(value, low, high) : 0.0F;
}

/// @brief How much further from the middle the page is looked up than the picture's pixel lies. A bulge keeps the
///        middle's size, a pinch the corners' place, so neither pushes anything out of the page.
float lensScale(float lens, float radiusSquared) noexcept
{
    const float scale = 1.0F + lens * radiusSquared;
    return lens < 0.0F ? scale / (1.0F + lens) : scale;
}

/// @brief The other way round: how far out (1: a corner) the picture shows what's `source` out on the page, as a share
///        of `source`.
float shownShare(float lens, float source) noexcept
{
    if (source <= 1e-6F)
    {
        return 1.0F / lensScale(lens, 0.0F);
    }
    if (lens < 0.0F && source >= 1.0F)
    {
        return 1.0F; // past the corners there's nothing of the page
    }
    // lensScale() is at least 1 up to the corners, so what's shown is no further out than its source.
    float low = 0.0F;
    float high = source;
    for (int i = 0; i < 24; ++i)
    {
        const float middle = (low + high) * 0.5F;
        (middle * lensScale(lens, middle * middle) < source ? low : high) = middle;
    }
    return high / source;
}
} // namespace

UiQuadEffect makeUiEffect(const UiEffects& effects, const Math::Vec2& page, float scale, float seconds) noexcept
{
    constexpr float c_far = 10000.0F;
    constexpr float c_turn = 2.0F * std::numbers::pi_v<float>;
    const float length = std::isfinite(effects.waveLength) ? std::max(effects.waveLength, 1.0F) : 1.0F;
    return {.page = page,
            .fringe = limited(effects.colorFringe, -c_far, c_far) * scale,
            .split = limited(effects.colorSplit, -c_far, c_far) * scale,
            .lens = limited(effects.lens, c_leastLens, 1.0F),
            .wave = limited(effects.waveSize, 0.0F, c_far) * scale,
            .waveNumber = c_turn / (length * scale),
            .wavePhase = std::fmod(limited(effects.waveSpeed, -c_far, c_far) * seconds, 1.0F) * c_turn,
            .glitch = limited(effects.glitch, 0.0F, c_far) * scale,
            .glitchSeed = std::floor(std::fmod(seconds, 3600.0F) * c_glitchRate),
            .glitchSlice = std::max(page.y / c_glitchSlices, 1.0F)};
}

float canvasLens(const Scene::Scene& scene, entt::entity canvas)
{
    const Scene::Scene::Registry& registry = scene.registry();
    const UiEffects* effects = registry.valid(canvas) ? registry.try_get<UiEffects>(canvas) : nullptr;
    return effects != nullptr ? limited(effects->lens, c_leastLens, 1.0F) : 0.0F;
}

Math::Vec2 lensSource(float lens, const Math::Vec2& page, const Math::Vec2& at) noexcept
{
    const float corner = 0.25F * (page.x * page.x + page.y * page.y);
    if (lens == 0.0F || corner <= 0.0F)
    {
        return at;
    }
    const float x = at.x - page.x * 0.5F;
    const float y = at.y - page.y * 0.5F;
    const float scale = lensScale(lens, (x * x + y * y) / corner);
    return {page.x * 0.5F + x * scale, page.y * 0.5F + y * scale};
}

UiBox effectBounds(const UiQuadEffect& effect, const UiBox& box) noexcept
{
    const float middleX = effect.page.x * 0.5F;
    const float middleY = effect.page.y * 0.5F;
    const float corner = std::max(std::hypot(middleX, middleY), 1e-6F);
    const float left = box.x - middleX;
    const float top = box.y - middleY;
    const float right = left + box.width;
    const float bottom = top + box.height;
    // The box's nearest and furthest point from the middle: every other one moves by a share between theirs.
    const float nearest = std::hypot(std::max({left, -right, 0.0F}), std::max({top, -bottom, 0.0F})) / corner;
    const float furthest =
        std::hypot(std::max(std::abs(left), std::abs(right)), std::max(std::abs(top), std::abs(bottom))) / corner;
    const float a = effect.lens != 0.0F ? shownShare(effect.lens, nearest) : 1.0F;
    const float b = effect.lens != 0.0F ? shownShare(effect.lens, furthest) : 1.0F;
    const float least = std::min(a, b);
    const float most = std::max(a, b);
    // What moves a pixel's source by this much on the page moves the picture by no more. Two more for smooth edges.
    const float around = std::abs(effect.fringe) * std::max(furthest, 1.0F) + 2.0F;
    const float sideways = around + std::abs(effect.split) + effect.wave + effect.glitch * (1.0F + c_glitchSplit);
    const float x0 = std::min(left * least, left * most) - sideways;
    const float x1 = std::max(right * least, right * most) + sideways;
    const float y0 = std::min(top * least, top * most) - around;
    const float y1 = std::max(bottom * least, bottom * most) + around;
    return {.x = middleX + x0, .y = middleY + y0, .width = x1 - x0, .height = y1 - y0};
}

UiBox shownArea(const UiQuad& quad) noexcept
{
    // Italic letters lean out of their box by their height above or below the baseline.
    const float above = (quad.baseline - quad.box.y) * quad.slant;
    const float below = (quad.baseline - quad.box.y - quad.box.height) * quad.slant;
    const float left = std::max(quad.box.x + std::min({above, below, 0.0F}), quad.clip.x);
    const float right =
        std::min(quad.box.x + quad.box.width + std::max({above, below, 0.0F}), quad.clip.x + quad.clip.width);
    const float top = std::max(quad.box.y, quad.clip.y);
    const float bottom = std::min(quad.box.y + quad.box.height, quad.clip.y + quad.clip.height);
    return effectBounds(
        quad.effect,
        {.x = left, .y = top, .width = std::max(right - left, 0.0F), .height = std::max(bottom - top, 0.0F)});
}

void applyUiEffects(const Scene::Scene& scene, std::span<const UiElement> elements, float seconds,
                    std::span<UiQuad> quads)
{
    const Scene::Scene::Registry& registry = scene.registry();
    std::unordered_map<entt::entity, UiQuadEffect> canvases;
    for (const UiElement& element : elements)
    {
        const UiEffects* effects =
            element.entity == element.canvas ? registry.try_get<UiEffects>(element.canvas) : nullptr;
        if (effects == nullptr)
        {
            continue;
        }
        const UiQuadEffect made =
            makeUiEffect(*effects, {element.box.width, element.box.height}, element.scale, seconds);
        if (made.any())
        {
            canvases.emplace(element.canvas, made);
        }
    }
    if (canvases.empty())
    {
        return;
    }
    std::unordered_map<std::uint32_t, UiQuadEffect> byEntity;
    for (const UiElement& element : elements)
    {
        if (const auto found = canvases.find(element.canvas); found != canvases.end())
        {
            byEntity.emplace(static_cast<std::uint32_t>(element.entity), found->second);
        }
    }
    for (UiQuad& quad : quads)
    {
        if (const auto found = byEntity.find(quad.entity); found != byEntity.end())
        {
            quad.effect = found->second;
        }
    }
}
} // namespace Meow2::GameUi
