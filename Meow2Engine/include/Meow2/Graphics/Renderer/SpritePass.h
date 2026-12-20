/// @file
/// @brief SpritePass: draws sprites (SpriteQuad) over the scene, textured, unlit and alpha-blended.

#pragma once

#include <Meow2/Core/Log/Logger.h>
#include <Meow2/Graphics/Renderer/Lights2D.h>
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
#include <vector>

namespace Meow2::Renderer
{
/// @brief What one view's sprites are drawn with: SpritePass::addPass()'s arguments, for the debug passes. Plain data.
struct SpritePassInputs
{
    std::uint32_t frameSlot = 0;              ///< IRhiDevice::frameSlot().
    Math::Mat4 viewProjection{};              ///< The camera's view-projection matrix.
    std::span<const SpriteQuad> sprites{};    ///< What to draw, in order. Copied when the pass is added.
    GraphResource color{};                    ///< The target in the graph.
    Rhi::TextureHandle colorTexture{};        ///< The same texture.
    std::optional<GraphResource> depth{};     ///< The scene's depth in the graph; needed with a depth format.
    Rhi::TextureHandle depthTexture{};        ///< The same texture.
    const SpriteLighting* lighting = nullptr; ///< What lights the `lit` ones; null: nothing.
};

/// @brief Draws sprites in one instanced draw: six vertices per sprite, read from an upload buffer
///        (`shaders/Sprites.hlsl`), each sampling its own texture through the bindless heap.
///
/// - **Frames:** call beginFrame() once a frame, before the first pass. Each addPass(), addPickPass() or addMaskPass()
///   gets a buffer of its own (per frame slot), so several views in one frame (the editor's two viewports) each draw
///   with their own camera and sprites.
/// - **Order:** in the order given; sortSprites() puts them back to front by layer, order and distance.
/// - **Depth:** made with a depth format, it tests against the scene's depth without writing it, so opaque 3D in
///   front hides a sprite; made without, sprites draw over everything (a 2D scene has nothing in front).
/// - **Colour:** texture × tint × `brightness`. Drawn into the HDR scene before the tone map. A brightness of 1
///   shows sprites at their texture's colour whatever the scene's exposure, which only multiplies light (the tone
///   curve leaves colours below about 0.76 alone).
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
    /// @param pickFormat  The format of the editor's mask target, which addPickPass() and addMaskPass() draw into;
    ///                    Unknown (the default) for neither.
    SpritePass(RenderDevice& device, PipelineLibrary& pipelines, AssetId shader, Rhi::RhiFormat colorFormat,
               Rhi::RhiFormat depthFormat, Log::Logger& log, Rhi::RhiFormat pickFormat = Rhi::RhiFormat::Unknown);

    /// @brief Releases the buffers and samplers.
    ~SpritePass();

    SpritePass(const SpritePass&) = delete;            ///< Not copyable: owns GPU objects.
    SpritePass& operator=(const SpritePass&) = delete; ///< Not copyable: owns GPU objects.

    /// @brief Adds the pass that draws `sprites` into a colour target, if there are any. They're copied now.
    /// @param graph          The frame's graph.
    /// @param frameSlot      IRhiDevice::frameSlot().
    /// @param viewProjection The camera's view-projection matrix (FrameConstants::viewProjection).
    /// @param sprites        What to draw, in order.
    /// @param brightness     Multiplies every colour; 1 keeps them.
    /// @param color          The target in the graph.
    /// @param colorTexture   The same texture.
    /// @param depth          The scene's depth in the graph; needed when made with a depth format, ignored without.
    /// @param depthTexture   The same texture.
    /// @param lighting       What lights the sprites that are `lit` (a 2D scene's); null: they're drawn as they are.
    ///                       Copied now.
    void addPass(RenderGraph& graph, std::uint32_t frameSlot, const Math::Mat4& viewProjection,
                 std::span<const SpriteQuad> sprites, float brightness, GraphResource color,
                 Rhi::TextureHandle colorTexture, std::optional<GraphResource> depth = std::nullopt,
                 Rhi::TextureHandle depthTexture = {}, const SpriteLighting* lighting = nullptr);

    /// @brief Adds a debug view of the sprites (psDebug) instead of addPass(). Its pipeline is built on first use.
    /// @param graph  The frame's graph.
    /// @param inputs As addPass()'s.
    /// @param view   MEOW2_DEBUG_VIEW_*; one of those that say something about sprites
    ///               (DebugViewEntry::spriteLabel).
    void addDebugPass(RenderGraph& graph, const SpritePassInputs& inputs, std::uint32_t view);

    /// @brief Adds the wireframe of the sprites: the edges of every rectangle, a tilemap's tiles too. Its pipeline is
    ///        built on first use.
    /// @param graph  The frame's graph.
    /// @param inputs As addPass()'s.
    void addWirePass(RenderGraph& graph, const SpritePassInputs& inputs);

    /// @brief Starts a frame: this frame slot's buffers are free again (beginFrame() of the device waited for its
    ///        last frame). Call once a frame, before the first addPass() or addPickPass().
    /// @param frameSlot IRhiDevice::frameSlot().
    void beginFrame(std::uint32_t frameSlot);

    /// @brief Adds the editor's pick pass for sprites: every pixel of `sprites` near `pickPixel` that isn't
    ///        see-through (opacity below 0.1) appends a record to the pick buffer, with the sprite's entity and its
    ///        place in `sprites` + 1 (MEOW2_PICK_* in `shaders/Meow2Shared.hlsli`). No depth test, like the meshes'
    ///        pick: everything under the cursor is found, and the reader orders it. Does nothing without sprites or
    ///        when made without a pick format.
    /// @param graph          The frame's graph.
    /// @param frameSlot      IRhiDevice::frameSlot().
    /// @param viewProjection The camera's view-projection matrix.
    /// @param sprites        The sprites as drawn, in order (the order decides which is on top).
    /// @param target         The pass's target in the graph (its colour is not kept).
    /// @param targetTexture  The same texture, of the pick format.
    /// @param pickBuffer     The pick buffer's writable heap index (IRhiDevice::bindlessStorageIndex()).
    /// @param pickPixel      The picked pixel, x | y << 16, in the target's pixels.
    /// @param writes         The pick buffer in the graph, written by the pass.
    void addPickPass(RenderGraph& graph, std::uint32_t frameSlot, const Math::Mat4& viewProjection,
                     std::span<const SpriteQuad> sprites, GraphResource target, Rhi::TextureHandle targetTexture,
                     std::uint32_t pickBuffer, std::uint32_t pickPixel, std::span<const GraphAccess> writes);

    /// @brief Adds the editor's selection-mask pass for sprites: writes 1 into the mask over each of `sprites`' whole
    ///        rectangle (see-through parts included), so the selection outline is drawn around their quads. No depth
    ///        test, like the meshes' mask: a selected sprite behind something is still outlined. Does nothing without
    ///        sprites or when made without a pick format.
    /// @param graph          The frame's graph.
    /// @param frameSlot      IRhiDevice::frameSlot().
    /// @param viewProjection The camera's view-projection matrix.
    /// @param sprites        The selected sprites, in any order.
    /// @param target         The mask in the graph, already cleared.
    /// @param targetTexture  The same texture, of the pick format.
    void addMaskPass(RenderGraph& graph, std::uint32_t frameSlot, const Math::Mat4& viewProjection,
                     std::span<const SpriteQuad> sprites, GraphResource target, Rhi::TextureHandle targetTexture);

private:
    /// @brief A debugging pipeline, built on first use.
    /// @param id     Where it's kept.
    /// @param entry  The pixel shader.
    /// @param blend  How it's blended.
    /// @param fill   Filled, or edges.
    /// @param tested Tested against the scene's depth, when the pass is.
    /// @param name   Shown in tools.
    /// @return It, or nothing when it couldn't be built (logged once).
    [[nodiscard]] std::optional<PipelineId> debugPipeline(std::optional<PipelineId>& id, const char* entry,
                                                          Rhi::BlendMode blend, Rhi::FillMode fill, bool tested,
                                                          const char* name);
    /// @brief Adds a pass that draws `inputs` with a pipeline.
    /// @param parameters The header's float4; w (the lighting) is filled in.
    /// @param name       The pass's name.
    /// @param debug      Whether it's a debugging tool's pass.
    void addDraw(RenderGraph& graph, SpritePassInputs inputs, PipelineId pipeline, Math::Vec4 parameters,
                 const char* name, bool debug);

    /// @brief A buffer for this call in the frame slot, of at least `needed` bytes, to be written now.
    /// @return The buffer, or nothing when it couldn't be made.
    [[nodiscard]] std::optional<Rhi::BufferHandle> uploadBuffer(std::uint32_t frameSlot, std::uint64_t needed);
    /// @brief Writes the light grid and shadow maps for the lit ones of `sprites` into a buffer.
    /// @return The buffer's heap index, or nothing when nothing lit is in view or it couldn't be made.
    [[nodiscard]] std::optional<std::uint32_t> uploadLighting(std::uint32_t frameSlot, const Math::Mat4& viewProjection,
                                                              std::span<const SpriteQuad> sprites,
                                                              const SpriteLighting& lighting);
    /// @brief Makes the samplers on a device.
    [[nodiscard]] Result<void> makeSamplers(Rhi::IRhiDevice& device);
    /// @brief Destroys the buffers and samplers (a backend switch, or the end).
    void release(Rhi::IRhiDevice& device);
    /// @brief Writes the header and `sprites` into this call's buffer for the frame slot, grown as needed.
    /// @param parameters The header's float4 (brightness; the pick buffer, its pixel and the lighting buffer as bits).
    /// @return The buffer's heap index, or nothing when it couldn't be made.
    [[nodiscard]] std::optional<std::uint32_t> upload(std::uint32_t frameSlot, const Math::Mat4& viewProjection,
                                                      std::span<const SpriteQuad> sprites,
                                                      const Math::Vec4& parameters);

    RenderDevice& m_device;
    PipelineLibrary& m_pipelines;
    Log::Logger& m_log;
    std::optional<PipelineId> m_pipeline;
    AssetId m_shader;                                       ///< For the debugging pipelines.
    Rhi::RhiFormat m_colorFormat = Rhi::RhiFormat::Unknown; ///< Likewise.
    Rhi::RhiFormat m_depthFormat = Rhi::RhiFormat::Unknown; ///< Likewise.
    std::optional<PipelineId> m_viewPipeline;               ///< psDebug, blended.
    std::optional<PipelineId> m_overdrawPipeline;           ///< psDebug, added up.
    std::optional<PipelineId> m_wirePipeline;               ///< psWire, edges.
    bool m_debugFailed = false;                             ///< One of them couldn't be built; not tried again.
    std::optional<PipelineId> m_pickPipeline;               ///< psPick, when made with a pick format.
    std::optional<PipelineId> m_maskPipeline;               ///< psMask, when made with a pick format.
    bool m_depthTested = false;                             ///< Made with a depth format.
    bool m_warnedFull = false;                              ///< c_maxSprites was reported.
    bool m_warnedLights = false;                            ///< c_maxLights2D was reported.
    LightGrid2D m_lightGrid;                                ///< The last view's, reused.
    /// @brief Per frame slot, one buffer per pass added in a frame (reused frame after frame).
    std::array<std::vector<Rhi::BufferHandle>, Rhi::c_maxFramesInFlight> m_buffers{};
    std::array<std::vector<std::uint64_t>, Rhi::c_maxFramesInFlight> m_bufferBytes{}; ///< Their sizes.
    std::array<std::size_t, Rhi::c_maxFramesInFlight> m_used{}; ///< Buffers used this frame, per slot.
    Rhi::SamplerHandle m_linear{};                              ///< SpriteFilter::Linear, clamped.
    Rhi::SamplerHandle m_nearest{};                             ///< SpriteFilter::Nearest, clamped.
    DeviceUser m_deviceUser; ///< Last: stops its callbacks before the members they use go away.
};
} // namespace Meow2::Renderer
