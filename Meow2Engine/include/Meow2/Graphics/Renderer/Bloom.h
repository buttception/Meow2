#pragma once

/// @file
/// @brief Bloom: bright parts of a view glow over what's around them.

#include <Meow2/Core/Log/Logger.h>
#include <Meow2/Graphics/Renderer/PipelineLibrary.h>
#include <Meow2/Graphics/Renderer/RenderDevice.h>
#include <Meow2/Graphics/Renderer/RenderGraph.h>
#include <Meow2/Graphics/Renderer/ToneMapPass.h>
#include <Meow2/Scene/Environment.h>

#include <cstdint>
#include <optional>
#include <vector>

namespace Meow2::Renderer
{
/// @brief How bloom looks. Plain data, in range (bloomSettings() makes it from a scene's).
struct BloomSettings
{
    float intensity = 0.6F; ///< How strong the glow is; ≥ 0.
    float threshold = 1.0F; ///< How bright a colour must be to glow; ≥ 0.
    float spread = 0.7F;    ///< How far it reaches, 0 to 1.
};

/// @brief A scene's bloom, if it's on.
/// @param environment The scene's setting; values a file may have made NaN or negative are put in range.
/// @return The settings, or nothing when bloom is off or has no strength.
[[nodiscard]] std::optional<BloomSettings> bloomSettings(const Scene::Environment& environment);

/// @brief The bloom of one view: halves its HDR picture a few times with a wide filter and puts the halves back
/// together
///        (shaders/Bloom.hlsl has the method), for ToneMapPass to add to the picture.
///
/// One per view: it holds the view's textures (about two thirds of the memory of its HDR colour), made again when the
/// view changes size.
/// @par Thread safety
/// Not thread-safe: the thread that builds the frame.
class Bloom
{
public:
    /// @brief The most times the picture is halved.
    static constexpr std::uint32_t c_maxLevels = 7;

    /// @brief Builds the pipelines.
    /// @param device    The device.
    /// @param pipelines Builds the pipelines.
    /// @param shader    `shaders/Bloom.hlsl`.
    /// @param log       Receives what can't be made; there's no bloom then.
    Bloom(RenderDevice& device, PipelineLibrary& pipelines, AssetId shader, Log::Logger& log);

    /// @brief Releases the textures.
    ~Bloom();

    Bloom(const Bloom&) = delete;            ///< Not copyable: owns GPU objects.
    Bloom& operator=(const Bloom&) = delete; ///< Not copyable: owns GPU objects.

    /// @brief Adds the passes that make the glow of a picture.
    /// @param graph        The frame's graph, after every pass whose pixels should glow.
    /// @param hdr          The picture in the graph, exposure applied.
    /// @param texture      The same texture.
    /// @param width        Its width in pixels.
    /// @param height       Its height.
    /// @param settings     How it looks.
    /// @return What to pass to ToneMapPass::addPass(), or nothing for a picture too small or when it couldn't be made.
    [[nodiscard]] std::optional<BloomInput> addPasses(RenderGraph& graph, GraphResource hdr, Rhi::TextureHandle texture,
                                                      std::uint32_t width, std::uint32_t height,
                                                      const BloomSettings& settings);

private:
    /// @brief One size of the picture. Plain data.
    struct Level
    {
        Rhi::TextureHandle down{}; ///< The picture halved to this size.
        Rhi::TextureHandle up{};   ///< Put back together from the smaller ones; none for the smallest.
        std::uint32_t width = 0;   ///< Pixels.
        std::uint32_t height = 0;  ///< Pixels.
    };

    /// @brief Destroys the textures (a new size, a backend switch, the end).
    void release(Rhi::IRhiDevice& device);
    /// @brief Makes the textures for a picture's size.
    [[nodiscard]] Result<void> ensureLevels(Rhi::IRhiDevice& device, std::uint32_t width, std::uint32_t height);

    RenderDevice& m_device;
    PipelineLibrary& m_pipelines;
    Log::Logger& m_log;
    std::optional<PipelineId> m_bright; ///< csBright.
    std::optional<PipelineId> m_down;   ///< csDown.
    std::optional<PipelineId> m_up;     ///< csUp.
    std::vector<Level> m_levels;        ///< Largest (half the picture) first.
    std::uint32_t m_width = 0;          ///< The picture's width m_levels is for.
    std::uint32_t m_height = 0;         ///< Its height.
    bool m_levelsUsed = false;          ///< A frame has written them: they're shader-read between frames.
    bool m_failed = false;              ///< The textures couldn't be made; reported once.
    DeviceUser m_deviceUser;            ///< Last: stops its callbacks before the members they use go away.
};
} // namespace Meow2::Renderer
