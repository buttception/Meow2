/// @file
/// @brief Sprites (Sprites.h): regions and animation frames, quads (simple and 9-sliced), gathering and sorting.

#include <Meow2/Core/Profiling/Profile.h>
#include <Meow2/Graphics/Renderer/Sprites.h>
#include <Meow2/Scene/TransformHierarchy.h>

#include <DirectXMath.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <numeric>
#include <tuple>

namespace Meow2::Renderer
{
namespace
{
/// @brief One cell of a sprite before its transform: a rectangle in the sprite's own space (0..width, 0..height,
///        y up) and its part of the texture in pixels (y down). Plain data.
struct Cell
{
    float x0, y0, x1, y1; ///< Corners in sprite space, world units.
    float u0, v0, u1, v1; ///< Texture pixels at (x0, y1) (top left) and (x1, y0) (bottom right).
};

/// @brief Splits a length into three parts for 9-slicing: the two borders keep their size, shrunk evenly when they
///        don't fit.
/// @return The low border and the high border, in the same units as `length`.
std::pair<float, float> borders(float low, float high, float length)
{
    low = std::max(low, 0.0F);
    high = std::max(high, 0.0F);
    if (low + high > length && low + high > 0.0F)
    {
        const float scale = length / (low + high);
        return {low * scale, high * scale};
    }
    return {low, high};
}
} // namespace

std::array<std::int32_t, 4> spriteRegion(const SpriteRenderer& sprite, const SpriteAnimation* animation,
                                         std::array<std::uint32_t, 2> size, double seconds)
{
    const auto textureWidth = static_cast<std::int32_t>(size[0]);
    const auto textureHeight = static_cast<std::int32_t>(size[1]);
    std::int32_t x = sprite.regionX;
    std::int32_t y = sprite.regionY;
    std::int32_t width = sprite.regionWidth > 0 ? sprite.regionWidth : textureWidth - x;
    std::int32_t height = sprite.regionHeight > 0 ? sprite.regionHeight : textureHeight - y;
    if (animation != nullptr && animation->columns > 0 && animation->rows > 0)
    {
        const std::int32_t cellWidth = width / animation->columns;
        const std::int32_t cellHeight = height / animation->rows;
        const std::int32_t count = std::max(animation->frameCount, 1);
        std::int32_t step = 0;
        if (animation->playing && animation->framesPerSecond > 0.0F && seconds > 0.0)
        {
            const double frames = std::floor(seconds * static_cast<double>(animation->framesPerSecond));
            // Past the last frame: round again (loop), or stay on it. fmod keeps a long-running clock in range.
            step = animation->loop ? static_cast<std::int32_t>(std::fmod(frames, static_cast<double>(count)))
                                   : static_cast<std::int32_t>(std::min(frames, static_cast<double>(count - 1)));
        }
        const std::int32_t frame = std::max(animation->firstFrame, 0) + step;
        x += (frame % animation->columns) * cellWidth;
        y += (frame / animation->columns) * cellHeight;
        width = cellWidth;
        height = cellHeight;
    }
    // Clipped to the texture: a region that runs off it draws only what's there.
    const std::int32_t left = std::clamp(x, 0, textureWidth);
    const std::int32_t top = std::clamp(y, 0, textureHeight);
    const std::int32_t right = std::clamp(x + width, 0, textureWidth);
    const std::int32_t bottom = std::clamp(y + height, 0, textureHeight);
    return {left, top, std::max(right - left, 0), std::max(bottom - top, 0)};
}

void buildSpriteQuads(const SpriteRenderer& sprite, const SpriteAnimation* animation, const SpriteTexture& texture,
                      const Math::Mat4& world, double seconds, std::uint32_t entity, std::vector<SpriteQuad>& out,
                      const SpriteSurface& surface)
{
    const std::array<std::int32_t, 4> region =
        spriteRegion(sprite, animation, {texture.width, texture.height}, seconds);
    if (region[2] <= 0 || region[3] <= 0 || !(sprite.pixelsPerUnit > 0.0F) || texture.width == 0 || texture.height == 0)
    {
        return;
    }
    const auto rx = static_cast<float>(region[0]);
    const auto ry = static_cast<float>(region[1]);
    const auto rw = static_cast<float>(region[2]);
    const auto rh = static_cast<float>(region[3]);

    // The cells in sprite space, from its bottom-left corner.
    std::array<Cell, 9> cells{};
    std::size_t count = 0;
    float width = 0.0F;
    float height = 0.0F;
    if (sprite.drawMode == SpriteDrawMode::Sliced)
    {
        width = sprite.width;
        height = sprite.height;
        if (!(width > 0.0F) || !(height > 0.0F))
        {
            return;
        }
        const float ppu = sprite.pixelsPerUnit;
        // Borders in pixels (clipped to the region), then in world units (shrunk if the sprite is too small).
        const auto [leftPx, rightPx] =
            borders(static_cast<float>(sprite.borderLeft), static_cast<float>(sprite.borderRight), rw);
        const auto [bottomPx, topPx] =
            borders(static_cast<float>(sprite.borderBottom), static_cast<float>(sprite.borderTop), rh);
        const auto [left, right] = borders(leftPx / ppu, rightPx / ppu, width);
        const auto [bottom, top] = borders(bottomPx / ppu, topPx / ppu, height);
        const std::array<float, 4> xs{0.0F, left, width - right, width};
        const std::array<float, 4> ys{0.0F, bottom, height - top, height};
        const std::array<float, 4> us{rx, rx + leftPx, rx + rw - rightPx, rx + rw};
        // Texture rows run down: the sprite's bottom row is the region's bottom.
        const std::array<float, 4> vs{ry + rh, ry + rh - bottomPx, ry + topPx, ry};
        for (std::size_t row = 0; row < 3; ++row)
        {
            for (std::size_t column = 0; column < 3; ++column)
            {
                if (xs[column + 1] - xs[column] <= 0.0F || ys[row + 1] - ys[row] <= 0.0F)
                {
                    continue; // a border of 0 (or a middle squeezed out)
                }
                cells[count++] = Cell{.x0 = xs[column],
                                      .y0 = ys[row],
                                      .x1 = xs[column + 1],
                                      .y1 = ys[row + 1],
                                      .u0 = us[column],
                                      .v0 = vs[row + 1],
                                      .u1 = us[column + 1],
                                      .v1 = vs[row]};
            }
        }
    }
    else
    {
        width = rw / sprite.pixelsPerUnit;
        height = rh / sprite.pixelsPerUnit;
        cells[count++] =
            Cell{.x0 = 0.0F, .y0 = 0.0F, .x1 = width, .y1 = height, .u0 = rx, .v0 = ry, .u1 = rx + rw, .v1 = ry + rh};
    }

    using namespace DirectX;
    const XMMATRIX matrix = XMLoadFloat4x4(&world);
    const float pivotX = sprite.pivotX * width;
    const float pivotY = sprite.pivotY * height;
    const float toU = 1.0F / static_cast<float>(texture.width);
    const float toV = 1.0F / static_cast<float>(texture.height);
    for (std::size_t i = 0; i < count; ++i)
    {
        Cell cell = cells[i];
        // A flip mirrors the cells across the sprite and their texture with them.
        if (sprite.flipX)
        {
            cell = Cell{.x0 = width - cell.x1,
                        .y0 = cell.y0,
                        .x1 = width - cell.x0,
                        .y1 = cell.y1,
                        .u0 = cell.u1,
                        .v0 = cell.v0,
                        .u1 = cell.u0,
                        .v1 = cell.v1};
        }
        if (sprite.flipY)
        {
            cell = Cell{.x0 = cell.x0,
                        .y0 = height - cell.y1,
                        .x1 = cell.x1,
                        .y1 = height - cell.y0,
                        .u0 = cell.u0,
                        .v0 = cell.v1,
                        .u1 = cell.u1,
                        .v1 = cell.v0};
        }
        // The quad's origin is its bottom-left corner, whose texture coordinate is (u0, v1).
        const XMVECTOR corner =
            XMVector3TransformCoord(XMVectorSet(cell.x0 - pivotX, cell.y0 - pivotY, 0.0F, 1.0F), matrix);
        const XMVECTOR axisX = XMVector3TransformNormal(XMVectorSet(cell.x1 - cell.x0, 0.0F, 0.0F, 0.0F), matrix);
        const XMVECTOR axisY = XMVector3TransformNormal(XMVectorSet(0.0F, cell.y1 - cell.y0, 0.0F, 0.0F), matrix);
        SpriteQuad quad{.uv0 = Math::Vec2{cell.u0 * toU, cell.v1 * toV},
                        .uv1 = Math::Vec2{cell.u1 * toU, cell.v0 * toV},
                        .color = sprite.color,
                        .texture = texture.heapIndex,
                        .filter = sprite.filter,
                        .sortingLayer = sprite.sortingLayer,
                        .order = sprite.order,
                        .entity = entity,
                        .surface = surface};
        XMStoreFloat3(&quad.origin, corner);
        XMStoreFloat3(&quad.axisX, axisX);
        XMStoreFloat3(&quad.axisY, axisY);
        out.push_back(quad);
    }
}

std::int32_t tileAt(const Tilemap& map, std::int32_t column, std::int32_t row)
{
    if (column < 0 || row < 0 || column >= map.width || row >= map.height)
    {
        return -1;
    }
    const auto index =
        static_cast<std::size_t>(row) * static_cast<std::size_t>(map.width) + static_cast<std::size_t>(column);
    return index < map.tiles.size() ? map.tiles[index] : -1;
}

namespace
{
/// @brief Calls `add(column, row, quad)` for each non-empty cell of a tilemap whose tile is in the tileset, row by
///        row from the top (buildTilemapQuads() and SpriteGatherer's chunks).
template <typename Add>
void forEachTile(const Tilemap& map, const SpriteTexture& texture, const Math::Mat4& world, std::uint32_t entity,
                 const SpriteSurface& surface, Add&& add)
{
    if (map.tileWidth <= 0 || map.tileHeight <= 0 || map.spacing < 0 || !(map.cellSize > 0.0F) || texture.width == 0 ||
        texture.height == 0)
    {
        return;
    }
    // How many tiles the tileset holds across and down (the last tile needs no spacing after it).
    const auto textureWidth = static_cast<std::int32_t>(texture.width);
    const auto textureHeight = static_cast<std::int32_t>(texture.height);
    const std::int32_t columns = (textureWidth + map.spacing) / (map.tileWidth + map.spacing);
    const std::int32_t rows = (textureHeight + map.spacing) / (map.tileHeight + map.spacing);
    if (columns <= 0 || rows <= 0)
    {
        return;
    }
    using namespace DirectX;
    const XMMATRIX matrix = XMLoadFloat4x4(&world);
    const float cell = map.cellSize;
    Math::Vec3 axisX;
    Math::Vec3 axisY;
    XMStoreFloat3(&axisX, XMVector3TransformNormal(XMVectorSet(cell, 0.0F, 0.0F, 0.0F), matrix));
    XMStoreFloat3(&axisY, XMVector3TransformNormal(XMVectorSet(0.0F, cell, 0.0F, 0.0F), matrix));
    const float toU = 1.0F / static_cast<float>(texture.width);
    const float toV = 1.0F / static_cast<float>(texture.height);
    if (map.width <= 0 || map.height <= 0)
    {
        return;
    }
    // Walk the listed cells only, not width × height: the size is a free field, and a typo there (a million columns)
    // must not cost a loop over every empty cell each frame.
    const std::size_t cellCount =
        std::min(map.tiles.size(), static_cast<std::size_t>(map.width) * static_cast<std::size_t>(map.height));
    for (std::size_t index = 0; index < cellCount; ++index)
    {
        const std::int32_t tile = map.tiles[index];
        if (tile < 0 || tile >= columns * rows)
        {
            continue;
        }
        const auto column = static_cast<std::int32_t>(index % static_cast<std::size_t>(map.width));
        const auto row = static_cast<std::int32_t>(index / static_cast<std::size_t>(map.width));
        const auto u0 = static_cast<float>((tile % columns) * (map.tileWidth + map.spacing));
        const auto v0 = static_cast<float>((tile / columns) * (map.tileHeight + map.spacing));
        // The cell's bottom-left corner: rows go down from the origin.
        SpriteQuad quad{.axisX = axisX,
                        .axisY = axisY,
                        .uv0 = Math::Vec2{u0 * toU, (v0 + static_cast<float>(map.tileHeight)) * toV},
                        .uv1 = Math::Vec2{(u0 + static_cast<float>(map.tileWidth)) * toU, v0 * toV},
                        .color = map.color,
                        .texture = texture.heapIndex,
                        .filter = map.filter,
                        .sortingLayer = map.sortingLayer,
                        .order = map.order,
                        .entity = entity,
                        .surface = surface};
        XMStoreFloat3(&quad.origin,
                      XMVector3TransformCoord(XMVectorSet(static_cast<float>(column) * cell,
                                                          -static_cast<float>(row + 1) * cell, 0.0F, 1.0F),
                                              matrix));
        add(column, row, quad);
    }
}
} // namespace

namespace
{
/// @brief A SpriteRenderer's or Tilemap's light and glow, its maps found (a map that can't be had counts as none).
template <typename Component>
SpriteSurface surfaceOf(const Component& component, const SpriteTextureLookup& textures)
{
    const auto map = [&textures](AssetId id) -> std::uint32_t
    {
        const std::optional<SpriteTexture> found = id.isValid() ? textures(id) : std::nullopt;
        return found ? found->heapIndex : 0;
    };
    const float emission = std::isfinite(component.emission) ? std::max(component.emission, 0.0F) : 0.0F;
    return {.lit = component.lit,
            .normalMap = component.lit ? map(component.normalMap) : 0,
            .emissionMap = emission > 0.0F ? map(component.emissionMap) : 0,
            .emission = emission};
}
} // namespace

void buildTilemapQuads(const Tilemap& map, const SpriteTexture& texture, const Math::Mat4& world, std::uint32_t entity,
                       std::vector<SpriteQuad>& out, const SpriteSurface& surface)
{
    forEachTile(map, texture, world, entity, surface,
                [&out](std::int32_t, std::int32_t, const SpriteQuad& quad) { out.push_back(quad); });
}

void gatherSprites(Scene::Scene& scene, const SpriteTextureLookup& textures, double seconds,
                   std::vector<SpriteQuad>& out)
{
    out.clear();
    Scene::Scene::Registry& registry = scene.registry();
    if (!registry.storage<SpriteRenderer>().empty())
    {
        // One storage walked, the rest looked up (as gatherInstances() does: a multi-type view needs a
        // default-constructible allocator, which the scene's isn't).
        for (const auto [entity, sprite] : registry.view<SpriteRenderer>().each())
        {
            const auto* world = registry.try_get<Scene::WorldTransform>(entity);
            if (world == nullptr || !sprite.texture.isValid())
            {
                continue;
            }
            const std::optional<SpriteTexture> texture = textures(sprite.texture);
            if (!texture)
            {
                continue;
            }
            buildSpriteQuads(sprite, registry.try_get<SpriteAnimation>(entity), *texture, world->matrix, seconds,
                             static_cast<std::uint32_t>(entity), out, surfaceOf(sprite, textures));
        }
    }
    if (!registry.storage<Tilemap>().empty())
    {
        for (const auto [entity, map] : registry.view<Tilemap>().each())
        {
            const auto* world = registry.try_get<Scene::WorldTransform>(entity);
            if (world == nullptr || !map.tileset.isValid())
            {
                continue;
            }
            if (const std::optional<SpriteTexture> texture = textures(map.tileset))
            {
                buildTilemapQuads(map, *texture, world->matrix, static_cast<std::uint32_t>(entity), out,
                                  surfaceOf(map, textures));
            }
        }
    }
}

void sortSprites(std::vector<SpriteQuad>& quads, const Math::Vec3& cameraPosition, const Math::Vec3& cameraForward)
{
    MEOW2_PROFILE_ZONE();
    struct Key
    {
        std::int32_t layer;
        std::int32_t order;
        float distance;
        std::uint32_t entity;
        std::uint32_t index;
    };
    std::vector<Key> keys;
    keys.reserve(quads.size());
    for (std::size_t i = 0; i < quads.size(); ++i)
    {
        const SpriteQuad& quad = quads[i];
        const float cx = quad.origin.x + 0.5F * (quad.axisX.x + quad.axisY.x) - cameraPosition.x;
        const float cy = quad.origin.y + 0.5F * (quad.axisX.y + quad.axisY.y) - cameraPosition.y;
        const float cz = quad.origin.z + 0.5F * (quad.axisX.z + quad.axisY.z) - cameraPosition.z;
        keys.push_back({.layer = quad.sortingLayer,
                        .order = quad.order,
                        .distance = cx * cameraForward.x + cy * cameraForward.y + cz * cameraForward.z,
                        .entity = quad.entity,
                        .index = static_cast<std::uint32_t>(i)});
    }
    std::ranges::sort(keys,
                      [](const Key& a, const Key& b)
                      {
                          // Farther first: a larger distance sorts earlier.
                          return std::tuple(a.layer, a.order, -a.distance, a.entity, a.index) <
                                 std::tuple(b.layer, b.order, -b.distance, b.entity, b.index);
                      });
    std::vector<SpriteQuad> sorted;
    sorted.reserve(quads.size());
    for (const Key& key : keys)
    {
        sorted.push_back(quads[key.index]);
    }
    quads = std::move(sorted);
}

Math::MinMax spriteQuadBounds(const SpriteQuad& quad)
{
    using namespace DirectX;
    const XMVECTOR origin = XMLoadFloat3(&quad.origin);
    const XMVECTOR axisX = XMLoadFloat3(&quad.axisX);
    const XMVECTOR axisY = XMLoadFloat3(&quad.axisY);
    const XMVECTOR corner1 = XMVectorAdd(origin, axisX);
    const XMVECTOR corner2 = XMVectorAdd(origin, axisY);
    const XMVECTOR corner3 = XMVectorAdd(corner1, axisY);
    Math::MinMax box;
    XMStoreFloat3(&box.min, XMVectorMin(XMVectorMin(origin, corner1), XMVectorMin(corner2, corner3)));
    XMStoreFloat3(&box.max, XMVectorMax(XMVectorMax(origin, corner1), XMVectorMax(corner2, corner3)));
    return box;
}

void cullSprites(std::span<const SpriteQuad> quads, const Math::Frustum& frustum, std::vector<SpriteQuad>& out)
{
    for (const SpriteQuad& quad : quads)
    {
        const Math::MinMax box = spriteQuadBounds(quad);
        if (Math::test(frustum, Math::aabbFromMinMax(box.min, box.max)) != Math::Containment::Outside)
        {
            out.push_back(quad);
        }
    }
}

Math::Vec3 parallaxOffset(const Parallax2D& parallax, const Math::Vec3& camera)
{
    return {(camera.x - parallax.cameraX) * (1.0F - parallax.factorX),
            (camera.y - parallax.cameraY) * (1.0F - parallax.factorY), 0.0F};
}

namespace
{
/// @brief The quads of separate sprites and tilemaps in a frustum, appended: tilemaps chunk by chunk.
void cullGroup(std::span<const SpriteQuad> sprites, std::span<const std::shared_ptr<const SpriteTilemap>> tilemaps,
               const Math::Frustum& frustum, std::vector<SpriteQuad>& out)
{
    cullSprites(sprites, frustum, out);
    for (const std::shared_ptr<const SpriteTilemap>& map : tilemaps)
    {
        for (const SpriteChunk& chunk : map->chunks)
        {
            switch (Math::test(frustum, chunk.bounds))
            {
                case Math::Containment::Outside:
                    break;
                case Math::Containment::Inside:
                    out.insert(out.end(), chunk.quads.begin(), chunk.quads.end());
                    break;
                case Math::Containment::Intersects:
                    cullSprites(chunk.quads, frustum, out);
                    break;
            }
        }
    }
}

/// @brief A frustum that tests boxes as if they were moved by `shift`: a point p moved by s is inside a plane
///        (n, d) when n · (p + s) + d ≥ 0, i.e. when p is inside (n, d + n · s). So a layer's quads are culled where
///        they will be drawn without moving any of them first.
Math::Frustum shiftedFrustum(const Math::Frustum& frustum, const Math::Vec3& shift)
{
    Math::Frustum moved = frustum;
    for (Math::Vec4& plane : moved.planes)
    {
        plane.w += plane.x * shift.x + plane.y * shift.y + plane.z * shift.z;
    }
    return moved;
}

/// @brief Culls one layer: once where it was placed without a camera, otherwise moved by its parallax and repeated
///        where the camera can see a copy.
void cullLayer(const SpriteLayer& layer, const Math::Frustum& frustum, const std::optional<Math::Vec3>& camera,
               std::vector<SpriteQuad>& out)
{
    if (!camera)
    {
        cullGroup(layer.sprites, layer.tilemaps, frustum, out);
        return;
    }
    const Parallax2D& parallax = layer.parallax;
    const Math::Vec3 base = parallaxOffset(parallax, *camera);
    const bool acrossRepeats = parallax.repeatWidth > 0.0F && std::isfinite(parallax.repeatWidth);
    const bool upRepeats = parallax.repeatHeight > 0.0F && std::isfinite(parallax.repeatHeight);
    // Copies are tried around the one nearest the camera, up to a fixed number each way: a wide perspective view
    // of a narrow strip could otherwise ask for thousands. Each try is one box test.
    const std::int32_t reach = acrossRepeats && upRepeats ? 32 : 64;
    const float centerX = (layer.bounds.min.x + layer.bounds.max.x) * 0.5F + base.x;
    const float centerY = (layer.bounds.min.y + layer.bounds.max.y) * 0.5F + base.y;
    const auto nearest = [](float from, float step)
    {
        const float steps = std::round(from / step);
        // Clamped so a camera far out (or a tiny repeat) can't overflow the copy counter.
        return static_cast<std::int32_t>(std::clamp(steps, -1.0e6F, 1.0e6F));
    };
    const std::int32_t firstX = acrossRepeats ? nearest(camera->x - centerX, parallax.repeatWidth) - reach : 0;
    const std::int32_t lastX = acrossRepeats ? firstX + 2 * reach : 0;
    const std::int32_t firstY = upRepeats ? nearest(camera->y - centerY, parallax.repeatHeight) - reach : 0;
    const std::int32_t lastY = upRepeats ? firstY + 2 * reach : 0;
    for (std::int32_t y = firstY; y <= lastY; ++y)
    {
        for (std::int32_t x = firstX; x <= lastX; ++x)
        {
            const Math::Vec3 shift{base.x + static_cast<float>(x) * parallax.repeatWidth,
                                   base.y + static_cast<float>(y) * parallax.repeatHeight, 0.0F};
            const Math::Vec3 low{layer.bounds.min.x + shift.x, layer.bounds.min.y + shift.y, layer.bounds.min.z};
            const Math::Vec3 high{layer.bounds.max.x + shift.x, layer.bounds.max.y + shift.y, layer.bounds.max.z};
            if (Math::test(frustum, Math::aabbFromMinMax(low, high)) == Math::Containment::Outside)
            {
                continue;
            }
            const std::size_t first = out.size();
            cullGroup(layer.sprites, layer.tilemaps, shiftedFrustum(frustum, shift), out);
            for (std::size_t i = first; i < out.size(); ++i)
            {
                out[i].origin.x += shift.x;
                out[i].origin.y += shift.y;
            }
        }
    }
}

/// @brief Adds a group's quads to `out`, as placed.
void flattenGroup(std::span<const SpriteQuad> sprites, std::span<const std::shared_ptr<const SpriteTilemap>> tilemaps,
                  std::vector<SpriteQuad>& out)
{
    out.insert(out.end(), sprites.begin(), sprites.end());
    for (const std::shared_ptr<const SpriteTilemap>& map : tilemaps)
    {
        for (const SpriteChunk& chunk : map->chunks)
        {
            out.insert(out.end(), chunk.quads.begin(), chunk.quads.end());
        }
    }
}

/// @brief A box grown to hold another.
Math::MinMax grown(const Math::MinMax& box, const Math::MinMax& other)
{
    return {{std::min(box.min.x, other.min.x), std::min(box.min.y, other.min.y), std::min(box.min.z, other.min.z)},
            {std::max(box.max.x, other.max.x), std::max(box.max.y, other.max.y), std::max(box.max.z, other.max.z)}};
}
} // namespace

std::size_t spriteQuadCount(const SpriteList& list)
{
    std::size_t count = list.sprites.size();
    for (const std::shared_ptr<const SpriteTilemap>& map : list.tilemaps)
    {
        count += map->quadCount;
    }
    for (const SpriteLayer& layer : list.layers)
    {
        count += layer.sprites.size();
        for (const std::shared_ptr<const SpriteTilemap>& map : layer.tilemaps)
        {
            count += map->quadCount;
        }
    }
    return count;
}

void cullSprites(const SpriteList& list, const Math::Frustum& frustum, std::vector<SpriteQuad>& out,
                 const std::optional<Math::Vec3>& camera)
{
    MEOW2_PROFILE_ZONE();
    out.clear();
    cullGroup(list.sprites, list.tilemaps, frustum, out);
    for (const SpriteLayer& layer : list.layers)
    {
        cullLayer(layer, frustum, camera, out);
    }
}

void flattenSprites(const SpriteList& list, std::vector<SpriteQuad>& out)
{
    out.clear();
    out.reserve(spriteQuadCount(list));
    flattenGroup(list.sprites, list.tilemaps, out);
    for (const SpriteLayer& layer : list.layers)
    {
        flattenGroup(layer.sprites, layer.tilemaps, out);
    }
}

namespace
{
/// @brief Whether two tilemaps draw the same quads (every field, the cells included).
bool sameTilemap(const Tilemap& a, const Tilemap& b)
{
    return a.tileset == b.tileset && a.tileWidth == b.tileWidth && a.tileHeight == b.tileHeight &&
           a.spacing == b.spacing && a.width == b.width && a.height == b.height && a.cellSize == b.cellSize &&
           a.color.r == b.color.r && a.color.g == b.color.g && a.color.b == b.color.b && a.color.a == b.color.a &&
           a.sortingLayer == b.sortingLayer && a.order == b.order && a.filter == b.filter && a.tiles == b.tiles;
}

/// @brief Whether two matrices are the same, bit for bit (a moved map is built again; no tolerance needed).
bool sameMatrix(const Math::Mat4& a, const Math::Mat4& b)
{
    return std::memcmp(&a, &b, sizeof(Math::Mat4)) == 0;
}

/// @brief A tilemap's quads in chunks of SpriteGatherer::c_chunkCells × c_chunkCells cells.
std::shared_ptr<const SpriteTilemap> buildTilemapChunks(const Tilemap& map, const SpriteTexture& texture,
                                                        const Math::Mat4& world, std::uint32_t entity,
                                                        const SpriteSurface& surface)
{
    auto built = std::make_shared<SpriteTilemap>();
    built->entity = entity;
    // Chunks found by key as tiles come, not a grid of width × height: like the cells, a huge size from a typo must
    // not cost anything for chunks that hold no tile.
    std::unordered_map<std::uint64_t, std::size_t> chunkOf;
    forEachTile(map, texture, world, entity, surface,
                [&](std::int32_t column, std::int32_t row, const SpriteQuad& quad)
                {
                    const auto key = (static_cast<std::uint64_t>(row / SpriteGatherer::c_chunkCells) << 32U) |
                                     static_cast<std::uint32_t>(column / SpriteGatherer::c_chunkCells);
                    const auto [at, added] = chunkOf.try_emplace(key, built->chunks.size());
                    if (added)
                    {
                        built->chunks.emplace_back();
                    }
                    built->chunks[at->second].quads.push_back(quad);
                });
    std::optional<Math::MinMax> all;
    for (SpriteChunk& chunk : built->chunks)
    {
        Math::MinMax box = spriteQuadBounds(chunk.quads.front());
        for (const SpriteQuad& quad : chunk.quads)
        {
            const Math::MinMax next = spriteQuadBounds(quad);
            box.min = {std::min(box.min.x, next.min.x), std::min(box.min.y, next.min.y),
                       std::min(box.min.z, next.min.z)};
            box.max = {std::max(box.max.x, next.max.x), std::max(box.max.y, next.max.y),
                       std::max(box.max.z, next.max.z)};
        }
        chunk.bounds = Math::aabbFromMinMax(box.min, box.max);
        built->quadCount += chunk.quads.size();
        if (all)
        {
            all->min = {std::min(all->min.x, box.min.x), std::min(all->min.y, box.min.y),
                        std::min(all->min.z, box.min.z)};
            all->max = {std::max(all->max.x, box.max.x), std::max(all->max.y, box.max.y),
                        std::max(all->max.z, box.max.z)};
        }
        else
        {
            all = box;
        }
    }
    if (all)
    {
        built->bounds = *all;
    }
    return built;
}
} // namespace

void SpriteGatherer::gather(Scene::Scene& scene, const SpriteTextureLookup& textures, double seconds, SpriteList& out)
{
    MEOW2_PROFILE_ZONE();
    out.sprites.clear();
    out.tilemaps.clear();
    out.layers.clear();
    Scene::Scene::Registry& registry = scene.registry();
    // Parallax layers: what sits under the nearest Parallax2D goes into that layer. No layer in the scene (the usual
    // case) costs one check; otherwise each sprite walks up its parents once.
    const bool anyLayers = !registry.storage<Parallax2D>().empty();
    std::unordered_map<std::uint32_t, std::size_t> layerIndex;
    const auto layerOf = [&](entt::entity entity) -> SpriteLayer*
    {
        if (!anyLayers)
        {
            return nullptr;
        }
        for (entt::entity at = entity; at != entt::null && registry.valid(at);)
        {
            if (const auto* parallax = registry.try_get<Parallax2D>(at))
            {
                const auto number = static_cast<std::uint32_t>(at);
                const auto [found, added] = layerIndex.try_emplace(number, out.layers.size());
                if (added)
                {
                    SpriteLayer& layer = out.layers.emplace_back();
                    layer.entity = number;
                    layer.parallax = *parallax;
                }
                return &out.layers[found->second];
            }
            const auto* parent = registry.try_get<Scene::Parent>(at);
            at = parent != nullptr ? parent->entity : entt::null;
        }
        return nullptr;
    };
    if (!registry.storage<SpriteRenderer>().empty())
    {
        // One storage walked, the rest looked up, as gatherSprites().
        for (const auto [entity, sprite] : registry.view<SpriteRenderer>().each())
        {
            const auto* world = registry.try_get<Scene::WorldTransform>(entity);
            if (world == nullptr || !sprite.texture.isValid())
            {
                continue;
            }
            if (const std::optional<SpriteTexture> texture = textures(sprite.texture))
            {
                SpriteLayer* layer = layerOf(entity);
                buildSpriteQuads(sprite, registry.try_get<SpriteAnimation>(entity), *texture, world->matrix, seconds,
                                 static_cast<std::uint32_t>(entity), layer != nullptr ? layer->sprites : out.sprites,
                                 surfaceOf(sprite, textures));
            }
        }
    }
    for (auto& entry : m_tilemaps)
    {
        entry.second.seen = false;
    }
    if (!registry.storage<Tilemap>().empty())
    {
        for (const auto [entity, map] : registry.view<Tilemap>().each())
        {
            const auto* world = registry.try_get<Scene::WorldTransform>(entity);
            if (world == nullptr || !map.tileset.isValid())
            {
                continue;
            }
            const std::optional<SpriteTexture> texture = textures(map.tileset);
            if (!texture)
            {
                continue;
            }
            const auto number = static_cast<std::uint32_t>(entity);
            const SpriteSurface surface = surfaceOf(map, textures); // its maps too: they may have been reloaded
            Cached& cached = m_tilemaps[number];
            const bool same = cached.built != nullptr && sameMatrix(cached.world, world->matrix) &&
                              cached.texture.heapIndex == texture->heapIndex &&
                              cached.texture.width == texture->width && cached.texture.height == texture->height &&
                              cached.surface == surface && sameTilemap(cached.map, map);
            if (!same)
            {
                cached.map = map;
                cached.world = world->matrix;
                cached.texture = *texture;
                cached.surface = surface;
                cached.built = buildTilemapChunks(map, *texture, world->matrix, number, surface);
                ++m_tilemapBuilds;
            }
            cached.seen = true;
            if (cached.built->quadCount > 0)
            {
                SpriteLayer* layer = layerOf(entity);
                (layer != nullptr ? layer->tilemaps : out.tilemaps).push_back(cached.built);
            }
        }
    }
    // Maps destroyed, without a texture or a transform this frame: their builds go (a map that comes back is built
    // again).
    std::erase_if(m_tilemaps, [](const auto& entry) { return !entry.second.seen; });
    // A layer whose sprites drew nothing (an empty region) goes; the others get the box the cameras test copies with.
    std::erase_if(out.layers, [](const SpriteLayer& layer) { return layer.sprites.empty() && layer.tilemaps.empty(); });
    for (SpriteLayer& layer : out.layers)
    {
        std::optional<Math::MinMax> box;
        for (const SpriteQuad& quad : layer.sprites)
        {
            const Math::MinMax next = spriteQuadBounds(quad);
            box = box ? grown(*box, next) : next;
        }
        for (const std::shared_ptr<const SpriteTilemap>& map : layer.tilemaps)
        {
            box = box ? grown(*box, map->bounds) : map->bounds;
        }
        layer.bounds = *box;
    }
}

void registerSpriteComponents(Scene::ComponentRegistry& registry)
{
    using Scene::component;
    using Scene::field;
    using S = SpriteRenderer;
    // Version 2 added light and glow, both off in older files so they look as they did; an older build drops them.
    const auto addSurface = [](Scene::ComponentDesc desc)
    {
        desc.migrations.push_back({.from = 1,
                                   .up =
                                       [](Scene::FieldTable& table)
                                   {
                                       table.emplace("lit", false);
                                       table.emplace("normalMap", std::string{});
                                       table.emplace("emissionMap", std::string{});
                                       table.emplace("emission", 0.0);
                                   },
                                   .down =
                                       [](Scene::FieldTable& table)
                                   {
                                       for (const char* name : {"lit", "normalMap", "emissionMap", "emission"})
                                       {
                                           table.erase(name);
                                       }
                                   }});
        return desc;
    };
    registry.add(addSurface(component<S>(
        "SpriteRenderer", 2,
        {Scene::withAssetKind(field<S>("texture", [](S& c) -> auto& { return c.texture; }), "texture"),
         field<S>("color", [](S& c) -> auto& { return c.color; }),
         field<S>("regionX", [](S& c) -> auto& { return c.regionX; }),
         field<S>("regionY", [](S& c) -> auto& { return c.regionY; }),
         field<S>("regionWidth", [](S& c) -> auto& { return c.regionWidth; }),
         field<S>("regionHeight", [](S& c) -> auto& { return c.regionHeight; }),
         field<S>("pixelsPerUnit", [](S& c) -> auto& { return c.pixelsPerUnit; }),
         field<S>("pivotX", [](S& c) -> auto& { return c.pivotX; }),
         field<S>("pivotY", [](S& c) -> auto& { return c.pivotY; }),
         field<S>("flipX", [](S& c) -> auto& { return c.flipX; }),
         field<S>("flipY", [](S& c) -> auto& { return c.flipY; }),
         field<S>("sortingLayer", [](S& c) -> auto& { return c.sortingLayer; }),
         field<S>("order", [](S& c) -> auto& { return c.order; }),
         field<S>("filter", [](S& c) -> auto& { return c.filter; }),
         field<S>("drawMode", [](S& c) -> auto& { return c.drawMode; }),
         field<S>("width", [](S& c) -> auto& { return c.width; }),
         field<S>("height", [](S& c) -> auto& { return c.height; }),
         field<S>("borderLeft", [](S& c) -> auto& { return c.borderLeft; }),
         field<S>("borderRight", [](S& c) -> auto& { return c.borderRight; }),
         field<S>("borderTop", [](S& c) -> auto& { return c.borderTop; }),
         field<S>("borderBottom", [](S& c) -> auto& { return c.borderBottom; }),
         field<S>("lit", [](S& c) -> auto& { return c.lit; }),
         Scene::withAssetKind(field<S>("normalMap", [](S& c) -> auto& { return c.normalMap; }), "texture"),
         Scene::withAssetKind(field<S>("emissionMap", [](S& c) -> auto& { return c.emissionMap; }), "texture"),
         field<S>("emission", [](S& c) -> auto& { return c.emission; })})));
    using A = SpriteAnimation;
    registry.add(component<A>("SpriteAnimation", 1,
                              {field<A>("columns", [](A& c) -> auto& { return c.columns; }),
                               field<A>("rows", [](A& c) -> auto& { return c.rows; }),
                               field<A>("firstFrame", [](A& c) -> auto& { return c.firstFrame; }),
                               field<A>("frameCount", [](A& c) -> auto& { return c.frameCount; }),
                               field<A>("framesPerSecond", [](A& c) -> auto& { return c.framesPerSecond; }),
                               field<A>("loop", [](A& c) -> auto& { return c.loop; }),
                               field<A>("playing", [](A& c) -> auto& { return c.playing; })}));
    using T = Tilemap;
    registry.add(addSurface(component<T>(
        "Tilemap", 2,
        {Scene::withAssetKind(field<T>("tileset", [](T& c) -> auto& { return c.tileset; }), "texture"),
         field<T>("tileWidth", [](T& c) -> auto& { return c.tileWidth; }),
         field<T>("tileHeight", [](T& c) -> auto& { return c.tileHeight; }),
         field<T>("spacing", [](T& c) -> auto& { return c.spacing; }),
         field<T>("width", [](T& c) -> auto& { return c.width; }),
         field<T>("height", [](T& c) -> auto& { return c.height; }),
         field<T>("cellSize", [](T& c) -> auto& { return c.cellSize; }),
         field<T>("color", [](T& c) -> auto& { return c.color; }),
         field<T>("sortingLayer", [](T& c) -> auto& { return c.sortingLayer; }),
         field<T>("order", [](T& c) -> auto& { return c.order; }),
         field<T>("filter", [](T& c) -> auto& { return c.filter; }),
         field<T>("tiles", [](T& c) -> auto& { return c.tiles; }), field<T>("lit", [](T& c) -> auto& { return c.lit; }),
         Scene::withAssetKind(field<T>("normalMap", [](T& c) -> auto& { return c.normalMap; }), "texture"),
         Scene::withAssetKind(field<T>("emissionMap", [](T& c) -> auto& { return c.emissionMap; }), "texture"),
         field<T>("emission", [](T& c) -> auto& { return c.emission; })})));
    using P = Parallax2D;
    registry.add(component<P>("Parallax2D", 1,
                              {field<P>("factorX", [](P& c) -> auto& { return c.factorX; }),
                               field<P>("factorY", [](P& c) -> auto& { return c.factorY; }),
                               field<P>("cameraX", [](P& c) -> auto& { return c.cameraX; }),
                               field<P>("cameraY", [](P& c) -> auto& { return c.cameraY; }),
                               field<P>("repeatWidth", [](P& c) -> auto& { return c.repeatWidth; }),
                               field<P>("repeatHeight", [](P& c) -> auto& { return c.repeatHeight; })}));
}
} // namespace Meow2::Renderer
