#pragma once

/// @file
/// @brief Bounced light for 2D scenes: glowing sprites light what's around them, and lit walls pass light on.

#include <Meow2/Core/Log/Logger.h>
#include <Meow2/Core/Result.h>
#include <Meow2/Graphics/Renderer/Lights2D.h>
#include <Meow2/Graphics/Renderer/PipelineLibrary.h>
#include <Meow2/Graphics/Renderer/RenderDevice.h>
#include <Meow2/Graphics/Renderer/RenderGraph.h>
#include <Meow2/Graphics/Renderer/SpritePass.h>
#include <Meow2/Math/Types.h>

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace Meow2::Renderer
{
/// @brief The part of the world one view's bounced light is worked out for, as a grid of texels: the view and an
///        eighth of it more on each side, so what's just outside still lights it. Plain data.
struct Bounce2DArea
{
    Math::Vec2 origin{};      ///< The corner with the smallest X and Y, world units; a multiple of 32 texels.
    float texelSize = 1.0F;   ///< A texel's width and height, world units.
    std::uint32_t width = 0;  ///< Texels across; a multiple of 32.
    std::uint32_t height = 0; ///< Texels up; a multiple of 32.
};

/// @brief The area for a camera. It moves in whole steps of 32 texels, so probes stay at the same places in the world
///        and the light doesn't shimmer as the camera moves.
/// @param viewProjection The camera's view-projection matrix.
/// @param viewWidth      The view's width in pixels.
/// @param viewHeight     Its height.
/// @return The area: a texel for every 2 × 2 pixels, fewer in views more than 1920 pixels long. Nothing for a
///         perspective camera.
[[nodiscard]] std::optional<Bounce2DArea> bounce2DArea(const Math::Mat4& viewProjection, std::uint32_t viewWidth,
                                                       std::uint32_t viewHeight);

/// @brief From the world to an area's map, for drawing into it and for cullSprites().
/// @param area The area.
/// @return The matrix: the map's first row is its lowest Y.
[[nodiscard]] Math::Mat4 bounce2DViewProjection(const Bounce2DArea& area);

/// @brief A corner of a triangle that counts solids, as `shaders/Bounce2D.hlsl` reads it. Plain data.
struct SolidVertex2D
{
    Math::Vec2 position{}; ///< In the world.
    float winding = 0.0F;  ///< What the triangle adds to each texel it covers: 1 or −1.
};
static_assert(sizeof(SolidVertex2D) == 12, "Bounce2D.hlsl reads 12 bytes per vertex");

/// @brief Triangles whose `winding`s add up to 1 or more inside solids and to 0 outside them and in their holes.
///
/// Every edge of a closed outline covers the area below it, counted up or down by which way the edge runs: no outline
/// has to be cut into triangles first, whatever its shape. Open lines, and shapes thinner than the map can show, are
/// drawn as lines one and a half texels thick, so they still block light.
/// @param occluders The solids.
/// @param area      The area; what's outside it is left out.
/// @param[out] out  Replaced: three per triangle.
void solidTriangles2D(std::span<const std::shared_ptr<const Occluder2D>> occluders, const Bounce2DArea& area,
                      std::vector<SolidVertex2D>& out);

/// @brief The bounced light of one 2D view, by radiance cascades (shaders/Bounce2D.hlsl has the method).
///
/// Light starts at sprites that glow (`emission`) and at walls (occluders) with a lamp's light on them, and ends where
/// it meets the next wall: it bounces once. It falls on `lit` sprites, a little way into walls too. Lights that are
/// everywhere alike (ambient, global) don't bounce.
///
/// One per view: it holds the view's textures (about 50 MB for 1920 × 1080), made again when the view changes size.
/// @par Thread safety
/// Not thread-safe: the thread that builds the frame.
class Bounce2D
{
public:
    /// @brief How many radiance cascades there are: together they look 1364 texels far, across the whole map.
    static constexpr std::uint32_t c_cascades = 5;

    /// @brief Builds the pipelines.
    /// @param device    The device.
    /// @param pipelines Builds the pipelines.
    /// @param shader    `shaders/Bounce2D.hlsl`.
    /// @param log       Receives what can't be made; there's no bounced light then.
    Bounce2D(RenderDevice& device, PipelineLibrary& pipelines, AssetId shader, Log::Logger& log);

    /// @brief Releases the GPU objects.
    ~Bounce2D();

    Bounce2D(const Bounce2D&) = delete;            ///< Not copyable: owns GPU objects.
    Bounce2D& operator=(const Bounce2D&) = delete; ///< Not copyable: owns GPU objects.

    /// @brief Adds the passes that work out the bounced light around a view. Call once a frame at most.
    /// @param graph     The frame's graph, before the sprites' pass.
    /// @param pass      Draws the sprites into the map, and their lights are uploaded through it.
    /// @param frameSlot IRhiDevice::frameSlot().
    /// @param area      bounce2DArea() of the view.
    /// @param sprites   The sprites in that area (cullSprites() with bounce2DViewProjection()), in drawing order.
    /// @param lighting  What lights them; its `bounce` is the strength.
    /// @return What to set SpritePassInputs::bounced to; its pass must then be added, as it's what reads the result.
    ///         Nothing when there's nothing to light or it couldn't be made.
    [[nodiscard]] std::optional<BouncedLight2D> addPasses(RenderGraph& graph, SpritePass& pass, std::uint32_t frameSlot,
                                                          const Bounce2DArea& area, std::span<const SpriteQuad> sprites,
                                                          const SpriteLighting& lighting);

private:
    /// @brief The view's textures. The first six are the map's size, the rest half that.
    enum Map : std::uint8_t
    {
        Reflected, ///< What sprites reflect.
        Emitted,   ///< What they glow with.
        Solid,     ///< How many solids cover a texel.
        NearestA,  ///< The nearest surface and open texel, while it's worked out.
        NearestB,  ///< Likewise; the finished one.
        Light,     ///< The lamps' light in front of surfaces.
        CascadeA,  ///< The even cascades.
        CascadeB,  ///< The odd ones.
        Gathered,  ///< The light for sprites.
        MapCount
    };

    /// @brief An upload buffer and its size.
    struct Upload
    {
        Rhi::BufferHandle buffer{}; ///< The constants, then the solids' vertices.
        std::uint64_t bytes = 0;    ///< Its size.
    };

    /// @brief Destroys the GPU objects (a backend switch, the end).
    void release(Rhi::IRhiDevice& device);
    /// @brief Destroys the textures.
    void releaseMaps(Rhi::IRhiDevice& device);
    /// @brief Makes the textures for a map's size.
    [[nodiscard]] Result<void> ensureMaps(Rhi::IRhiDevice& device, std::uint32_t width, std::uint32_t height);
    /// @brief Makes the frame slot's buffer at least this large.
    [[nodiscard]] Result<void> ensureUpload(Rhi::IRhiDevice& device, Upload& upload, std::uint64_t bytes);

    RenderDevice& m_device;
    PipelineLibrary& m_pipelines;
    Log::Logger& m_log;
    std::optional<PipelineId> m_solidPipeline;                ///< vsSolid, psSolid.
    std::optional<PipelineId> m_seed;                         ///< csSeed.
    std::optional<PipelineId> m_spread;                       ///< csSpread.
    std::optional<PipelineId> m_light;                        ///< csLight.
    std::optional<PipelineId> m_cascade;                      ///< csCascade.
    std::optional<PipelineId> m_resolve;                      ///< csResolve.
    std::array<Rhi::TextureHandle, MapCount> m_maps{};        ///< By Map.
    std::uint32_t m_width = 0;                                ///< The map's width they're for.
    std::uint32_t m_height = 0;                               ///< Its height.
    bool m_used = false;                                      ///< A frame has written them: shader-read between frames.
    bool m_failed = false;                                    ///< Something couldn't be made; reported once.
    std::vector<SolidVertex2D> m_solids;                      ///< The last view's, reused.
    std::array<Upload, Rhi::c_maxFramesInFlight> m_uploads{}; ///< By frame slot.
    DeviceUser m_deviceUser; ///< Last: stops its callbacks before the members they use go away.
};
} // namespace Meow2::Renderer
