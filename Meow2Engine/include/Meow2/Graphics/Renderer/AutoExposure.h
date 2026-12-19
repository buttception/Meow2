/// @file
/// @brief Automatic exposure ("eye adaptation"): measures how bright the drawn scene is with a histogram and moves the
///        exposure towards what suits it, over time.

#pragma once

#include <Meow2/Core/Log/Logger.h>
#include <Meow2/Graphics/Renderer/PipelineLibrary.h>
#include <Meow2/Graphics/Renderer/RenderDevice.h>
#include <Meow2/Graphics/Renderer/RenderGraph.h>
#include <Meow2/Graphics/Shader/BindlessLayout.h>
#include <Meow2/Scene/Environment.h>

#include <array>
#include <cstdint>
#include <optional>
#include <span>

namespace Meow2::Renderer
{
/// @brief log2 luminance where the histogram's bin 1 starts (2^-12, darker than a moonless night); darker is bin 0.
constexpr float c_exposureMinLog = -12.0F;
/// @brief Histogram bins per doubling of the luminance: 255 bins cover a little over 28 stops.
constexpr float c_exposureBinsPerStop = 9.0F;
/// @brief The brightness the average is brought to: middle grey, which looks half as bright as white.
constexpr float c_middleGrey = 0.18F;

/// @brief How fast automatic exposure follows the picture, and how far. Plain data.
struct AutoExposureSettings
{
    float min = 0.1F;     ///< The least it multiplies by (bright scenes). Above 0.
    float max = 8.0F;     ///< The most (dark scenes). At least min.
    float toLight = 3.0F; ///< Speed when the picture got brighter, per second.
    float toDark = 1.0F;  ///< Speed when it got darker, per second.
};

/// @brief An environment's automatic exposure settings, made valid (a file may hold anything).
/// @param environment The scene's environment.
/// @return Its settings: limits above 0 and in order, speeds not negative.
[[nodiscard]] AutoExposureSettings autoExposureSettings(const Scene::Environment& environment);

/// @brief The scene's average luminance from a histogram: the geometric mean, which weighs a pixel twice as bright as
///        much as one half as bright, the way eyes do. Leaves out the darkest half of the pixels and the brightest
///        twentieth, so neither a large black background nor a small bright lamp decides the exposure.
/// @param histogram MEOW2_EXPOSURE_BINS counts, as `shaders/AutoExposure.hlsl` makes them.
/// @return The average; std::nullopt if nothing was counted. 0 when what's left is all in bin 0 (black).
[[nodiscard]] std::optional<float> averageLuminance(std::span<const std::uint32_t> histogram);

/// @brief The exposure that brings a luminance to middle grey, inside the limits.
/// @param luminance The scene's average luminance.
/// @param settings  The limits.
/// @return It.
[[nodiscard]] float targetExposure(float luminance, const AutoExposureSettings& settings);

/// @brief One step of adapting: moves the exposure towards a target by an exponential curve in stops, so the result
///        after a second doesn't depend on the frame rate.
/// @param current  The exposure now.
/// @param target   targetExposure().
/// @param settings The speeds.
/// @param seconds  Time passed.
/// @return The new exposure.
[[nodiscard]] float adaptExposure(float current, float target, const AutoExposureSettings& settings, float seconds);

/// @brief Automatic exposure for one view.
///
/// Each frame: beginFrame() reads the histogram the same frame slot made a few frames ago and adapts; exposure() is
/// what to draw this frame with; addPasses() counts this frame's pixels. The CPU decides rather than a shader because
/// the sky, sprites, 2D background and gizmos all need the number, and a delay of two frames can't be seen in an
/// adaptation that takes a second.
/// @par Thread safety
/// Not thread-safe; use on the main thread.
/// @par Lifetime
/// The RenderDevice, the PipelineLibrary and the Logger must outlive it.
class AutoExposure
{
public:
    /// @brief Builds the pipeline; the buffers are made when first needed.
    /// @param device    The device.
    /// @param pipelines Builds the pipeline.
    /// @param shader    `shaders/AutoExposure.hlsl`.
    /// @param log       Receives what couldn't be made; the exposure then stays where it is.
    AutoExposure(RenderDevice& device, PipelineLibrary& pipelines, AssetId shader, Log::Logger& log);

    /// @brief Releases the buffers.
    ~AutoExposure();

    AutoExposure(const AutoExposure&) = delete;            ///< Not copyable: owns GPU resources.
    AutoExposure& operator=(const AutoExposure&) = delete; ///< Not copyable: owns GPU resources.

    /// @brief Reads this slot's last histogram and adapts. The first one ever read (or after reset()) is taken at once,
    ///        so a scene doesn't open too dark or too bright.
    /// @param frameSlot IRhiDevice::frameSlot(), after beginFrame() (its last frame is done).
    /// @param settings  Limits and speeds.
    /// @param seconds   Time since the last call.
    void beginFrame(std::uint32_t frameSlot, const AutoExposureSettings& settings, float seconds);

    /// @brief What to multiply the scene's light by this frame, before any compensation.
    /// @return The exposure; 1 until something was measured.
    [[nodiscard]] float exposure() const
    {
        return m_exposure;
    }

    /// @brief Starts over, as for a new scene: the next measurement is taken at once.
    void reset();

    /// @brief Adds the passes that count a frame's pixels: **Exposure clear**, **Exposure histogram** and **Exposure
    ///        readback**. After the scene is drawn, before sprites, gizmos and other things without its exposure.
    /// @param graph        The frame's graph.
    /// @param frameSlot    The slot given to beginFrame().
    /// @param color        The scene's HDR colour in the graph.
    /// @param colorTexture The same texture.
    /// @param width        Its width in pixels.
    /// @param height       Its height.
    /// @param usedExposure The exposure the scene was drawn with, compensation included. Above 0.
    void addPasses(RenderGraph& graph, std::uint32_t frameSlot, GraphResource color, Rhi::TextureHandle colorTexture,
                   std::uint32_t width, std::uint32_t height, float usedExposure);

private:
    /// @brief Makes a slot's buffers and the histogram if they aren't there yet.
    /// @param device    The device.
    /// @param frameSlot The slot.
    /// @return Nothing, or the error.
    [[nodiscard]] Result<void> ensureBuffers(Rhi::IRhiDevice& device, std::uint32_t frameSlot);

    /// @brief Destroys the buffers (a backend switch, or the end).
    /// @param device The device they were made on.
    void release(Rhi::IRhiDevice& device);

    RenderDevice& m_device;
    PipelineLibrary& m_pipelines;
    Log::Logger& m_log;
    std::optional<PipelineId> m_pipeline;
    Rhi::BufferHandle m_histogram;                                         ///< The counts, written by the GPU.
    std::array<Rhi::BufferHandle, Rhi::c_maxFramesInFlight> m_constants{}; ///< HistogramConstants, per frame slot.
    std::array<Rhi::BufferHandle, Rhi::c_maxFramesInFlight> m_readback{};  ///< The counts for the CPU, per slot.
    std::array<bool, Rhi::c_maxFramesInFlight> m_pending{};                ///< Slots whose readback will hold counts.
    float m_exposure = 1.0F;                                               ///< exposure().
    bool m_measured = false;                                               ///< Something was read since reset().
    bool m_failed = false;   ///< Buffers couldn't be made: said once, then off.
    DeviceUser m_deviceUser; ///< Last: stops its callbacks before the members they use go away.
};
} // namespace Meow2::Renderer
