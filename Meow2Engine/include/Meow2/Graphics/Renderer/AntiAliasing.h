/// @file
/// @brief Smooth edges within one frame: how a view's are smoothed, and FXAA, the pass that smooths a finished picture.

#pragma once

#include <Meow2/Core/Id/Uuid.h>
#include <Meow2/Core/Log/Logger.h>
#include <Meow2/Graphics/Renderer/PipelineLibrary.h>
#include <Meow2/Graphics/Renderer/RenderDevice.h>
#include <Meow2/Graphics/Renderer/RenderGraph.h>

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace Meow2::Renderer
{
/// @brief How a view's edges are smoothed. Unlike UpscalingMethod::Taa and Fsr, each frame stands alone, so nothing
///        trails behind what moves.
enum class AntiAliasing : std::uint8_t
{
    Off,   ///< Not at all.
    Fxaa,  ///< Edges are found in the finished picture and softened: cheap, 2D too, but thin lines stay broken.
    Msaa2, ///< 2 samples per pixel (GpuScene::setSamples()).
    Msaa4, ///< 4 samples per pixel: thin lines stay whole.
    Msaa8  ///< 8 samples per pixel.
};

/// @brief A setting's name in settings files and commands.
/// @param antiAliasing The setting.
/// @return `off`, `fxaa`, `msaa2`, `msaa4` or `msaa8`.
[[nodiscard]] std::string_view antiAliasingName(AntiAliasing antiAliasing);

/// @brief Reads antiAliasingName() back.
/// @param name The name.
/// @return The setting, or nothing for an unknown name.
[[nodiscard]] std::optional<AntiAliasing> parseAntiAliasing(std::string_view name);

/// @brief How many samples per pixel a setting draws with.
/// @param antiAliasing The setting.
/// @return 1, 2, 4 or 8.
[[nodiscard]] std::uint32_t antiAliasingSamples(AntiAliasing antiAliasing);

/// @brief FXAA for one view: finds edges by brightness in its HDR picture, follows each to its ends and blends every
///        pixel along it with the one across by how far the edge has moved there (shaders/Fxaa.hlsl).
///
/// One per view: it holds a texture of the view's size.
/// @par Thread safety
/// Not thread-safe: the thread that builds the frame.
class Fxaa
{
public:
    /// @brief Builds the pipeline.
    /// @param device    The device. Must outlive this.
    /// @param pipelines Builds the pipeline. Must outlive this.
    /// @param shader    `shaders/Fxaa.hlsl`.
    /// @param log       Receives what can't be made; pictures then stay as they are. Must outlive this.
    Fxaa(RenderDevice& device, PipelineLibrary& pipelines, AssetId shader, Log::Logger& log);

    /// @brief Releases the texture.
    ~Fxaa();

    Fxaa(const Fxaa&) = delete;            ///< Not copyable: owns GPU objects.
    Fxaa& operator=(const Fxaa&) = delete; ///< Not copyable: owns GPU objects.

    /// @brief The smoothed picture. Plain data.
    struct Picture
    {
        GraphResource resource;     ///< In the frame's graph.
        Rhi::TextureHandle texture; ///< RGBA16F, the input's size; can be drawn to.
    };

    /// @brief Adds the pass.
    /// @param graph   The frame's graph, after everything whose edges should be smoothed.
    /// @param picture The picture, linear HDR with the exposure applied.
    /// @param texture The same texture.
    /// @param width   Its width in pixels.
    /// @param height  Its height.
    /// @return What to go on with, or nothing if it couldn't be made.
    [[nodiscard]] std::optional<Picture> addPass(RenderGraph& graph, GraphResource picture, Rhi::TextureHandle texture,
                                                 std::uint32_t width, std::uint32_t height);

private:
    /// @brief Destroys the texture (a new size, a backend switch, the end).
    void release(Rhi::IRhiDevice& device);

    RenderDevice& m_device;
    PipelineLibrary& m_pipelines;
    Log::Logger& m_log;
    std::optional<PipelineId> m_pipeline; ///< csFxaa.
    Rhi::TextureHandle m_output;
    std::uint32_t m_width = 0;
    std::uint32_t m_height = 0;
    bool m_failed = false;   ///< The texture couldn't be made at this size; reported once.
    DeviceUser m_deviceUser; ///< Last: stops its callbacks before the members they use go away.
};
} // namespace Meow2::Renderer
