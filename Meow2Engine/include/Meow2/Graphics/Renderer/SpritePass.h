/// @file
/// @brief SpritePass: draws sprites (SpriteQuad) over the scene, textured, unlit and alpha-blended.

#pragma once

#include <Meow2/Core/Log/Logger.h>
#include <Meow2/Graphics/Renderer/PipelineLibrary.h>
#include <Meow2/Graphics/Renderer/RenderDevice.h>
#include <Meow2/Graphics/Renderer/RenderGraph.h>
#include <Meow2/Graphics/Renderer/Sprites.h>
#include <Meow2/Graphics/Shader/BindlessLayout.h>
#include <Meow2/Math/Types.h>

#include <array>
#include <cstdint>
#include <optional>
#include <span>

namespace Meow2::Renderer
{
/// @brief Draws sprites in one instanced draw: six vertices per sprite, read from an upload buffer per frame slot
///        (`shaders/Sprites.hlsl`), each sampling its own texture through the bindless heap.
///
/// - **Order:** in the order given; sortSprites() puts them back to front by layer, order and distance.
/// - **Depth:** made with a depth format, it tests against the scene's depth without writing it, so opaque 3D in
///   front hides a sprite; made without, sprites draw over everything (a 2D scene has nothing in front).
/// - **Colour:** texture × tint × `brightness`. Drawn into the HDR scene before the tone map, which multiplies by the
///   exposure; a brightness of 1 / exposure shows sprites at their texture's colour (the tone curve leaves colours
///   below about 0.76 alone).
/// - **Samplers:** its own, linear or nearest (SpriteFilter), clamped at the texture's edges.
/// @par Thread safety
/// Not thread-safe; use on the main thread (the pass it adds records on any).
/// @par Lifetime
/// The RenderDevice, the PipelineLibrary and the Logger must outlive it. It survives a backend switch: its buffers
/// are made again on demand and its samplers restored.
class SpritePass
{
public:
    /// @brief The most sprites one addPass() draws; more are dropped (with a warning once).
    static constexpr std::uint32_t c_maxSprites = 1U << 20U;

    /// @brief Builds the pipeline and the samplers.
    /// @param device      The device.
    /// @param pipelines   Builds the pipeline.
    /// @param shader      `shaders/Sprites.hlsl`.
    /// @param colorFormat The target's format (the scene's HDR colour).
    /// @param depthFormat The scene's depth format to test against, or Unknown to draw on top.
    /// @param log         Receives a pipeline that couldn't be built.
    SpritePass(RenderDevice& device, PipelineLibrary& pipelines, AssetId shader, Rhi::RhiFormat colorFormat,
               Rhi::RhiFormat depthFormat, Log::Logger& log);

    /// @brief Releases the buffers and samplers.
    ~SpritePass();

    SpritePass(const SpritePass&) = delete;            ///< Not copyable: owns GPU objects.
    SpritePass& operator=(const SpritePass&) = delete; ///< Not copyable: owns GPU objects.

    /// @brief Adds the pass that draws `sprites` into a colour target, if there are any. They're copied now.
    /// @param graph          The frame's graph.
    /// @param frameSlot      IRhiDevice::frameSlot().
    /// @param viewProjection The camera's view-projection matrix (FrameConstants::viewProjection).
    /// @param sprites        What to draw, in order.
    /// @param brightness     Multiplies every colour (1 / exposure in an HDR scene).
    /// @param color          The target in the graph.
    /// @param colorTexture   The same texture.
    /// @param depth          The scene's depth in the graph; needed when made with a depth format, ignored without.
    /// @param depthTexture   The same texture.
    void addPass(RenderGraph& graph, std::uint32_t frameSlot, const Math::Mat4& viewProjection,
                 std::span<const SpriteQuad> sprites, float brightness, GraphResource color,
                 Rhi::TextureHandle colorTexture, std::optional<GraphResource> depth = std::nullopt,
                 Rhi::TextureHandle depthTexture = {});

private:
    /// @brief Makes the samplers on a device.
    [[nodiscard]] Result<void> makeSamplers(Rhi::IRhiDevice& device);
    /// @brief Destroys the buffers and samplers (a backend switch, or the end).
    void release(Rhi::IRhiDevice& device);

    RenderDevice& m_device;
    PipelineLibrary& m_pipelines;
    Log::Logger& m_log;
    std::optional<PipelineId> m_pipeline;
    bool m_depthTested = false;                                          ///< Made with a depth format.
    bool m_warnedFull = false;                                           ///< c_maxSprites was reported.
    std::array<Rhi::BufferHandle, Rhi::c_maxFramesInFlight> m_buffers{}; ///< Per frame slot.
    std::array<std::uint64_t, Rhi::c_maxFramesInFlight> m_bufferBytes{}; ///< Their sizes.
    Rhi::SamplerHandle m_linear{};                                       ///< SpriteFilter::Linear, clamped.
    Rhi::SamplerHandle m_nearest{};                                      ///< SpriteFilter::Nearest, clamped.
    DeviceUser m_deviceUser; ///< Last: stops its callbacks before the members they use go away.
};
} // namespace Meow2::Renderer
