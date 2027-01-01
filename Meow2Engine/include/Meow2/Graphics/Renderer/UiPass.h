#pragma once

/// @file
/// @brief UiPass: draws the game UI's quads (GameUi::UiQuad) over the finished image, after the tone map.

#include <Meow2/Core/Log/Logger.h>
#include <Meow2/GameUi/UiDraw.h>
#include <Meow2/Graphics/Renderer/PipelineLibrary.h>
#include <Meow2/Graphics/Renderer/RenderDevice.h>
#include <Meow2/Graphics/Renderer/RenderGraph.h>

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace Meow2::Renderer
{
/// @brief Draws UI quads in one instanced draw of six vertices each, read from an upload buffer (`shaders/Ui.hlsl`):
///        solid rectangles, textured images and distance-field text with outlines, each clipped to its rectangle.
///
/// - **Where:** onto the final image (a swapchain or a texture) after the tone map, so UI colours are shown as given,
///   untouched by exposure or the tone curve; alpha-blended over the scene in the order given; no depth.
/// - **Frames:** call beginFrame() once a frame; each addPass() gets its own buffer for the frame slot, so several
///   viewports can each draw their UI.
/// - **Formats:** a pipeline per target format, made on first use.
/// @par Thread safety
/// Not thread-safe; use on the main thread (the pass it adds records on any).
/// @par Lifetime
/// The RenderDevice, the PipelineLibrary and the Logger must outlive it. It survives a backend switch: its buffers are
/// made again on demand and its sampler restored.
class UiPass
{
public:
    /// @brief The most quads one addPass() draws; more are dropped (with a warning once).
    static constexpr std::uint32_t c_maxQuads = 1U << 18U;

    /// @brief Makes the sampler; pipelines come with the first pass of each format.
    /// @param device    The device.
    /// @param pipelines Builds the pipelines.
    /// @param shader    `shaders/Ui.hlsl`.
    /// @param log       Receives a pipeline or buffer that couldn't be made.
    UiPass(RenderDevice& device, PipelineLibrary& pipelines, AssetId shader, Log::Logger& log);

    /// @brief Releases the buffers and the sampler.
    ~UiPass();

    UiPass(const UiPass&) = delete;            ///< Not copyable: owns GPU objects.
    UiPass& operator=(const UiPass&) = delete; ///< Not copyable: owns GPU objects.

    /// @brief Starts a frame: this frame slot's buffers are free again. Call once a frame, before the first addPass().
    /// @param frameSlot IRhiDevice::frameSlot().
    void beginFrame(std::uint32_t frameSlot);

    /// @brief Adds the pass that draws `quads` onto the swapchain's acquired image, if there are any. Copied now.
    /// @param graph     The frame's graph, after the pass that writes the image (the tone map).
    /// @param frameSlot IRhiDevice::frameSlot().
    /// @param quads     What to draw, in order, in the swapchain's pixels.
    /// @param swapchain The acquired swapchain.
    void addPass(RenderGraph& graph, std::uint32_t frameSlot, std::span<const GameUi::UiQuad> quads,
                 Rhi::IRhiSwapchain& swapchain);

    /// @brief Adds the pass that draws `quads` onto a texture (headless rendering, the editor's offscreen viewports).
    /// @param graph         The frame's graph, after the pass that writes the texture.
    /// @param frameSlot     IRhiDevice::frameSlot().
    /// @param quads         What to draw, in order, in the texture's pixels.
    /// @param target        The texture in the graph.
    /// @param targetTexture The same texture.
    void addPass(RenderGraph& graph, std::uint32_t frameSlot, std::span<const GameUi::UiQuad> quads,
                 GraphResource target, Rhi::TextureHandle targetTexture);

private:
    /// @brief The pipeline for a target format, built the first time; nothing when it can't be.
    /// @param channel 0 for all colours at once, or 1, 2, 3 for red, green (with the opacity), blue alone.
    [[nodiscard]] std::optional<PipelineId> pipelineFor(Rhi::RhiFormat format, std::uint32_t channel);

    /// @brief Makes the sampler on a device.
    [[nodiscard]] Result<void> makeSampler(Rhi::IRhiDevice& device);

    /// @brief Destroys the buffers and the sampler (a backend switch, or the end).
    void release(Rhi::IRhiDevice& device);

    /// @brief One draw: neighbouring quads with the same effects, all colours or one. Plain data.
    struct Draw
    {
        PipelineId pipeline{};        ///< Which channels it changes.
        Shader::PushConstants push{}; ///< Its buffer, first quad and effect.
        std::uint32_t vertices = 0;   ///< Six for each quad.
    };

    /// @brief Writes the header, `quads` and their effects into this call's buffer for the frame slot, grown as needed.
    /// @return The draws, in order; empty when the buffer or the pipeline couldn't be made.
    [[nodiscard]] std::vector<Draw> upload(std::uint32_t frameSlot, std::span<const GameUi::UiQuad> quads,
                                           std::uint32_t width, std::uint32_t height, Rhi::RhiFormat format);

    /// @brief Records the draws inside a rendering pass that has begun.
    void record(Rhi::IRhiCommandList& list, std::span<const Draw> draws);

    /// @brief Clips the count to c_maxQuads (warning once).
    [[nodiscard]] std::span<const GameUi::UiQuad> limited(std::span<const GameUi::UiQuad> quads);

    RenderDevice& m_device;
    PipelineLibrary& m_pipelines;
    Log::Logger& m_log;
    AssetId m_shader;
    /// @brief The pipelines tried for one target format. Plain data.
    struct FormatPipelines
    {
        Rhi::RhiFormat format = Rhi::RhiFormat::Unknown;                     ///< The target's.
        std::array<std::optional<std::optional<PipelineId>>, 4> byChannel{}; ///< Unset: not tried; empty: not built.
    };
    std::vector<FormatPipelines> m_pipelinesByFormat; ///< Tried formats.
    bool m_warnedFull = false;                        ///< c_maxQuads was reported.
    /// @brief Per frame slot, one buffer per pass added in a frame (reused frame after frame).
    std::array<std::vector<Rhi::BufferHandle>, Rhi::c_maxFramesInFlight> m_buffers{};
    std::array<std::vector<std::uint64_t>, Rhi::c_maxFramesInFlight> m_bufferBytes{}; ///< Their sizes.
    std::array<std::size_t, Rhi::c_maxFramesInFlight> m_used{}; ///< Buffers used this frame, per slot.
    Rhi::SamplerHandle m_sampler{};                             ///< Linear, clamped.
    DeviceUser m_deviceUser; ///< Last: stops its callbacks before the members they use go away.
};
} // namespace Meow2::Renderer
