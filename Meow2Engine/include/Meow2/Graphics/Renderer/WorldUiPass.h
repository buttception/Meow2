#pragma once

/// @file
/// @brief WorldUiPass: draws canvases in the world (GameUi::UiPanelPicture), flat or bent, into a view's HDR picture.

#include <Meow2/Core/Log/Logger.h>
#include <Meow2/GameUi/UiWorld.h>
#include <Meow2/Graphics/Renderer/PipelineLibrary.h>
#include <Meow2/Graphics/Renderer/RenderDevice.h>
#include <Meow2/Graphics/Renderer/RenderGraph.h>
#include <Meow2/Math/Transform.h>

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace Meow2::Renderer
{
/// @brief The view panels are drawn in, and the picture they're drawn into. Plain data.
struct WorldUiInputs
{
    std::uint32_t frameSlot = 0;     ///< IRhiDevice::frameSlot().
    Math::Transform camera{};        ///< The camera's place.
    Math::Mat4 projection{};         ///< Its projection, reversed Z, without an upscaler's shift.
    std::uint32_t width = 0;         ///< The picture's width, pixels.
    std::uint32_t height = 0;        ///< Its height.
    GraphResource color{};           ///< The picture, in HDR.
    Rhi::TextureHandle colorTexture; ///< The same texture.
    GraphResource depth{};           ///< The scene's depth, only read; it may be smaller than the picture.
    Rhi::TextureHandle depthTexture; ///< The same texture.
};

/// @brief Draws panels with what's on them (`shaders/WorldUi.hlsl`), one draw each, the furthest first.
///
/// - **Where:** into the HDR picture after the upscaler and the camera's blurs, so text is as sharp as on the screen,
///   and before the bloom and the grading, so a bright panel glows. The exposure doesn't change them, as with sprites.
/// - **Hidden** by the scene's depth, compared in the shader because that depth may be at another size; they write
/// none,
///   so glass and effects in front of a panel are drawn behind it.
/// - **Bends** are facets of at most 4 degrees: every rectangle is cut at the same lines of the page, so what lies
///   on top of each other stays so and no gaps open between neighbours.
/// - **Frames:** call beginFrame() once a frame; each addPass() gets its own buffer for the frame slot.
/// @par Thread safety
/// Not thread-safe; use on the main thread (the pass it adds records on any).
/// @par Lifetime
/// The RenderDevice, the PipelineLibrary and the Logger must outlive it. It survives a backend switch.
class WorldUiPass
{
public:
    /// @brief The most quads one addPass() draws, after cutting; panels that don't fit are dropped (a warning once).
    static constexpr std::size_t c_maxQuads = 1U << 17U;

    /// @brief Makes the sampler; pipelines come with the first pass of each format.
    /// @param device    The device.
    /// @param pipelines Builds the pipelines.
    /// @param shader    `shaders/WorldUi.hlsl`.
    /// @param log       Receives a pipeline or buffer that couldn't be made.
    WorldUiPass(RenderDevice& device, PipelineLibrary& pipelines, AssetId shader, Log::Logger& log);

    /// @brief Releases the buffers and the sampler.
    ~WorldUiPass();

    WorldUiPass(const WorldUiPass&) = delete;            ///< Not copyable: owns GPU objects.
    WorldUiPass& operator=(const WorldUiPass&) = delete; ///< Not copyable: owns GPU objects.

    /// @brief Starts a frame: this frame slot's buffers are free again. Call once a frame, before the first addPass().
    /// @param frameSlot IRhiDevice::frameSlot().
    void beginFrame(std::uint32_t frameSlot);

    /// @brief Adds the pass that draws the panels into a view, if there are any. Copied now.
    /// @param graph  The frame's graph.
    /// @param inputs The view and its picture.
    /// @param panels The panels.
    void addPass(RenderGraph& graph, const WorldUiInputs& inputs, std::span<const GameUi::UiPanelPicture> panels);

private:
    /// @brief The pipeline for a target format, built the first time; nothing when it can't be.
    /// @param channel 0 for all colours at once, or 1, 2, 3 for red, green (with the opacity), blue alone.
    [[nodiscard]] std::optional<PipelineId> pipelineFor(Rhi::RhiFormat format, std::uint32_t channel);

    /// @brief Makes the sampler on a device.
    [[nodiscard]] Result<void> makeSampler(Rhi::IRhiDevice& device);

    /// @brief Destroys the buffers and the sampler (a backend switch, or the end).
    void release(Rhi::IRhiDevice& device);

    /// @brief Copies bytes into this call's buffer for the frame slot, grown as needed.
    /// @return The buffer's heap index, or nothing when it couldn't be made.
    [[nodiscard]] std::optional<std::uint32_t> upload(std::uint32_t frameSlot, std::span<const std::byte> data);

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
    bool m_warned = false;                            ///< c_maxQuads or a buffer that wasn't made was reported.
    std::array<std::vector<Rhi::BufferHandle>, Rhi::c_maxFramesInFlight> m_buffers{}; ///< Per slot, one per pass.
    std::array<std::vector<std::uint64_t>, Rhi::c_maxFramesInFlight> m_bufferBytes{}; ///< Their sizes.
    std::array<std::size_t, Rhi::c_maxFramesInFlight> m_used{};                       ///< Used this frame, per slot.
    Rhi::SamplerHandle m_sampler{};                                                   ///< Linear, clamped.
    DeviceUser m_deviceUser; ///< Last: stops its callbacks before the members they use go away.
};
} // namespace Meow2::Renderer
