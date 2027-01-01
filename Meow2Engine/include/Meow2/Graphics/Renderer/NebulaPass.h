/// @file
/// @brief NebulaPass: draws nebulas, clouds with depth that the camera may fly through.
/// @see docs/wiki/Nebulas.md

#pragma once

#include <Meow2/Assets/AssetManager.h>
#include <Meow2/Core/Log/Logger.h>
#include <Meow2/Effects/NebulaField.h>
#include <Meow2/Graphics/Renderer/LightGrid.h>
#include <Meow2/Graphics/Renderer/PipelineLibrary.h>
#include <Meow2/Graphics/Renderer/RenderDevice.h>
#include <Meow2/Graphics/Renderer/RenderGraph.h>
#include <Meow2/Graphics/Renderer/Suns.h>

#include <array>
#include <cstdint>
#include <map>
#include <optional>
#include <span>
#include <vector>

namespace Meow2::Renderer
{
/// @brief The view nebulas are drawn in, from GpuScene. Plain data; the spans are only read during the call.
struct NebulaPassInputs
{
    std::uint32_t view = 0;                  ///< Which: each view keeps its own average over the frames.
    std::uint32_t frameSlot = 0;             ///< IRhiDevice::frameSlot().
    std::uint32_t frameConstants = 0;        ///< What PushConstants::frameBuffer is for the view.
    Math::Mat4 viewMatrix{};                 ///< World to view space.
    Math::Mat4 projection{};                 ///< Without an upscaler's shift; reversed Z.
    Math::Vec3 camera{};                     ///< Where the camera is.
    std::optional<Math::Mat4> previous;      ///< The last frame's: relative to its camera to clip space.
    Math::Vec3 previousCamera{};             ///< And where that was.
    std::span<const LightDesc> lights;       ///< The lamps, and the suns that are lamps (LightDesc::everywhere).
    SunLight sun{};                          ///< The main sun.
    GraphResource color{};                   ///< Drawn over, in HDR.
    Rhi::TextureHandle colorTexture;         ///< The same texture.
    GraphResource depth{};                   ///< The scene's depth, only read.
    Rhi::TextureHandle depthTexture;         ///< The same texture.
    std::uint32_t samples = 1;               ///< Samples per pixel of `color`; `depth` is always one per pixel.
    GraphResource sampleDepth{};             ///< With several: the depth of each sample.
    Rhi::TextureHandle sampleDepthTexture{}; ///< The same texture.
};

/// @brief Draws nebulas over the opaque scene.
///
/// The clouds are walked through for a picture of at most about 540 lines, whatever the window's size, so their cost
/// depends little on the resolution and not on whether the camera is inside. Up to 8 a view: the nearest ones.
///
/// Give it to GpuScene::setNebulas(), and the frame's nebulas to setVolumes().
/// @par Thread safety
/// Not thread-safe: use it from the thread that builds the render graph.
class NebulaPass
{
public:
    /// @brief Builds the pipelines. Textures are made when a nebula first comes into view.
    /// @param device      Must outlive this.
    /// @param pipelines   Must outlive this.
    /// @param shader      `shaders/Nebula.hlsl`.
    /// @param colorFormat The format of the pictures drawn into.
    /// @param log         Receives what couldn't be made. Must outlive this.
    NebulaPass(RenderDevice& device, PipelineLibrary& pipelines, AssetId shader, Rhi::RhiFormat colorFormat,
               Log::Logger& log);

    /// @brief Releases the textures.
    ~NebulaPass();

    NebulaPass(const NebulaPass&) = delete;            ///< Not copyable: owns GPU objects.
    NebulaPass& operator=(const NebulaPass&) = delete; ///< Not copyable: owns GPU objects.

    /// @brief What to draw from now on.
    /// @param volumes The nebulas, each with a key of its own. Copied.
    /// @param noise   What they're made of; may be null without nebulas. Copied when first seen.
    void setVolumes(std::span<const Effects::NebulaVolume> volumes, const Effects::NebulaNoise* noise);

    /// @brief Adds the passes for a view, after everything opaque and the sky.
    /// @param graph  The frame's graph.
    /// @param inputs The view.
    /// @return Heap index of the depths the clouds lie at, for NebulaSeen.hlsli; 0 if none are in view. Whoever reads
    ///         it adds depths() to its pass.
    std::uint32_t addPasses(RenderGraph& graph, const NebulaPassInputs& inputs);

    /// @brief The texture addPasses() returned the index of, in this frame's graph.
    /// @param view NebulaPassInputs::view.
    /// @return It; std::nullopt if the view has no nebulas.
    [[nodiscard]] std::optional<GraphResource> depths(std::uint32_t view) const;

    /// @brief Heap index of the same texture.
    /// @param view NebulaPassInputs::view.
    /// @return It; 0 if the view has no nebulas.
    [[nodiscard]] std::uint32_t depthsIndex(std::uint32_t view) const;

    /// @brief Takes over the states the frame left the textures in. Call when the graph is complete.
    /// @param graph The frame's graph.
    void endFrame(const RenderGraph& graph);

private:
    /// @brief A texture whose state carries over from frame to frame. Plain data.
    struct Tracked
    {
        Rhi::TextureHandle texture{};                             ///< The texture.
        Rhi::ResourceState state = Rhi::ResourceState::Undefined; ///< As the last frame left it.
        std::optional<GraphResource> resource{};                  ///< In this frame's graph.
    };
    /// @brief One view's textures.
    struct View
    {
        std::uint32_t width = 0;        ///< Of the coarse picture.
        std::uint32_t height = 0;       ///< Ditto.
        Tracked raw;                    ///< This frame's light and what's let through.
        Tracked depths;                 ///< Where the cloud lies.
        std::array<Tracked, 2> average; ///< This frame's average and the last's.
        Tracked light;                  ///< How far the suns' light reaches inside.
        std::array<Rhi::BufferHandle, Rhi::c_maxFramesInFlight> constants{}; ///< NebulaConstants and what follows.
        std::array<std::uint64_t, 8> parts{}; ///< Whose part of `light` each is; 0: free.
        std::uint32_t current = 0;            ///< Which `average` this frame fills.
        std::uint32_t frameNumber = 0;        ///< Frames drawn.
        bool history = false;                 ///< The other `average` is the last frame's.
        bool drawn = false;                   ///< This frame.
    };

    void release(Rhi::IRhiDevice& device);
    static void destroy(Rhi::IRhiDevice& device, View& view);
    [[nodiscard]] bool ensure(View& view, std::uint32_t width, std::uint32_t height);
    [[nodiscard]] bool ensureNoise(RenderGraph& graph);
    [[nodiscard]] bool failed(const Error& error);

    RenderDevice& m_device;
    PipelineLibrary& m_pipelines;
    Log::Logger& m_log;
    std::optional<PipelineId> m_light;
    std::optional<PipelineId> m_march;
    std::optional<PipelineId> m_average;
    std::optional<PipelineId> m_applyPerSample; ///< Into a multi-sampled picture.
    std::optional<PipelineId> m_apply;
    std::vector<Effects::NebulaVolume> m_volumes;
    std::vector<std::byte> m_noiseTexels; ///< Kept for a backend switch.
    Rhi::TextureHandle m_noise;
    Rhi::BufferHandle m_noiseUpload; ///< Until the frame that copies it is recorded.
    Rhi::SamplerHandle m_sampler;    ///< Linear, clamped.
    std::map<std::uint32_t, View> m_views;
    bool m_warned = false;   ///< Something couldn't be made; logged once.
    DeviceUser m_deviceUser; ///< Last: stops its callbacks before the members they use go away.
};
} // namespace Meow2::Renderer
