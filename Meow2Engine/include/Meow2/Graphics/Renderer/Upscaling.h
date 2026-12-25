/// @file
/// @brief Temporal anti-aliasing and upscaling: the scene drawn smaller and shifted a little each frame, then rebuilt
/// at
///        full size from several frames, by the engine's own filter or by AMD's FSR.

#pragma once

#include <Meow2/Core/Id/Uuid.h>
#include <Meow2/Core/Log/Logger.h>
#include <Meow2/Core/Result.h>
#include <Meow2/Graphics/Renderer/PipelineLibrary.h>
#include <Meow2/Graphics/Renderer/RenderDevice.h>
#include <Meow2/Graphics/Renderer/RenderGraph.h>
#include <Meow2/Graphics/Rhi/IRhiUpscaler.h>
#include <Meow2/Math/Types.h>

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace Meow2::Renderer
{
/// @brief What puts the frames together.
enum class UpscalingMethod : std::uint8_t
{
    Off, ///< Nothing: each frame stands alone, with jagged edges, at the render scale.
    Taa, ///< The engine's own temporal anti-aliasing; runs on every GPU.
    Fsr  ///< AMD FSR; Taa where it isn't installed or can't run.
};

/// @brief How large the scene is drawn before it's rebuilt at full size.
enum class UpscalingQuality : std::uint8_t
{
    Native,          ///< Full size: only anti-aliasing.
    Quality,         ///< 1 / 1.5 of the width and height, 44 % of the pixels.
    Balanced,        ///< 1 / 1.7, 35 %.
    Performance,     ///< 1 / 2, 25 %.
    UltraPerformance ///< 1 / 3, 11 %.
};

/// @brief A viewport's upscaling. Plain data.
struct UpscalingSettings
{
    UpscalingMethod method = UpscalingMethod::Off;       ///< What does it.
    UpscalingQuality quality = UpscalingQuality::Native; ///< How large the scene is drawn.
    float sharpness = 0.0F;                              ///< FSR's sharpening afterwards, 0 (none) to 1.

    /// @brief Whether two settings are the same.
    /// @return True if every field is.
    [[nodiscard]] bool operator==(const UpscalingSettings&) const = default;
};

/// @brief A method's name in settings and commands.
/// @param method The method.
/// @return `off`, `taa` or `fsr`.
[[nodiscard]] std::string_view upscalingMethodName(UpscalingMethod method);

/// @brief Reads upscalingMethodName() back.
/// @param name The name.
/// @return The method, or nothing for an unknown name.
[[nodiscard]] std::optional<UpscalingMethod> parseUpscalingMethod(std::string_view name);

/// @brief A quality's name in settings and commands.
/// @param quality The quality.
/// @return `native`, `quality`, `balanced`, `performance` or `ultraPerformance`.
[[nodiscard]] std::string_view upscalingQualityName(UpscalingQuality quality);

/// @brief Reads upscalingQualityName() back.
/// @param name The name.
/// @return The quality, or nothing for an unknown name.
[[nodiscard]] std::optional<UpscalingQuality> parseUpscalingQuality(std::string_view name);

/// @brief How many times wider the output is than the scene.
/// @param quality The quality.
/// @return 1 to 3.
[[nodiscard]] float upscalingRatio(UpscalingQuality quality);

/// @brief The size to draw the scene at.
/// @param width   Output width in pixels.
/// @param height  Output height in pixels.
/// @param quality The quality.
/// @return Width and height in pixels, at least 1.
[[nodiscard]] std::pair<std::uint32_t, std::uint32_t> upscalingRenderSize(std::uint32_t width, std::uint32_t height,
                                                                          UpscalingQuality quality);

/// @brief After how many frames the shifts repeat: more for a smaller scene, so each output pixel still gets about
///        eight samples.
/// @param quality The quality.
/// @return The count.
[[nodiscard]] std::uint32_t jitterPhases(UpscalingQuality quality);

/// @brief How far to shift a frame: the Halton sequence, which covers the pixel evenly however many frames are taken.
/// @param frame  The frame's number; repeats after `phases`.
/// @param phases jitterPhases().
/// @return The shift in render pixels, -0.5 to 0.5, Y down.
[[nodiscard]] Math::Vec2 jitterOffset(std::uint32_t frame, std::uint32_t phases);

/// @brief A shift in clip space, for Shader::FrameConstants::jitter.
/// @param jitter jitterOffset().
/// @param width  The scene's width in pixels.
/// @param height Its height.
/// @return The shift: -1..1 across the picture, Y up.
[[nodiscard]] Math::Vec2 jitterClip(const Math::Vec2& jitter, std::uint32_t width, std::uint32_t height);

/// @brief What to add to the mip level textures are read at. A smaller scene would pick blurrier ones, though the
///        rebuilt picture has room for the detail.
/// @param settings The settings.
/// @return 0 when off, else negative: sharper.
[[nodiscard]] float upscalingMipBias(const UpscalingSettings& settings);

/// @brief A frame to rebuild. Plain data.
struct UpscaleFrame
{
    GraphResource color;              ///< The scene, linear HDR with the exposure applied.
    Rhi::TextureHandle colorTexture;  ///< The same.
    GraphResource depth;              ///< Its depth.
    Rhi::TextureHandle depthTexture;  ///< The same.
    GraphResource motion;             ///< The G-buffer's motion vectors.
    Rhi::TextureHandle motionTexture; ///< The same.
    std::uint32_t renderWidth = 0;    ///< The scene's size in pixels.
    std::uint32_t renderHeight = 0;   ///< Ditto.
    std::uint32_t outputWidth = 0;    ///< The size to rebuild.
    std::uint32_t outputHeight = 0;   ///< Ditto.
    Math::Vec2 jitter{};              ///< jitterOffset() it was drawn with.
    Math::Mat4 reprojection{};        ///< This frame's clip space → last frame's (GpuScene::clipToPrevious()).
    float seconds = 1.0F / 60.0F;     ///< Since the last frame.
    float nearPlane = 0.1F;           ///< The camera's.
    float verticalFov = 1.0F;         ///< The camera's, in radians.
};

/// @brief The rebuilt picture. Plain data.
struct UpscaledPicture
{
    GraphResource resource;     ///< In the frame's graph.
    Rhi::TextureHandle texture; ///< RGBA16F at the output size; can be drawn to.
};

/// @brief Rebuilds one view's picture at full size, frame after frame (`shaders/TemporalAA.hlsl`, or FSR through
///        Rhi::IRhiUpscaler).
///
/// One per view: it keeps that view's earlier frames. The view must be drawn with the frame's shift (jitterOffset())
/// and with motion vectors, so deferred. See-through surfaces and sprites have no motion vectors of their own: they can
/// leave a faint trail when they move fast.
/// @par Thread safety
/// Not thread-safe: the thread that builds the frame.
class Upscaler
{
public:
    /// @brief Builds the pipelines.
    /// @param device    The device.
    /// @param pipelines Builds the pipelines.
    /// @param shader    `shaders/TemporalAA.hlsl`.
    /// @param log       Receives what can't be made.
    /// @param name      The view's name, for messages and debugging tools.
    Upscaler(RenderDevice& device, PipelineLibrary& pipelines, AssetId shader, Log::Logger& log, std::string name);

    /// @brief Releases the textures.
    ~Upscaler();

    Upscaler(const Upscaler&) = delete;            ///< Not copyable: owns GPU objects.
    Upscaler& operator=(const Upscaler&) = delete; ///< Not copyable: owns GPU objects.

    /// @brief Adds the passes that rebuild a frame.
    /// @param graph     The frame's graph, after the scene's passes.
    /// @param frameSlot IRhiDevice::frameSlot().
    /// @param settings  How. A change, of these or of a size, starts over without earlier frames.
    /// @param frame     The frame.
    /// @return The picture, or nothing when it's off or a texture couldn't be made: show the scene as it is then.
    [[nodiscard]] std::optional<UpscaledPicture> addPasses(RenderGraph& graph, std::uint32_t frameSlot,
                                                           const UpscalingSettings& settings,
                                                           const UpscaleFrame& frame);

    /// @brief Takes over the textures' states, after RenderGraph::compile(). A frame without addPasses() makes the next
    ///        one start over.
    /// @param graph The frame's graph.
    void endFrame(const RenderGraph& graph);

    /// @brief What rebuilt the last frame.
    /// @return `TAA`, or FSR with its version, e.g. `FSR 3.1.6`; empty before the first.
    [[nodiscard]] const std::string& running() const
    {
        return m_running;
    }

private:
    /// @brief A texture, and its state between frames. Plain data.
    struct Image
    {
        Rhi::TextureHandle texture;                               ///< The texture.
        Rhi::ResourceState state = Rhi::ResourceState::Undefined; ///< After the last frame.
        std::optional<GraphResource> resource;                    ///< In the frame being built.
    };

    /// @brief Destroys everything on a device (new sizes, a backend switch, the end).
    void release(Rhi::IRhiDevice& device);
    /// @brief Makes the textures, buffers and sampler for a frame's sizes.
    [[nodiscard]] Result<void> ensureTextures(Rhi::IRhiDevice& device, const UpscaleFrame& frame);
    /// @brief FSR for this frame, made when it's first needed.
    /// @return It, or null to use our own filter.
    [[nodiscard]] Rhi::IRhiUpscaler* ensureFsr(Rhi::IRhiDevice& device);
    /// @brief Puts an image into the frame's graph.
    [[nodiscard]] static GraphResource import(RenderGraph& graph, Image& image, std::string name);

    RenderDevice& m_device;
    PipelineLibrary& m_pipelines;
    Log::Logger& m_log;
    std::string m_name;
    std::optional<PipelineId> m_motionPipeline;  ///< csMotion.
    std::optional<PipelineId> m_resolvePipeline; ///< csResolve.
    Image m_motion;                              ///< Motion vectors with the sky's, at the scene's size.
    Image m_output;                              ///< The picture, at the output's size.
    std::array<Image, 2> m_history;              ///< Our filter's: last frame's and this one's, taking turns.
    std::uint32_t m_current = 0;                 ///< Which m_history this frame writes.
    std::array<Rhi::BufferHandle, Rhi::c_maxFramesInFlight> m_constants{}; ///< TemporalConstants per frame slot.
    Rhi::SamplerHandle m_sampler;                                          ///< Linear, clamped.
    std::unique_ptr<Rhi::IRhiUpscaler> m_fsr;                              ///< With the current sizes.
    UpscalingSettings m_settings{};                                        ///< The last frame's.
    std::uint32_t m_renderWidth = 0;                                       ///< The textures' sizes.
    std::uint32_t m_renderHeight = 0;
    std::uint32_t m_outputWidth = 0;
    std::uint32_t m_outputHeight = 0;
    std::uint32_t m_waitForFsr = 0; ///< Frames until FSR is made again, after a new size.
    bool m_startOver = true;        ///< The next frame has no earlier ones.
    bool m_fsrFailed = false;       ///< FSR can't be made on this device; reported once.
    bool m_texturesFailed = false;  ///< The textures can't be made at this size; reported once.
    std::string m_running;          ///< running().
    DeviceUser m_deviceUser;        ///< Last: stops its callbacks before the members they use go away.
};
} // namespace Meow2::Renderer
