#pragma once

/// @file
/// @brief Sprites: the SpriteRenderer and SpriteAnimation components, and turning them into quads to draw
///        (SpritePass draws them).

#include <Meow2/Core/Id/Uuid.h>
#include <Meow2/Math/Batch.h>
#include <Meow2/Math/Bounds.h>
#include <Meow2/Math/Color.h>
#include <Meow2/Math/Types.h>
#include <Meow2/Scene/ComponentRegistry.h>
#include <Meow2/Scene/Scene.h>

#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace Meow2::Renderer
{
/// @brief How a sprite fills its rectangle.
enum class SpriteDrawMode : std::uint8_t
{
    Simple, ///< The region stretched over the sprite, its size the region's pixels over pixelsPerUnit.
    Sliced, ///< 9-slice: the corners keep their size, the edges stretch one way and the middle both, to fill
            ///< `width` × `height` (panels, buttons, speech bubbles).
};

/// @brief How a sprite's texture is sampled.
enum class SpriteFilter : std::uint8_t
{
    Linear,  ///< Smooth (painted art).
    Nearest, ///< The closest texel: pixel art stays crisp at any size.
};

/// @brief Draws a texture, or a region of it, as a flat rectangle in the entity's local XY plane, facing −Z (towards
///        a camera looking along +Z). Unlit, alpha-blended and sorted (see sortSprites()). A component: plain data.
///
/// Its size in world units is the region's pixels divided by `pixelsPerUnit` (Simple), or `width` × `height`
/// (Sliced); the entity's transform moves, turns and scales it.
struct SpriteRenderer
{
    AssetId texture{};                         ///< The texture asset; nothing is drawn without one.
    Math::Color color{1.0F, 1.0F, 1.0F, 1.0F}; ///< Linear tint, multiplied with the texture; `a` is its opacity.
    std::int32_t regionX = 0;                  ///< The region's left edge in the texture, pixels from the left.
    std::int32_t regionY = 0;                  ///< The region's top edge, pixels from the top.
    std::int32_t regionWidth = 0;              ///< The region's width in pixels; 0: the whole texture (and its height).
    std::int32_t regionHeight = 0;             ///< The region's height in pixels; 0: the whole texture.
    float pixelsPerUnit = 100.0F;              ///< Texture pixels per world unit (metre); > 0.
    float pivotX = 0.5F;                       ///< Where the entity's origin is across the sprite: 0 left, 1 right.
    float pivotY = 0.5F;                       ///< Where it is up the sprite: 0 bottom, 1 top.
    bool flipX = false;                        ///< Mirrors it left to right (a character turning round).
    bool flipY = false;                        ///< Mirrors it top to bottom.
    std::int32_t sortingLayer = 0;             ///< Drawn in order of layer (background low, foreground high).
    std::int32_t order = 0;                    ///< Then of order within the layer.
    SpriteFilter filter = SpriteFilter::Linear;       ///< Smooth or pixel-art sampling.
    SpriteDrawMode drawMode = SpriteDrawMode::Simple; ///< Stretched or 9-sliced.
    float width = 1.0F;                               ///< Sliced: its width in world units.
    float height = 1.0F;                              ///< Sliced: its height in world units.
    std::int32_t borderLeft = 0;                      ///< Sliced: the left column's width in region pixels.
    std::int32_t borderRight = 0;                     ///< Sliced: the right column's width in region pixels.
    std::int32_t borderTop = 0;                       ///< Sliced: the top row's height in region pixels.
    std::int32_t borderBottom = 0;                    ///< Sliced: the bottom row's height in region pixels.
    bool lit = false; ///< In a 2D scene: drawn by its lights (Scene::Light, Environment::ambient) instead of as it is.
    AssetId normalMap{};   ///< Lit: which way its surface faces, laid over the same region (green up, as in glTF).
    AssetId emissionMap{}; ///< What glows, laid over the same region; with none, the texture itself.
    float emission = 0.0F; ///< How brightly it glows, whatever the light; above 1 it shows as bloom. 0: not at all.
};

/// @brief Plays a sprite sheet on the entity's SpriteRenderer: the region (or the whole texture) is a grid of
///        `columns` × `rows` frames, numbered left to right and top to bottom, and frames `firstFrame` to
///        `firstFrame + frameCount − 1` are shown in turn. The SpriteRenderer itself isn't changed (the frame is
///        chosen when drawing), so saving a scene never saves an animation's moment. A component: plain data.
struct SpriteAnimation
{
    std::int32_t columns = 1;      ///< Frames across the sheet; ≥ 1.
    std::int32_t rows = 1;         ///< Frames down the sheet; ≥ 1.
    std::int32_t firstFrame = 0;   ///< The first frame shown.
    std::int32_t frameCount = 1;   ///< How many frames it plays; ≥ 1.
    float framesPerSecond = 12.0F; ///< Speed; ≥ 0.
    bool loop = true;              ///< Starts again after the last frame; otherwise stays on it.
    bool playing = true;           ///< Whether it moves; stopped, it shows `firstFrame`.
};

/// @brief A grid of tiles drawn from a tileset texture: level layouts for 2D games. A component: plain data.
///
/// - **Tiles** are numbered across the tileset left to right, then top to bottom: tile 0 is its top-left
///   `tileWidth` × `tileHeight` pixels, the next one to its right (with `spacing` pixels between tiles). `tiles` holds
///   one number per cell, row by row from the top row, left to right; −1 (or a list too short) is an empty cell.
/// - **Placement:** the map's top-left corner is at the entity's origin; columns go along its +X and rows down its −Y,
///   each cell `cellSize` world units square, so cell (column c, row r) covers x from c to c + 1 and y from −r − 1 to
///   −r, in cells. Resizing keeps every tile where it is.
/// - **Drawing:** each tile is a sprite quad with the map's tint, sorting layer and order, and filter.
/// - **Collision:** a Collider2D with the `tilemap` shape on the same entity outlines its non-empty cells.
struct Tilemap
{
    AssetId tileset{};                           ///< The tileset texture.
    std::int32_t tileWidth = 16;                 ///< A tile's width in the tileset, pixels; > 0.
    std::int32_t tileHeight = 16;                ///< A tile's height, pixels; > 0.
    std::int32_t spacing = 0;                    ///< Pixels between tiles in the tileset (padding against bleeding).
    std::int32_t width = 16;                     ///< Cells across; ≥ 0.
    std::int32_t height = 9;                     ///< Cells down; ≥ 0.
    float cellSize = 1.0F;                       ///< A cell's size in world units; > 0.
    std::vector<std::int32_t> tiles{};           ///< width × height tile numbers, row by row from the top; −1 empty.
    Math::Color color{1.0F, 1.0F, 1.0F, 1.0F};   ///< Linear tint.
    std::int32_t sortingLayer = 0;               ///< As SpriteRenderer::sortingLayer.
    std::int32_t order = 0;                      ///< As SpriteRenderer::order.
    SpriteFilter filter = SpriteFilter::Nearest; ///< Pixel art by default.
    bool lit = false; ///< In a 2D scene: drawn by its lights (Scene::Light, Environment::ambient) instead of as it is.
    AssetId normalMap{};   ///< Lit: which way its surface faces, laid out as the tileset (green up, as in glTF).
    AssetId emissionMap{}; ///< What glows, laid out as the tileset; with none, the tileset itself.
    float emission = 0.0F; ///< How brightly it glows, whatever the light; above 1 it shows as bloom. 0: not at all.
};

/// @brief Makes an entity's sprites and tilemaps, and those of everything under it, move at their own speed as the
///        camera moves: far backgrounds slower than the world, foregrounds faster. A component: plain data.
///
/// - **Offset:** a layer is drawn moved by `(camera − (cameraX, cameraY)) × (1 − factor)` on each axis, so at the
///   camera position it was laid out for it is exactly where it was placed. Factor 1 moves with the world (no
///   parallax), 0 stays with the camera (a sky), between them slower than the world (far hills), above 1 faster (a
///   foreground). Only X and Y move; depth and sorting stay as they are.
/// - **Repeat:** a `repeatWidth` (or `repeatHeight`) above 0 draws the layer again every that many world units
///   across (or up), as many times as the camera needs: endless clouds or hills from one strip.
/// - **Where:** the cameras of games apply it (the editor's game viewport, Meow2Renderer); the editor's own view shows
///   layers where they were placed, so they can be edited. It's only drawing: colliders don't move.
/// - The nearest Parallax2D above a sprite wins; layers don't stack.
struct Parallax2D
{
    float factorX = 0.5F;      ///< How much it moves with the world across: 0 with the camera, 1 with the world.
    float factorY = 0.5F;      ///< The same up and down.
    float cameraX = 0.0F;      ///< The camera's X where the layer is drawn as placed, world units.
    float cameraY = 0.0F;      ///< The camera's Y where the layer is drawn as placed, world units.
    float repeatWidth = 0.0F;  ///< Draws it again every this many world units across; 0: once.
    float repeatHeight = 0.0F; ///< Draws it again every this many world units up; 0: once.
};

/// @brief How far a parallax layer is drawn from where it was placed, for a camera.
/// @param parallax The layer's settings.
/// @param camera   The camera's position.
/// @return The offset in X and Y (Z is 0).
[[nodiscard]] Math::Vec3 parallaxOffset(const Parallax2D& parallax, const Math::Vec3& camera);

/// @brief The tile at a cell of a tilemap.
/// @param map    The map.
/// @param column 0 to width − 1.
/// @param row    0 (the top row) to height − 1.
/// @return Its tile number, or −1 for an empty cell or one outside the map.
[[nodiscard]] std::int32_t tileAt(const Tilemap& map, std::int32_t column, std::int32_t row);

/// @brief A texture as sprites see it: where shaders find it and its size. Plain data.
struct SpriteTexture
{
    std::uint32_t heapIndex = 0; ///< Its bindless index (IRhiDevice::bindlessIndex()).
    std::uint32_t width = 0;     ///< Full size, pixels.
    std::uint32_t height = 0;    ///< Full size, pixels.
};

/// @brief Finds a texture asset's GPU texture for sprites, loading it if need be; empty if it can't be had (the sprite
///        isn't drawn).
using SpriteTextureLookup = std::function<std::optional<SpriteTexture>(AssetId)>;

/// @brief How light and glow show on a sprite, with its maps as bindless indices. Plain data.
struct SpriteSurface
{
    bool lit = false;              ///< SpriteRenderer::lit.
    std::uint32_t normalMap = 0;   ///< SpriteTexture::heapIndex of its normal map; 0: flat.
    std::uint32_t emissionMap = 0; ///< SpriteTexture::heapIndex of its emission map; 0: the texture itself.
    float emission = 0.0F;         ///< SpriteRenderer::emission; ≥ 0.

    /// @brief Whether two surfaces look the same.
    /// @return True if they do.
    [[nodiscard]] bool operator==(const SpriteSurface&) const = default;
};

/// @brief One rectangle to draw: its corner and two edges in world space, its part of a texture, its tint, and what
///        it sorts by. A Simple sprite is one; a Sliced one up to nine. Plain data.
struct SpriteQuad
{
    Math::Vec3 origin{};                        ///< World position of its corner at texture coordinates `uv0`.
    Math::Vec3 axisX{};                         ///< From that corner to the next along the sprite's width.
    Math::Vec3 axisY{};                         ///< From that corner to the next up its height.
    Math::Vec2 uv0{};                           ///< Texture coordinates at `origin` (u right, v down the image).
    Math::Vec2 uv1{};                           ///< Texture coordinates at `origin + axisX + axisY`.
    Math::Color color{1.0F, 1.0F, 1.0F, 1.0F};  ///< Linear tint and opacity.
    std::uint32_t texture = 0;                  ///< SpriteTexture::heapIndex.
    SpriteFilter filter = SpriteFilter::Linear; ///< How it's sampled.
    std::int32_t sortingLayer = 0;              ///< SpriteRenderer::sortingLayer.
    std::int32_t order = 0;                     ///< SpriteRenderer::order.
    std::uint32_t entity = 0; ///< The entity's runtime number: the last tie-break, so ties keep one order.
    SpriteSurface surface{};  ///< How light and glow show on it.
};

/// @brief A sprite's part of its texture, in pixels: the region (or the whole texture), and the animation's frame of
///        it if it has one.
/// @param sprite    The sprite.
/// @param animation Its animation, or null.
/// @param size      The texture's width and height.
/// @param seconds   The time the animation has played, in seconds.
/// @return x, y (top left), width and height in pixels; a zero width or height when there's nothing to draw.
[[nodiscard]] std::array<std::int32_t, 4> spriteRegion(const SpriteRenderer& sprite, const SpriteAnimation* animation,
                                                       std::array<std::uint32_t, 2> size, double seconds);

/// @brief The quads that draw a sprite: one (Simple), or up to nine (Sliced), with the entity's transform applied.
/// @param sprite    The sprite.
/// @param animation Its animation, or null.
/// @param texture   Its texture.
/// @param world     Its entity's local-to-world matrix (row vectors).
/// @param seconds   The time its animation has played.
/// @param entity    The entity's runtime number (SpriteQuad::entity).
/// @param[out] out  The quads are added here; nothing is for an empty region or a size not above 0.
/// @param surface   How light shows on them (spriteSurface()).
void buildSpriteQuads(const SpriteRenderer& sprite, const SpriteAnimation* animation, const SpriteTexture& texture,
                      const Math::Mat4& world, double seconds, std::uint32_t entity, std::vector<SpriteQuad>& out,
                      const SpriteSurface& surface = {});

/// @brief The quads that draw a tilemap: one per non-empty cell whose tile is in the tileset.
/// @param map     The map.
/// @param texture Its tileset.
/// @param world   Its entity's local-to-world matrix.
/// @param entity  The entity's runtime number (SpriteQuad::entity).
/// @param[out] out The quads are added here.
/// @param surface How light shows on them.
void buildTilemapQuads(const Tilemap& map, const SpriteTexture& texture, const Math::Mat4& world, std::uint32_t entity,
                       std::vector<SpriteQuad>& out, const SpriteSurface& surface = {});

/// @brief Every SpriteRenderer and Tilemap of a scene as quads, for entities with a WorldTransform and a texture the
///        lookup finds.
/// @param scene    The scene.
/// @param textures Finds the sprites' textures.
/// @param seconds  The time animations have played (the app's clock).
/// @param[out] out Cleared, then filled.
void gatherSprites(Scene::Scene& scene, const SpriteTextureLookup& textures, double seconds,
                   std::vector<SpriteQuad>& out);

/// @brief Puts quads in drawing order: by sorting layer, then order, then farthest from the camera first (so nearer
///        transparent sprites blend over farther ones), then entity and the order they were added in (a sliced
///        sprite's parts).
/// @param quads          The quads.
/// @param cameraPosition The camera's position.
/// @param cameraForward  The direction it looks; the distance is measured along it, as depth is.
void sortSprites(std::vector<SpriteQuad>& quads, const Math::Vec3& cameraPosition, const Math::Vec3& cameraForward);

/// @brief The box around a quad's four corners.
/// @param quad The quad.
/// @return Its smallest and largest corner.
[[nodiscard]] Math::MinMax spriteQuadBounds(const SpriteQuad& quad);

/// @brief The quads a camera can see: those whose box isn't completely outside its frustum, appended in the order
///        given.
/// @param quads    The quads.
/// @param frustum  The camera's frustum (Math::frustumFromMatrix() of its view-projection).
/// @param[out] out The visible quads are added here.
void cullSprites(std::span<const SpriteQuad> quads, const Math::Frustum& frustum, std::vector<SpriteQuad>& out);

/// @brief A square block of a tilemap's cells (SpriteGatherer::c_chunkCells across), culled as one. Plain data.
struct SpriteChunk
{
    Math::Aabb bounds{};           ///< The box around its quads.
    std::vector<SpriteQuad> quads; ///< Its tiles, never empty.
};

/// @brief A tilemap's quads, split into chunks so a camera skips the ones it can't see. Plain data.
struct SpriteTilemap
{
    std::uint32_t entity = 0;        ///< The map's entity (SpriteQuad::entity).
    Math::MinMax bounds{};           ///< The box around all its quads (meaningful when it has chunks).
    std::vector<SpriteChunk> chunks; ///< Its non-empty chunks.
    std::size_t quadCount = 0;       ///< Tiles over all chunks.
};

/// @brief What a scene draws as sprites, ready for any camera: its separate sprites as quads, its tilemaps in chunks.
///        Plain data, cheap to copy: tilemaps are shared, not copied (a changed one is built as a new object, never
///        changed in place).
/// @brief The sprites and tilemaps under one Parallax2D, placed as authored; moved per camera when culled. Plain
///        data.
struct SpriteLayer
{
    std::uint32_t entity = 0;                                     ///< The entity with the Parallax2D.
    Parallax2D parallax{};                                        ///< Its settings.
    std::vector<SpriteQuad> sprites{};                            ///< Its separate sprites' quads.
    std::vector<std::shared_ptr<const SpriteTilemap>> tilemaps{}; ///< Its tilemaps.
    Math::MinMax bounds{}; ///< The box around everything in it, as placed (layers are never empty).
};

/// @brief What a scene draws as sprites, ready for any camera: its separate sprites as quads, its tilemaps in chunks,
///        and what sits under a Parallax2D in layers. Plain data, cheap to copy: tilemaps are shared, not copied (a
///        changed one is built as a new object, never changed in place).
struct SpriteList
{
    std::vector<SpriteQuad> sprites;                            ///< SpriteRenderers' quads (one, or up to nine each).
    std::vector<std::shared_ptr<const SpriteTilemap>> tilemaps; ///< Tilemaps, in the scene's order.
    std::vector<SpriteLayer> layers{}; ///< Parallax layers, in the scene's order; what's in them isn't in the above.
};

/// @brief How many quads a list draws when everything is in view (a layer's repeats not counted).
/// @param list The list.
/// @return Its sprites' quads plus every tile, layers included.
[[nodiscard]] std::size_t spriteQuadCount(const SpriteList& list);

/// @brief The quads of a list a camera can see: separate sprites as cullSprites(), tilemaps chunk by chunk (a chunk
///        completely inside is taken whole, one partly inside tile by tile), then the layers. Sort the result with
///        sortSprites().
///
/// With a camera position, each layer is moved by parallaxOffset() and repeated as its Parallax2D says (the copies
/// the frustum can see, up to 64 each way along one axis, or 32 when it repeats both ways); without one, layers are
/// drawn once, where they were placed (an editor's view).
/// @param list     The list.
/// @param frustum  The camera's frustum.
/// @param[out] out Cleared, then filled.
/// @param camera   The camera's position, for parallax; empty to draw layers as placed.
void cullSprites(const SpriteList& list, const Math::Frustum& frustum, std::vector<SpriteQuad>& out,
                 const std::optional<Math::Vec3>& camera = std::nullopt);

/// @brief Every quad of a list, as if all were in view and layers where they were placed (sprites, then each
///        tilemap's tiles, then the layers').
/// @param list     The list.
/// @param[out] out Cleared, then filled.
void flattenSprites(const SpriteList& list, std::vector<SpriteQuad>& out);

/// @brief Gathers a scene's sprites into a SpriteList each frame, building a tilemap's quads again only when it
///        changed.
///
/// Separate sprites are built every frame (they move and animate, and building one is cheap). A tilemap is built again
/// only when its component, its world matrix or its tileset's GPU texture (after a reload or a backend switch) differs
/// from the last frame; otherwise the last build is reused. The check compares the cells, a memory comparison of the
/// tile list, far cheaper than building its quads.
/// @par Thread safety
/// Not thread-safe; use on the main thread, where the scene changes.
class SpriteGatherer
{
public:
    /// @brief Cells across (and down) one chunk: 32 × 32, up to 1024 tiles culled together.
    static constexpr std::int32_t c_chunkCells = 32;

    /// @brief Fills `out` with a scene's sprites and tilemaps, for entities with a WorldTransform and a texture the
    ///        lookup finds (as gatherSprites()).
    /// @param scene    The scene.
    /// @param textures Finds the textures.
    /// @param seconds  The time animations have played.
    /// @param[out] out Replaced.
    void gather(Scene::Scene& scene, const SpriteTextureLookup& textures, double seconds, SpriteList& out);

    /// @brief How many times a tilemap has been built (first seen or changed), for tests and stats.
    /// @return The count since construction.
    [[nodiscard]] std::uint64_t tilemapBuilds() const
    {
        return m_tilemapBuilds;
    }

private:
    /// @brief A tilemap as last built: what it was built from, and the result.
    struct Cached
    {
        Tilemap map;                                ///< The component as it was.
        Math::Mat4 world{};                         ///< Its world matrix.
        SpriteTexture texture{};                    ///< Its tileset's GPU texture.
        SpriteSurface surface{};                    ///< Its light and glow, with its maps' GPU textures.
        std::shared_ptr<const SpriteTilemap> built; ///< Its quads.
        bool seen = false;                          ///< Found in this frame's gather (the others are dropped).
    };

    std::unordered_map<std::uint32_t, Cached> m_tilemaps; ///< By entity.
    std::uint64_t m_tilemapBuilds = 0;                    ///< tilemapBuilds().
};

/// @brief Registers `SpriteRenderer`, `SpriteAnimation`, `Tilemap` and `Parallax2D` for scene files and the Inspector
/// (called by
///        registerRenderComponents()).
/// @param registry Where.
void registerSpriteComponents(Scene::ComponentRegistry& registry);
} // namespace Meow2::Renderer

namespace Meow2::Scene
{
/// @brief SpriteDrawMode's names in files and the Inspector.
template <>
struct EnumNames<Renderer::SpriteDrawMode>
{
    /// @brief By value.
    static constexpr std::array<std::string_view, 2> c_names{"simple", "sliced"};
};

/// @brief SpriteFilter's names in files and the Inspector.
template <>
struct EnumNames<Renderer::SpriteFilter>
{
    /// @brief By value.
    static constexpr std::array<std::string_view, 2> c_names{"linear", "nearest"};
};
} // namespace Meow2::Scene
