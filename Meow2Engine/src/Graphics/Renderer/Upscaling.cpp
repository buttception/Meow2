/// @file
/// @brief Temporal anti-aliasing and upscaling (Upscaling.h).

#include "Meow2/Graphics/Renderer/Upscaling.h"

#include "Meow2/Core/Assert.h"
#include "Meow2/Graphics/Shader/BindlessLayout.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <format>

namespace Meow2::Renderer
{
namespace
{
constexpr std::array<std::string_view, 3> c_methodNames{"off", "taa", "fsr"};
constexpr std::array<std::string_view, 5> c_qualityNames{"native", "quality", "balanced", "performance",
                                                         "ultraPerformance"};
constexpr std::uint32_t c_groupSize = 8; // [numthreads] of both entries
// Making FSR takes a noticeable moment, and a window being resized has a new size every frame.
constexpr std::uint32_t c_framesBeforeFsr = 10;

/// @brief The enum value whose name is given.
template <class Enum, std::size_t Count>
std::optional<Enum> parseName(const std::array<std::string_view, Count>& names, std::string_view name)
{
    const auto found = std::ranges::find(names, name);
    return found == names.end() ? std::nullopt : std::optional{static_cast<Enum>(found - names.begin())};
}

/// @brief The Halton sequence: the digits of `index` in a base, mirrored behind the point.
float halton(std::uint32_t index, std::uint32_t base)
{
    float result = 0.0F;
    float digit = 1.0F;
    for (; index > 0; index /= base)
    {
        digit /= static_cast<float>(base);
        result += digit * static_cast<float>(index % base);
    }
    return result;
}

std::uint32_t groups(std::uint32_t size)
{
    return (size + c_groupSize - 1) / c_groupSize;
}
} // namespace

std::string_view upscalingMethodName(UpscalingMethod method)
{
    return c_methodNames.at(static_cast<std::size_t>(method));
}

std::optional<UpscalingMethod> parseUpscalingMethod(std::string_view name)
{
    return parseName<UpscalingMethod>(c_methodNames, name);
}

std::string_view upscalingQualityName(UpscalingQuality quality)
{
    return c_qualityNames.at(static_cast<std::size_t>(quality));
}

std::optional<UpscalingQuality> parseUpscalingQuality(std::string_view name)
{
    return parseName<UpscalingQuality>(c_qualityNames, name);
}

float upscalingRatio(UpscalingQuality quality)
{
    // AMD's ratios, which players know from other games.
    constexpr std::array<float, 5> c_ratios{1.0F, 1.5F, 1.7F, 2.0F, 3.0F};
    return c_ratios.at(static_cast<std::size_t>(quality));
}

std::pair<std::uint32_t, std::uint32_t> upscalingRenderSize(std::uint32_t width, std::uint32_t height,
                                                            UpscalingQuality quality)
{
    const float ratio = upscalingRatio(quality);
    const auto scaled = [ratio](std::uint32_t size)
    {
        return std::max(1U, static_cast<std::uint32_t>(std::lround(static_cast<float>(size) / ratio)));
    };
    return {scaled(width), scaled(height)};
}

std::uint32_t jitterPhases(UpscalingQuality quality)
{
    const float ratio = upscalingRatio(quality);
    return static_cast<std::uint32_t>(std::lround(8.0F * ratio * ratio));
}

Math::Vec2 jitterOffset(std::uint32_t frame, std::uint32_t phases)
{
    const std::uint32_t index = frame % std::max(phases, 1U) + 1; // the sequence's 0 is a corner
    return {halton(index, 2) - 0.5F, halton(index, 3) - 0.5F};
}

Math::Vec2 jitterClip(const Math::Vec2& jitter, std::uint32_t width, std::uint32_t height)
{
    return {2.0F * jitter.x / static_cast<float>(width), -2.0F * jitter.y / static_cast<float>(height)};
}

float upscalingMipBias(const UpscalingSettings& settings)
{
    if (settings.method == UpscalingMethod::Off)
    {
        return 0.0F;
    }
    // The levels a full-size scene would read, and a bit sharper: the frames' average smooths what that would alias.
    // AMD asks for a whole level; our simpler filter shimmers with that much.
    return -std::log2(upscalingRatio(settings.quality)) - (settings.method == UpscalingMethod::Fsr ? 1.0F : 0.5F);
}

Upscaler::Upscaler(RenderDevice& device, PipelineLibrary& pipelines, AssetId shader, Log::Logger& log, std::string name)
    : m_device(device)
    , m_pipelines(pipelines)
    , m_log(log)
    , m_name(std::move(name))
{
    const auto add = [&](const char* entry, const char* title) -> std::optional<PipelineId>
    {
        Result<PipelineId> pipeline =
            pipelines.add(ComputePipelineRequest{.shader = shader, .entry = entry, .name = title});
        if (!pipeline)
        {
            MEOW2_LOG_ERROR(log, "No upscaling, its pipeline '{}' wasn't built: {}", title, pipeline.error());
            return std::nullopt;
        }
        return *pipeline;
    };
    m_motionPipeline = add("csMotion", "Motion vectors");
    m_resolvePipeline = add("csResolve", "Temporal AA");
    // Everything is made on demand, so a new device has nothing to restore.
    m_deviceUser = device.addUser(
        "Upscaler", [this](Rhi::IRhiDevice& old) { release(old); },
        [](Rhi::IRhiDevice&) -> Result<void> { return {}; });
}

Upscaler::~Upscaler()
{
    if (m_device.hasDevice())
    {
        release(m_device.device());
    }
}

void Upscaler::release(Rhi::IRhiDevice& device)
{
    for (Image* image : {&m_motion, &m_output, &m_history[0], &m_history[1]})
    {
        device.destroy(image->texture); // deferred until the GPU is done with it
        *image = {};
    }
    for (Rhi::BufferHandle& buffer : m_constants)
    {
        device.destroy(buffer);
        buffer = {};
    }
    device.destroy(m_sampler);
    m_sampler = {};
    m_fsr.reset();
    m_renderWidth = 0;
    m_renderHeight = 0;
    m_outputWidth = 0;
    m_outputHeight = 0;
    m_waitForFsr = 0;
    m_startOver = true;
    m_fsrFailed = false;
    m_texturesFailed = false;
}

Result<void> Upscaler::ensureTextures(Rhi::IRhiDevice& device, const UpscaleFrame& frame)
{
    if (m_renderWidth == frame.renderWidth && m_renderHeight == frame.renderHeight &&
        m_outputWidth == frame.outputWidth && m_outputHeight == frame.outputHeight)
    {
        return {};
    }
    const bool hadFsr = m_fsr != nullptr || m_waitForFsr > 0;
    const bool failed = m_fsrFailed;
    release(device);
    m_waitForFsr = hadFsr ? c_framesBeforeFsr : 0;
    m_fsrFailed = failed;
    m_renderWidth = frame.renderWidth;
    m_renderHeight = frame.renderHeight;
    m_outputWidth = frame.outputWidth;
    m_outputHeight = frame.outputHeight;
    const auto make = [&](Image& image, std::uint32_t width, std::uint32_t height, Rhi::RhiFormat format, bool target,
                          std::string_view title) -> Result<void>
    {
        Result<Rhi::TextureHandle> made = device.createTexture({.width = width,
                                                                .height = height,
                                                                .format = format,
                                                                .renderTarget = target,
                                                                .storage = true,
                                                                .tag = Memory::MemTag::Renderer,
                                                                .name = std::format("{} {}", m_name, title)});
        if (!made)
        {
            return Unexpected<Error>{made.error()};
        }
        image.texture = *made;
        return {};
    };
    using Rhi::RhiFormat;
    Result<void> made = make(m_motion, m_renderWidth, m_renderHeight, RhiFormat::Rg16Float, false, "motion");
    made = made ? make(m_output, m_outputWidth, m_outputHeight, RhiFormat::Rgba16Float, true, "upscaled") : made;
    made = made ? make(m_history[0], m_outputWidth, m_outputHeight, RhiFormat::Rgba16Float, false, "history 0") : made;
    made = made ? make(m_history[1], m_outputWidth, m_outputHeight, RhiFormat::Rgba16Float, false, "history 1") : made;
    if (!made)
    {
        return made;
    }
    for (Rhi::BufferHandle& buffer : m_constants)
    {
        Result<Rhi::BufferHandle> constants = device.createBuffer({.size = sizeof(Shader::TemporalConstants),
                                                                   .memory = Rhi::RhiMemory::Upload,
                                                                   .tag = Memory::MemTag::Renderer,
                                                                   .name = "Upscaling constants"});
        if (!constants)
        {
            return Unexpected<Error>{constants.error()};
        }
        buffer = *constants;
    }
    Result<Rhi::SamplerHandle> sampler = device.createSampler(
        {.addressU = Rhi::SamplerAddress::Clamp, .addressV = Rhi::SamplerAddress::Clamp, .name = "Upscaling"});
    if (!sampler)
    {
        return Unexpected<Error>{sampler.error()};
    }
    m_sampler = *sampler;
    return {};
}

Rhi::IRhiUpscaler* Upscaler::ensureFsr(Rhi::IRhiDevice& device)
{
    if (m_fsr != nullptr || m_fsrFailed)
    {
        return m_fsr.get();
    }
    if (m_waitForFsr > 0)
    {
        --m_waitForFsr;
        return nullptr;
    }
    Result<std::unique_ptr<Rhi::IRhiUpscaler>> made = device.createUpscaler({.renderWidth = m_renderWidth,
                                                                             .renderHeight = m_renderHeight,
                                                                             .outputWidth = m_outputWidth,
                                                                             .outputHeight = m_outputHeight,
                                                                             .name = m_name + " FSR"});
    if (!made)
    {
        m_fsrFailed = true;
        MEOW2_LOG_WARN(m_log, "Viewport '{}' uses the engine's temporal anti-aliasing instead of FSR: {}", m_name,
                       made.error());
        return nullptr;
    }
    m_fsr = std::move(*made);
    m_startOver = true;
    MEOW2_LOG_INFO(m_log, "Viewport '{}': {}, {}x{} to {}x{}", m_name, m_fsr->version(), m_renderWidth, m_renderHeight,
                   m_outputWidth, m_outputHeight);
    return m_fsr.get();
}

GraphResource Upscaler::import(RenderGraph& graph, Image& image, std::string name)
{
    image.resource = graph.import(image.texture, image.state, std::move(name));
    return *image.resource;
}

std::optional<UpscaledPicture> Upscaler::addPasses(RenderGraph& graph, std::uint32_t frameSlot,
                                                   const UpscalingSettings& settings, const UpscaleFrame& frame)
{
    if (settings.method == UpscalingMethod::Off || !m_motionPipeline || !m_resolvePipeline)
    {
        return std::nullopt;
    }
    MEOW2_ASSERT(frame.renderWidth > 0 && frame.renderHeight > 0 && frame.outputWidth >= frame.renderWidth &&
                     frame.outputHeight >= frame.renderHeight,
                 "The output is at least as large as the scene");
    Rhi::IRhiDevice& device = m_device.device();
    if (settings.method != m_settings.method)
    {
        m_fsr.reset();
        m_waitForFsr = 0;
        m_fsrFailed = false; // chosen again: worth another try
        m_startOver = true;
    }
    m_settings = settings;
    const bool sameSize = m_outputWidth == frame.outputWidth && m_outputHeight == frame.outputHeight &&
                          m_renderWidth == frame.renderWidth && m_renderHeight == frame.renderHeight;
    if (sameSize && m_texturesFailed)
    {
        return std::nullopt;
    }
    if (Result<void> made = ensureTextures(device, frame); !made)
    {
        MEOW2_LOG_ERROR(m_log, "Viewport '{}' has no upscaling: {}", m_name, made.error());
        m_texturesFailed = true;
        return std::nullopt;
    }
    Rhi::IRhiUpscaler* const fsr = settings.method == UpscalingMethod::Fsr ? ensureFsr(device) : nullptr;
    const std::string running = fsr != nullptr ? std::string{fsr->version()} : "TAA";
    if (running != m_running)
    {
        m_startOver = true; // each keeps its own earlier frames
        m_running = running;
    }
    const bool startOver = std::exchange(m_startOver, false);
    m_current ^= 1U;
    Image& before = m_history[m_current ^ 1U];
    Image& after = m_history[m_current];

    Shader::TemporalConstants constants{};
    constants.renderSize = {static_cast<float>(m_renderWidth), static_cast<float>(m_renderHeight),
                            1.0F / static_cast<float>(m_renderWidth), 1.0F / static_cast<float>(m_renderHeight)};
    constants.outputSize = {static_cast<float>(m_outputWidth), static_cast<float>(m_outputHeight),
                            1.0F / static_cast<float>(m_outputWidth), 1.0F / static_cast<float>(m_outputHeight)};
    constants.reprojection = frame.reprojection;
    constants.jitter = {frame.jitter.x, frame.jitter.y};
    constants.color = device.bindlessIndex(frame.colorTexture);
    constants.depth = device.bindlessIndex(frame.depthTexture);
    constants.drawnMotion = device.bindlessIndex(frame.motionTexture);
    constants.motion = device.bindlessIndex(m_motion.texture);
    constants.motionStorage = device.bindlessStorageIndex(m_motion.texture, 0);
    constants.history = device.bindlessIndex(before.texture);
    constants.historyStorage = device.bindlessStorageIndex(after.texture, 0);
    constants.output = device.bindlessStorageIndex(m_output.texture, 0);
    constants.linearSampler = device.bindlessIndex(m_sampler);
    constants.firstFrame = startOver ? 1U : 0U;
    // This slot's last frame is done (beginFrame() waited for it), so its buffer can be rewritten.
    std::memcpy(device.mappedMemory(m_constants[frameSlot]).data(), &constants, sizeof(constants));
    Shader::PushConstants push{};
    push.userData = device.bindlessIndex(m_constants[frameSlot]);

    using Rhi::ResourceState;
    const GraphResource motion = import(graph, m_motion, m_name + " motion vectors");
    const GraphResource output = import(graph, m_output, m_name + " upscaled");
    graph.addPass({.name = "Motion vectors",
                   .accesses = {{frame.depth, ResourceState::ShaderRead},
                                {frame.motion, ResourceState::ShaderRead},
                                {motion, ResourceState::ShaderWrite}},
                   .record =
                       [pipeline = m_pipelines.get(*m_motionPipeline), push, width = m_renderWidth,
                        height = m_renderHeight](Rhi::IRhiCommandList& list)
                   {
                       list.setPipeline(pipeline);
                       list.setPushConstants(push);
                       list.dispatch(groups(width), groups(height));
                   },
                   .small = true});
    if (fsr != nullptr)
    {
        const Rhi::UpscaleInputs inputs{.color = frame.colorTexture,
                                        .depth = frame.depthTexture,
                                        .motion = m_motion.texture,
                                        .output = m_output.texture,
                                        .jitter = frame.jitter,
                                        .sharpness = settings.sharpness,
                                        .seconds = frame.seconds,
                                        .nearPlane = frame.nearPlane,
                                        .verticalFov = frame.verticalFov,
                                        .reset = startOver};
        graph.addPass({.name = "FSR",
                       .accesses = {{frame.color, ResourceState::ShaderRead},
                                    {frame.depth, ResourceState::ShaderRead},
                                    {motion, ResourceState::ShaderRead},
                                    {output, ResourceState::ShaderWrite}},
                       .record = [fsr, inputs](Rhi::IRhiCommandList& list)
                       {
                           (void)list.upscale(*fsr, inputs);
                       }});
        return UpscaledPicture{.resource = output, .texture = m_output.texture};
    }
    const GraphResource history = import(graph, before, m_name + " last frame");
    const GraphResource kept = import(graph, after, m_name + " next history");
    graph.addPass({.name = "Temporal AA",
                   .accesses = {{frame.color, ResourceState::ShaderRead},
                                {frame.depth, ResourceState::ShaderRead},
                                {motion, ResourceState::ShaderRead},
                                {history, ResourceState::ShaderRead},
                                {kept, ResourceState::ShaderWrite},
                                {output, ResourceState::ShaderWrite}},
                   .record = [pipeline = m_pipelines.get(*m_resolvePipeline), push, width = m_outputWidth,
                              height = m_outputHeight](Rhi::IRhiCommandList& list)
                   {
                       list.setPipeline(pipeline);
                       list.setPushConstants(push);
                       list.dispatch(groups(width), groups(height));
                   }});
    return UpscaledPicture{.resource = output, .texture = m_output.texture};
}

void Upscaler::endFrame(const RenderGraph& graph)
{
    if (!m_output.resource)
    {
        m_startOver = true;
    }
    for (Image* image : {&m_motion, &m_output, &m_history[0], &m_history[1]})
    {
        if (image->resource)
        {
            image->state = graph.finalState(*image->resource);
            image->resource.reset(); // a frame without the passes mustn't read this index from its own graph
        }
    }
}
} // namespace Meow2::Renderer
