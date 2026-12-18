/// @file
/// @brief AutoExposure (AutoExposure.h).

#include <Meow2/Graphics/Renderer/AutoExposure.h>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace Meow2::Renderer
{
namespace
{
/// @brief The pass's constants, as `shaders/AutoExposure.hlsl` reads them.
struct HistogramConstants
{
    std::uint32_t colorTexture = 0;
    std::uint32_t output = 0;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    float inverseExposure = 1.0F;
    float minLog = 0.0F;
    float binsPerStop = 0.0F;
    float padding = 0.0F;
};
static_assert(sizeof(HistogramConstants) == 32, "shaders/AutoExposure.hlsl reads 32 bytes");

constexpr std::uint64_t c_histogramBytes = MEOW2_EXPOSURE_BINS * sizeof(std::uint32_t);
constexpr std::uint32_t c_groupSize = 16; // [numthreads] of csHistogram

/// @brief A setting a file or a script may have made NaN, infinite or too small.
float atLeast(float value, float least)
{
    return std::isfinite(value) ? std::max(value, least) : least;
}
} // namespace

AutoExposureSettings autoExposureSettings(const Scene::Environment& environment)
{
    AutoExposureSettings settings;
    settings.min = atLeast(environment.autoExposureMin, 1e-4F);
    settings.max = atLeast(environment.autoExposureMax, settings.min);
    settings.toLight = atLeast(environment.autoExposureToLight, 0.0F);
    settings.toDark = atLeast(environment.autoExposureToDark, 0.0F);
    return settings;
}

std::optional<float> averageLuminance(std::span<const std::uint32_t> histogram)
{
    std::uint64_t total = 0;
    for (const std::uint32_t count : histogram)
    {
        total += count;
    }
    if (total == 0)
    {
        return std::nullopt;
    }
    // Pixels in order of brightness, from the middle one to the one at 95 %.
    const double low = static_cast<double>(total) * 0.5;
    const double high = static_cast<double>(total) * 0.95;
    double before = 0.0;
    double weight = 0.0;
    double sum = 0.0;
    for (std::size_t bin = 0; bin < histogram.size(); ++bin)
    {
        const double after = before + static_cast<double>(histogram[bin]);
        const double inside = std::min(after, high) - std::max(before, low);
        before = after;
        if (inside <= 0.0 || bin == 0)
        {
            continue; // bin 0 is black: no logarithm, and nothing to see there
        }
        const double middle = static_cast<double>(c_exposureMinLog) +
                              (static_cast<double>(bin) - 0.5) / static_cast<double>(c_exposureBinsPerStop);
        sum += middle * inside;
        weight += inside;
    }
    return weight > 0.0 ? static_cast<float>(std::exp2(sum / weight)) : 0.0F;
}

float targetExposure(float luminance, const AutoExposureSettings& settings)
{
    return luminance > 0.0F ? std::clamp(c_middleGrey / luminance, settings.min, settings.max) : settings.max;
}

float adaptExposure(float current, float target, const AutoExposureSettings& settings, float seconds)
{
    // A brighter picture needs a lower exposure.
    const float speed = target < current ? settings.toLight : settings.toDark;
    const float part = 1.0F - std::exp(-speed * std::max(seconds, 0.0F));
    return current * std::pow(target / current, part);
}

AutoExposure::AutoExposure(RenderDevice& device, PipelineLibrary& pipelines, AssetId shader, Log::Logger& log)
    : m_device(device)
    , m_pipelines(pipelines)
    , m_log(log)
{
    if (Result<PipelineId> pipeline = pipelines.add(
            ComputePipelineRequest{.shader = shader, .entry = "csHistogram", .name = "Exposure histogram"});
        pipeline)
    {
        m_pipeline = *pipeline;
    }
    else
    {
        MEOW2_LOG_ERROR(log, "Automatic exposure is off, its pipeline wasn't built: {}", pipeline.error());
    }
    // The buffers are made on demand, so a new device has nothing to restore; the exposure carries over.
    m_deviceUser = device.addUser(
        "AutoExposure", [this](Rhi::IRhiDevice& old) { release(old); },
        [](Rhi::IRhiDevice&) -> Result<void> { return {}; });
}

AutoExposure::~AutoExposure()
{
    if (m_device.hasDevice())
    {
        release(m_device.device());
    }
}

void AutoExposure::release(Rhi::IRhiDevice& device)
{
    const auto destroy = [&device](Rhi::BufferHandle& buffer)
    {
        if (buffer.isSet())
        {
            device.destroy(buffer); // deferred until the GPU is done with it
            buffer = {};
        }
    };
    destroy(m_histogram);
    std::ranges::for_each(m_constants, destroy);
    std::ranges::for_each(m_readback, destroy);
    m_pending.fill(false);
}

void AutoExposure::reset()
{
    m_pending.fill(false); // what's on its way shows the old scene
    m_measured = false;
}

void AutoExposure::beginFrame(std::uint32_t frameSlot, const AutoExposureSettings& settings, float seconds)
{
    if (m_pending[frameSlot])
    {
        m_pending[frameSlot] = false;
        std::array<std::uint32_t, MEOW2_EXPOSURE_BINS> histogram{};
        std::memcpy(histogram.data(), m_device.device().mappedMemory(m_readback[frameSlot]).data(), c_histogramBytes);
        if (const std::optional<float> luminance = averageLuminance(histogram))
        {
            const float target = targetExposure(*luminance, settings);
            m_exposure = m_measured ? adaptExposure(m_exposure, target, settings, seconds) : target;
            m_measured = true;
        }
    }
    // The limits hold at once when they're changed, also while nothing is measured.
    m_exposure = m_measured ? std::clamp(m_exposure, settings.min, settings.max) : 1.0F;
}

Result<void> AutoExposure::ensureBuffers(Rhi::IRhiDevice& device, std::uint32_t frameSlot)
{
    const auto ensure = [&device](Rhi::BufferHandle& buffer, const Rhi::BufferDesc& desc) -> Result<void>
    {
        if (!buffer.isSet())
        {
            Result<Rhi::BufferHandle> made = device.createBuffer(desc);
            if (!made)
            {
                return Unexpected<Error>{made.error()};
            }
            buffer = *made;
        }
        return {};
    };
    return ensure(m_histogram,
                  {.size = c_histogramBytes, .tag = Memory::MemTag::Renderer, .name = "Exposure histogram"})
        .and_then(
            [&]
            {
                return ensure(m_constants[frameSlot], {.size = sizeof(HistogramConstants),
                                                       .memory = Rhi::RhiMemory::Upload,
                                                       .tag = Memory::MemTag::Renderer,
                                                       .name = "Exposure constants"});
            })
        .and_then(
            [&]
            {
                return ensure(m_readback[frameSlot], {.size = c_histogramBytes,
                                                      .memory = Rhi::RhiMemory::Readback,
                                                      .tag = Memory::MemTag::Renderer,
                                                      .name = "Exposure readback"});
            });
}

void AutoExposure::addPasses(RenderGraph& graph, std::uint32_t frameSlot, GraphResource color,
                             Rhi::TextureHandle colorTexture, std::uint32_t width, std::uint32_t height,
                             float usedExposure)
{
    if (!m_pipeline || m_failed || !(usedExposure > 0.0F))
    {
        return;
    }
    Rhi::IRhiDevice& device = m_device.device();
    if (Result<void> made = ensureBuffers(device, frameSlot); !made)
    {
        MEOW2_LOG_ERROR(m_log, "Automatic exposure is off: {}", made.error());
        m_failed = true;
        return;
    }
    const HistogramConstants constants{.colorTexture = device.bindlessIndex(colorTexture),
                                       .output = device.bindlessStorageIndex(m_histogram),
                                       .width = width,
                                       .height = height,
                                       .inverseExposure = 1.0F / usedExposure,
                                       .minLog = c_exposureMinLog,
                                       .binsPerStop = c_exposureBinsPerStop};
    // This slot's last frame is done (beginFrame() waited for it), so its buffer can be rewritten.
    std::memcpy(device.mappedMemory(m_constants[frameSlot]).data(), &constants, sizeof(constants));
    Shader::PushConstants push{};
    push.userData = device.bindlessIndex(m_constants[frameSlot]);

    // Cleared every frame, so what the last frame left in it doesn't matter; but that frame may still be reading it
    // when this one starts, which importing it as a copy source makes the first barrier wait for.
    const GraphResource histogram = graph.import(m_histogram, Rhi::ResourceState::CopySource, "Exposure histogram");
    const GraphResource readback =
        graph.import(m_readback[frameSlot], Rhi::ResourceState::Undefined, "Exposure readback");
    graph.addPass({.name = "Exposure clear",
                   .accesses = {{histogram, Rhi::ResourceState::CopyTarget}},
                   .record = [buffer = m_histogram](Rhi::IRhiCommandList& list) { list.fillBuffer(buffer, 0); },
                   .small = true});
    graph.addPass({.name = "Exposure histogram",
                   .accesses = {{color, Rhi::ResourceState::ShaderRead}, {histogram, Rhi::ResourceState::ShaderWrite}},
                   .record =
                       [pipeline = m_pipelines.get(*m_pipeline), push, width, height](Rhi::IRhiCommandList& list)
                   {
                       list.setPipeline(pipeline);
                       list.setPushConstants(push);
                       list.dispatch((width + c_groupSize - 1) / c_groupSize, (height + c_groupSize - 1) / c_groupSize);
                   },
                   .small = true});
    graph.addPass(
        {.name = "Exposure readback",
         .accesses = {{histogram, Rhi::ResourceState::CopySource}, {readback, Rhi::ResourceState::CopyTarget}},
         .record =
             [from = m_histogram, to = m_readback[frameSlot]](Rhi::IRhiCommandList& list)
         {
             list.copyBuffer(from, to, c_histogramBytes);
             list.barrier(to, Rhi::ResourceState::CopyTarget, Rhi::ResourceState::HostRead);
         },
         .small = true});
    m_pending[frameSlot] = true;
}
} // namespace Meow2::Renderer
