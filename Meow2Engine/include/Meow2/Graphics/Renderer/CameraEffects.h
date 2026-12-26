#pragma once

/// @file
/// @brief Colour grading and what a real camera adds to a picture: depth of field, motion blur, vignette, film grain
///        and colour fringing.

#include <Meow2/Assets/AssetManager.h>
#include <Meow2/Core/Log/Logger.h>
#include <Meow2/Graphics/Renderer/PipelineLibrary.h>
#include <Meow2/Graphics/Renderer/RenderDevice.h>
#include <Meow2/Graphics/Renderer/RenderGraph.h>
#include <Meow2/Graphics/Renderer/ToneMapPass.h>
#include <Meow2/Graphics/Rhi/IRhiDevice.h>
#include <Meow2/Math/Color.h>
#include <Meow2/Math/Types.h>
#include <Meow2/Scene/Environment.h>

#include <array>
#include <cstdint>
#include <optional>
#include <vector>

namespace Meow2::Renderer
{
/// @brief How a picture's colours are changed. The defaults change nothing. Plain data.
struct GradingSettings
{
    float contrast = 1.0F;                          ///< Around middle grey, 0 to 3.
    float saturation = 1.0F;                        ///< 0 (grey) to 3.
    float temperature = 0.0F;                       ///< -1 (cold) to 1 (warm).
    float tint = 0.0F;                              ///< -1 (green) to 1 (magenta).
    Math::Color shadows{1.0F, 1.0F, 1.0F, 1.0F};    ///< Multiplies dark colours, linear; 0 to 4.
    Math::Color midtones{1.0F, 1.0F, 1.0F, 1.0F};   ///< Multiplies those in the middle.
    Math::Color highlights{1.0F, 1.0F, 1.0F, 1.0F}; ///< Multiplies bright ones.
};

/// @brief What a lens and film add. The defaults add nothing. Plain data.
struct LensSettings
{
    float vignette = 0.0F; ///< Darker corners, 0 to 1 (black).
    float grain = 0.0F;    ///< Film grain, 0 to 1.
    float fringing = 0.0F; ///< Colours drifting apart towards the corners, 0 to 1.
};

/// @brief Depth of field. Plain data.
struct FocusSettings
{
    float distance = 10.0F; ///< Metres from the camera to what's sharp; above 0.
    float range = 2.0F;     ///< The depth of the zone around it that's sharp too, in metres; 0 and up.
    float blur = 1.0F;      ///< The blur's radius infinitely far away, in percent of the picture's height; 0 to 5.
};

/// @brief What to do to a picture. Without any, it stays as it is. Plain data.
struct CameraEffectsSettings
{
    std::optional<GradingSettings> grading{}; ///< Colour grading.
    std::optional<LensSettings> lens{};       ///< Vignette, grain and fringing.
    std::optional<FocusSettings> focus{};     ///< Depth of field.
    std::optional<float> motionBlur{};        ///< Motion blur: how long the shutter is open, in 1/48 s; above 0, to 2.
};

/// @brief A scene's grading and camera effects.
/// @param environment The scene setting; values that make no sense are brought into range.
/// @return Only what changes something. A 2D scene has no depth of field or motion blur: its sprites have no depth.
[[nodiscard]] CameraEffectsSettings cameraEffectsSettings(const Scene::Environment& environment);

/// @brief The view a picture shows, for the effects that need more than its colours. Plain data.
struct CameraEffectsView
{
    GraphResource depth{};                 ///< The scene's depth; any size.
    Rhi::TextureHandle depthTexture{};     ///< The same.
    std::optional<GraphResource> motion{}; ///< Its motion vectors (GpuScene::motionResource()); without, only the
                                           ///< camera's own movement blurs.
    Rhi::TextureHandle motionTexture{};    ///< The same.
    Math::Mat4 reprojection{};             ///< This frame's clip space → last frame's (GpuScene::clipToPrevious()).
    float nearPlane = 0.1F;                ///< The camera's.
    float seconds = 1.0F / 60.0F;          ///< Since the last frame.
    bool perspective = true;               ///< An orthographic camera has no depth of field.
};

/// @brief A picture in the graph. Plain data.
struct CameraPicture
{
    GraphResource resource{};     ///< In the frame's graph.
    Rhi::TextureHandle texture{}; ///< The same: RGBA16F, linear HDR with the exposure applied; can be drawn to.
    std::uint32_t width = 0;      ///< Pixels.
    std::uint32_t height = 0;     ///< Pixels.
};

/// @brief Does one view's camera effects in compute (`shaders/CameraEffects.hlsl`).
///
/// Two steps, so bloom can go between them: addCamera() for depth of field and motion blur, whose blurred lights should
/// glow, then addLook() for the glow, the lens and the grading. Each effect's passes and textures exist only while it's
/// on.
/// @par Thread safety
/// Not thread-safe: the thread that builds the frame.
class CameraEffects
{
public:
    /// @brief Builds the pipelines.
    /// @param device    The device.
    /// @param pipelines Builds the pipelines.
    /// @param shader    `shaders/CameraEffects.hlsl`.
    /// @param log       Receives what can't be made; the picture stays as it is then.
    CameraEffects(RenderDevice& device, PipelineLibrary& pipelines, AssetId shader, Log::Logger& log);

    /// @brief Releases the textures.
    ~CameraEffects();

    CameraEffects(const CameraEffects&) = delete;            ///< Not copyable: owns GPU objects.
    CameraEffects& operator=(const CameraEffects&) = delete; ///< Not copyable: owns GPU objects.

    /// @brief Adds depth of field and motion blur, where they're on.
    /// @param graph     The frame's graph, after the scene's passes.
    /// @param frameSlot IRhiDevice::frameSlot().
    /// @param picture   The picture.
    /// @param settings  What to do.
    /// @param view      The view it shows.
    /// @return The new picture, or `picture` when there's nothing to do.
    [[nodiscard]] CameraPicture addCamera(RenderGraph& graph, std::uint32_t frameSlot, const CameraPicture& picture,
                                          const CameraEffectsSettings& settings, const CameraEffectsView& view);

    /// @brief Adds the lens and the grading, where they're on.
    /// @param graph     The frame's graph, after addCamera() and the glow's passes.
    /// @param frameSlot IRhiDevice::frameSlot().
    /// @param picture   The picture.
    /// @param settings  What to do.
    /// @param[in,out] bloom The picture's glow. It's added before the grading, so it's empty afterwards and the tone
    ///                  map doesn't add it again; left alone when there's nothing to do.
    /// @return The new picture, or `picture` when there's nothing to do.
    [[nodiscard]] CameraPicture addLook(RenderGraph& graph, std::uint32_t frameSlot, const CameraPicture& picture,
                                        const CameraEffectsSettings& settings, std::optional<BloomInput>& bloom);

    /// @brief Takes over the textures' states and releases those the frame didn't use, after RenderGraph::compile().
    /// @param graph The frame's graph.
    void endFrame(const RenderGraph& graph);

private:
    /// @brief The compute entries.
    enum class Entry : std::uint8_t
    {
        FocusHalf,
        FocusBlur,
        FocusFill,
        FocusCombine,
        MotionTiles,
        MotionSpread,
        MotionBlur,
        Look,
        Count,
    };
    /// @brief The textures. The first two are whole pictures that take turns: each effect reads one and writes the
    ///        other.
    enum class Slot : std::uint8_t
    {
        PictureA,
        PictureB,
        Half,
        Behind,
        Front,
        BehindFilled,
        FrontFilled,
        Tiles,
        TilesSpread,
        Count,
    };
    /// @brief A texture, and its state between frames. Plain data.
    struct Image
    {
        Rhi::TextureHandle texture;                               ///< The texture; none until it's needed.
        std::uint32_t width = 0;                                  ///< Pixels.
        std::uint32_t height = 0;                                 ///< Pixels.
        Rhi::ResourceState state = Rhi::ResourceState::Undefined; ///< After the last frame.
        std::optional<GraphResource> resource;                    ///< In the frame being built.
    };
    /// @brief One dispatch. Plain data.
    struct Step
    {
        Entry entry;                          ///< What to run.
        const char* name;                     ///< The pass's name.
        std::vector<GraphAccess> reads;       ///< What it reads.
        std::array<Rhi::TextureHandle, 2> in; ///< Its inputs, for the push constants; the second may be none.
        std::array<Slot, 2> out;              ///< Its outputs; Slot::Count: none.
        Rhi::BufferHandle constants;          ///< Its constants.
    };

    /// @brief Destroys everything on a device (a backend switch, the end).
    void release(Rhi::IRhiDevice& device);
    /// @brief Whether a picture can be worked on: the pipelines were built and nothing failed.
    [[nodiscard]] bool ready() const;
    /// @brief Reports what couldn't be made, once, and gives up on the effects.
    void fail(const Error& error);
    /// @brief Makes a texture of a size, if it isn't there, and puts it into the frame's graph.
    [[nodiscard]] Result<void> ensure(RenderGraph& graph, Slot slot, std::uint32_t width, std::uint32_t height);
    /// @brief Makes a frame slot's constants buffer, if it isn't there.
    [[nodiscard]] Result<void> ensureConstants(Rhi::BufferHandle& buffer, std::size_t size);
    /// @brief The image in a slot.
    [[nodiscard]] Image& image(Slot slot);
    /// @brief The whole picture `texture` isn't in.
    [[nodiscard]] Slot otherPicture(Rhi::TextureHandle texture);
    /// @brief Adds a dispatch over its first output.
    void addStep(RenderGraph& graph, Step step);
    /// @brief Adds depth of field's passes.
    [[nodiscard]] Result<CameraPicture> addFocus(RenderGraph& graph, const CameraPicture& picture,
                                                 const CameraEffectsView& view, Rhi::BufferHandle constants);
    /// @brief Adds motion blur's passes.
    [[nodiscard]] Result<CameraPicture> addMotionBlur(RenderGraph& graph, const CameraPicture& picture,
                                                      const CameraEffectsView& view, Rhi::BufferHandle constants,
                                                      std::uint32_t tile);

    RenderDevice& m_device;
    PipelineLibrary& m_pipelines;
    Log::Logger& m_log;
    std::array<std::optional<PipelineId>, static_cast<std::size_t>(Entry::Count)> m_entries; ///< By Entry.
    std::array<Image, static_cast<std::size_t>(Slot::Count)> m_images;                       ///< By Slot.
    std::array<Rhi::BufferHandle, Rhi::c_maxFramesInFlight> m_blurConstants{}; ///< CameraBlurConstants per frame slot.
    std::array<Rhi::BufferHandle, Rhi::c_maxFramesInFlight> m_lookConstants{}; ///< LookConstants per frame slot.
    Rhi::SamplerHandle m_sampler;                                              ///< Linear, clamped.
    std::uint32_t m_frame = 0;                                                 ///< Moves the grain.
    bool m_failed = false;   ///< Something couldn't be made on this device; reported once.
    DeviceUser m_deviceUser; ///< Last: stops its callbacks before the members they use go away.
};
} // namespace Meow2::Renderer
