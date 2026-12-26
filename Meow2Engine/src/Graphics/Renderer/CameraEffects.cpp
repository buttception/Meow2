/// @file
/// @brief Colour grading and camera effects (CameraEffects.h).

#include "Meow2/Graphics/Renderer/CameraEffects.h"

#include "Meow2/Graphics/Shader/BindlessLayout.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <utility>

namespace Meow2::Renderer
{
namespace
{
constexpr std::uint32_t c_groupSize = 8;      // [numthreads] of every entry
constexpr float c_filmShutter = 1.0F / 48.0F; // seconds: a film camera at 24 frames a second, open half the time
constexpr float c_largestBlur = 0.05F;        // of the picture's height: 64 samples can't fill larger discs
constexpr float c_longestSmear = 0.03F;       // of the picture's height, to each side
constexpr float c_fringingAtCorner = 0.02F;   // of the picture, with colorFringing 1
constexpr float c_grainStrength = 0.15F;      // of the brightness seen, with filmGrain 1

/// @brief A setting a file or a script may have made NaN, infinite or too large.
float within(float value, float least, float most, float otherwise)
{
    return std::isfinite(value) ? std::clamp(value, least, most) : otherwise;
}

/// @brief A tint without negative or absurd parts.
Math::Color tintWithin(const Math::Color& color)
{
    return {within(color.r, 0.0F, 4.0F, 1.0F), within(color.g, 0.0F, 4.0F, 1.0F), within(color.b, 0.0F, 4.0F, 1.0F),
            1.0F};
}

std::uint32_t groups(std::uint32_t size)
{
    return (size + c_groupSize - 1) / c_groupSize;
}

/// @brief A picture's size as shaders take it: pixels, then 1 / pixels.
Math::Vec4 sizeOf(const CameraPicture& picture)
{
    const auto width = static_cast<float>(picture.width);
    const auto height = static_cast<float>(picture.height);
    return {width, height, 1.0F / width, 1.0F / height};
}

/// @brief The white balance: warm raises red over blue, magenta both over green, and white stays as bright.
Math::Vec3 balanceOf(const GradingSettings& grading)
{
    const float red = std::exp2(0.5F * grading.temperature + 0.25F * grading.tint);
    const float green = std::exp2(-0.25F * grading.tint);
    const float blue = std::exp2(-0.5F * grading.temperature + 0.25F * grading.tint);
    const float bright = 0.2126F * red + 0.7152F * green + 0.0722F * blue;
    return {red / bright, green / bright, blue / bright};
}
} // namespace

CameraEffectsSettings cameraEffectsSettings(const Scene::Environment& environment)
{
    CameraEffectsSettings settings;
    const GradingSettings grading{.contrast = within(environment.contrast, 0.0F, 3.0F, 1.0F),
                                  .saturation = within(environment.saturation, 0.0F, 3.0F, 1.0F),
                                  .temperature = within(environment.temperature, -1.0F, 1.0F, 0.0F),
                                  .tint = within(environment.tint, -1.0F, 1.0F, 0.0F),
                                  .shadows = tintWithin(environment.shadowTint),
                                  .midtones = tintWithin(environment.midtoneTint),
                                  .highlights = tintWithin(environment.highlightTint)};
    const auto white = [](const Math::Color& color)
    {
        return color.r == 1.0F && color.g == 1.0F && color.b == 1.0F;
    };
    if (grading.contrast != 1.0F || grading.saturation != 1.0F || grading.temperature != 0.0F || grading.tint != 0.0F ||
        !white(grading.shadows) || !white(grading.midtones) || !white(grading.highlights))
    {
        settings.grading = grading;
    }
    const LensSettings lens{.vignette = within(environment.vignette, 0.0F, 1.0F, 0.0F),
                            .grain = within(environment.filmGrain, 0.0F, 1.0F, 0.0F),
                            .fringing = within(environment.colorFringing, 0.0F, 1.0F, 0.0F)};
    if (lens.vignette > 0.0F || lens.grain > 0.0F || lens.fringing > 0.0F)
    {
        settings.lens = lens;
    }
    if (environment.mode == Scene::SceneMode::TwoD)
    {
        return settings;
    }
    const FocusSettings defaults{};
    const FocusSettings focus{.distance = within(environment.focusDistance, 0.01F, 1.0e6F, defaults.distance),
                              .range = within(environment.focusRange, 0.0F, 1.0e6F, defaults.range),
                              .blur = within(environment.focusBlur, 0.0F, 5.0F, defaults.blur)};
    if (environment.depthOfField && focus.blur > 0.0F)
    {
        settings.focus = focus;
    }
    const float smear = within(environment.motionBlurAmount, 0.0F, 2.0F, 0.5F);
    if (environment.motionBlur && smear > 0.0F)
    {
        settings.motionBlur = smear;
    }
    return settings;
}

CameraEffects::CameraEffects(RenderDevice& device, PipelineLibrary& pipelines, AssetId shader, Log::Logger& log)
    : m_device(device)
    , m_pipelines(pipelines)
    , m_log(log)
{
    constexpr std::array<std::pair<const char*, const char*>, static_cast<std::size_t>(Entry::Count)> c_entries{
        {{"csFocusHalf", "Depth of field half"},
         {"csFocusBlur", "Depth of field blur"},
         {"csFocusFill", "Depth of field fill"},
         {"csFocusCombine", "Depth of field"},
         {"csMotionTiles", "Motion blur tiles"},
         {"csMotionSpread", "Motion blur spread"},
         {"csMotionBlur", "Motion blur"},
         {"csLook", "Colour grading"}}};
    for (std::size_t i = 0; i < c_entries.size(); ++i)
    {
        Result<PipelineId> pipeline = pipelines.add(
            ComputePipelineRequest{.shader = shader, .entry = c_entries[i].first, .name = c_entries[i].second});
        if (!pipeline)
        {
            MEOW2_LOG_ERROR(log, "No camera effects, the pipeline '{}' wasn't built: {}", c_entries[i].second,
                            pipeline.error());
            break;
        }
        m_entries[i] = *pipeline;
    }
    // Everything is made on demand, so a new device has nothing to restore.
    m_deviceUser = device.addUser(
        "Camera effects", [this](Rhi::IRhiDevice& old) { release(old); },
        [](Rhi::IRhiDevice&) -> Result<void> { return {}; });
}

CameraEffects::~CameraEffects()
{
    if (m_device.hasDevice())
    {
        release(m_device.device());
    }
}

void CameraEffects::release(Rhi::IRhiDevice& device)
{
    for (Image& image : m_images)
    {
        device.destroy(image.texture); // deferred until the GPU is done with it
        image = {};
    }
    for (std::array<Rhi::BufferHandle, Rhi::c_maxFramesInFlight>* buffers : {&m_blurConstants, &m_lookConstants})
    {
        for (Rhi::BufferHandle& buffer : *buffers)
        {
            device.destroy(buffer);
            buffer = {};
        }
    }
    device.destroy(m_sampler);
    m_sampler = {};
    m_failed = false;
}

bool CameraEffects::ready() const
{
    return !m_failed && std::ranges::all_of(m_entries, [](const auto& entry) { return entry.has_value(); });
}

void CameraEffects::fail(const Error& error)
{
    MEOW2_LOG_ERROR(m_log, "No camera effects: {}", error);
    m_failed = true;
}

CameraEffects::Image& CameraEffects::image(Slot slot)
{
    return m_images.at(static_cast<std::size_t>(slot));
}

CameraEffects::Slot CameraEffects::otherPicture(Rhi::TextureHandle texture)
{
    return image(Slot::PictureA).texture == texture ? Slot::PictureB : Slot::PictureA;
}

Result<void> CameraEffects::ensure(RenderGraph& graph, Slot slot, std::uint32_t width, std::uint32_t height)
{
    constexpr std::array<const char*, static_cast<std::size_t>(Slot::Count)> c_names{
        "Camera picture A",     "Camera picture B",    "Focus half",        "Focus behind",      "Focus front",
        "Focus behind, filled", "Focus front, filled", "Motion blur tiles", "Motion blur spread"};
    Rhi::IRhiDevice& device = m_device.device();
    const char* const name = c_names.at(static_cast<std::size_t>(slot));
    Image& found = image(slot);
    if (found.width != width || found.height != height)
    {
        device.destroy(found.texture);
        found = {};
        const bool tiles = slot == Slot::Tiles || slot == Slot::TilesSpread;
        Result<Rhi::TextureHandle> made =
            device.createTexture({.width = width,
                                  .height = height,
                                  .format = tiles ? Rhi::RhiFormat::Rg16Float : Rhi::RhiFormat::Rgba16Float,
                                  // The outline and gizmos are drawn into the finished picture.
                                  .renderTarget = slot == Slot::PictureA || slot == Slot::PictureB,
                                  .storage = true,
                                  .tag = Memory::MemTag::Renderer,
                                  .name = name});
        if (!made)
        {
            return Unexpected<Error>{made.error()};
        }
        found.texture = *made;
        found.width = width;
        found.height = height;
    }
    if (!found.resource)
    {
        found.resource = graph.import(found.texture, found.state, name);
    }
    return {};
}

Result<void> CameraEffects::ensureConstants(Rhi::BufferHandle& buffer, std::size_t size)
{
    Rhi::IRhiDevice& device = m_device.device();
    if (!m_sampler.isSet())
    {
        Result<Rhi::SamplerHandle> sampler = device.createSampler(
            {.addressU = Rhi::SamplerAddress::Clamp, .addressV = Rhi::SamplerAddress::Clamp, .name = "Camera effects"});
        if (!sampler)
        {
            return Unexpected<Error>{sampler.error()};
        }
        m_sampler = *sampler;
    }
    if (!buffer.isSet())
    {
        Result<Rhi::BufferHandle> made = device.createBuffer({.size = size,
                                                              .memory = Rhi::RhiMemory::Upload,
                                                              .tag = Memory::MemTag::Renderer,
                                                              .name = "Camera effects constants"});
        if (!made)
        {
            return Unexpected<Error>{made.error()};
        }
        buffer = *made;
    }
    return {};
}

void CameraEffects::addStep(RenderGraph& graph, Step step)
{
    Rhi::IRhiDevice& device = m_device.device();
    const Image& first = image(step.out[0]);
    Shader::PushConstants push{};
    push.frameBuffer = first.width | (first.height << 16U);
    push.instanceBuffer = device.bindlessStorageIndex(first.texture, 0);
    push.instance = step.in[0].isSet() ? device.bindlessIndex(step.in[0]) : 0;
    push.userData = device.bindlessIndex(step.constants);
    std::vector<GraphAccess> accesses = std::move(step.reads);
    accesses.push_back({*first.resource, Rhi::ResourceState::ShaderWrite});
    if (step.out[1] != Slot::Count)
    {
        const Image& second = image(step.out[1]);
        push.instanceBuffer |= device.bindlessStorageIndex(second.texture, 0) << 16U;
        accesses.push_back({*second.resource, Rhi::ResourceState::ShaderWrite});
    }
    if (step.in[1].isSet())
    {
        push.instance |= device.bindlessIndex(step.in[1]) << 16U;
    }
    graph.addPass({.name = step.name,
                   .accesses = std::move(accesses),
                   .record =
                       [pipeline = m_pipelines.get(*m_entries.at(static_cast<std::size_t>(step.entry))), push,
                        width = first.width, height = first.height](Rhi::IRhiCommandList& list)
                   {
                       list.setPipeline(pipeline);
                       list.setPushConstants(push);
                       list.dispatch(groups(width), groups(height));
                   },
                   .small = true});
}

Result<CameraPicture> CameraEffects::addFocus(RenderGraph& graph, const CameraPicture& picture,
                                              const CameraEffectsView& view, Rhi::BufferHandle constants)
{
    using Rhi::ResourceState;
    const std::uint32_t width = (picture.width + 1) / 2;
    const std::uint32_t height = (picture.height + 1) / 2;
    for (const Slot slot : {Slot::Half, Slot::Behind, Slot::Front, Slot::BehindFilled, Slot::FrontFilled})
    {
        if (Result<void> made = ensure(graph, slot, width, height); !made)
        {
            return Unexpected<Error>{made.error()};
        }
    }
    const Slot target = otherPicture(picture.texture);
    if (Result<void> made = ensure(graph, target, picture.width, picture.height); !made)
    {
        return Unexpected<Error>{made.error()};
    }
    const auto read = [this](Slot slot)
    {
        return GraphAccess{*image(slot).resource, ResourceState::ShaderRead};
    };
    const GraphAccess color{picture.resource, ResourceState::ShaderRead};
    const GraphAccess depth{view.depth, ResourceState::ShaderRead};
    addStep(graph, {.entry = Entry::FocusHalf,
                    .name = "Depth of field half",
                    .reads = {color, depth},
                    .in = {picture.texture, {}},
                    .out = {Slot::Half, Slot::Count},
                    .constants = constants});
    addStep(graph, {.entry = Entry::FocusBlur,
                    .name = "Depth of field blur",
                    .reads = {read(Slot::Half)},
                    .in = {image(Slot::Half).texture, {}},
                    .out = {Slot::Behind, Slot::Front},
                    .constants = constants});
    addStep(graph, {.entry = Entry::FocusFill,
                    .name = "Depth of field fill",
                    .reads = {read(Slot::Behind), read(Slot::Front)},
                    .in = {image(Slot::Behind).texture, image(Slot::Front).texture},
                    .out = {Slot::BehindFilled, Slot::FrontFilled},
                    .constants = constants});
    addStep(graph, {.entry = Entry::FocusCombine,
                    .name = "Depth of field",
                    .reads = {color, depth, read(Slot::BehindFilled), read(Slot::FrontFilled)},
                    .in = {picture.texture, image(Slot::BehindFilled).texture},
                    .out = {target, Slot::Count},
                    .constants = constants});
    return CameraPicture{.resource = *image(target).resource,
                         .texture = image(target).texture,
                         .width = picture.width,
                         .height = picture.height};
}

Result<CameraPicture> CameraEffects::addMotionBlur(RenderGraph& graph, const CameraPicture& picture,
                                                   const CameraEffectsView& view, Rhi::BufferHandle constants,
                                                   std::uint32_t tile)
{
    using Rhi::ResourceState;
    const std::uint32_t across = (picture.width + tile - 1) / tile;
    const std::uint32_t down = (picture.height + tile - 1) / tile;
    const Slot target = otherPicture(picture.texture);
    Result<void> made = ensure(graph, Slot::Tiles, across, down);
    made = made ? ensure(graph, Slot::TilesSpread, across, down) : made;
    made = made ? ensure(graph, target, picture.width, picture.height) : made;
    if (!made)
    {
        return Unexpected<Error>{made.error()};
    }
    std::vector<GraphAccess> moving{{view.depth, ResourceState::ShaderRead}};
    if (view.motion)
    {
        moving.push_back({*view.motion, ResourceState::ShaderRead});
    }
    std::vector<GraphAccess> all = moving;
    all.push_back({picture.resource, ResourceState::ShaderRead});
    all.push_back({*image(Slot::TilesSpread).resource, ResourceState::ShaderRead});
    addStep(graph, {.entry = Entry::MotionTiles,
                    .name = "Motion blur tiles",
                    .reads = std::move(moving),
                    .in = {},
                    .out = {Slot::Tiles, Slot::Count},
                    .constants = constants});
    addStep(graph, {.entry = Entry::MotionSpread,
                    .name = "Motion blur spread",
                    .reads = {{*image(Slot::Tiles).resource, ResourceState::ShaderRead}},
                    .in = {image(Slot::Tiles).texture, {}},
                    .out = {Slot::TilesSpread, Slot::Count},
                    .constants = constants});
    addStep(graph, {.entry = Entry::MotionBlur,
                    .name = "Motion blur",
                    .reads = std::move(all),
                    .in = {picture.texture, image(Slot::TilesSpread).texture},
                    .out = {target, Slot::Count},
                    .constants = constants});
    return CameraPicture{.resource = *image(target).resource,
                         .texture = image(target).texture,
                         .width = picture.width,
                         .height = picture.height};
}

CameraPicture CameraEffects::addCamera(RenderGraph& graph, std::uint32_t frameSlot, const CameraPicture& picture,
                                       const CameraEffectsSettings& settings, const CameraEffectsView& view)
{
    const bool focusing = settings.focus && view.perspective;
    if ((!focusing && !settings.motionBlur) || !ready())
    {
        return picture;
    }
    Rhi::IRhiDevice& device = m_device.device();
    Rhi::BufferHandle& buffer = m_blurConstants.at(frameSlot);
    if (Result<void> made = ensureConstants(buffer, sizeof(Shader::CameraBlurConstants)); !made)
    {
        fail(made.error());
        return picture;
    }
    const auto height = static_cast<float>(picture.height);
    const float longest = std::max(c_longestSmear * height, 1.0F);
    const auto tile = static_cast<std::uint32_t>(std::ceil(longest * 0.5F)) + 1; // two tiles are a bit more than that
    Shader::CameraBlurConstants constants{};
    constants.size = sizeOf(picture);
    constants.reprojection = view.reprojection;
    if (focusing)
    {
        const float radius = settings.focus->blur * 0.01F * height;
        // Close to the lens the disc grows without end; twice the far one is enough to see what's meant.
        constants.focus = {settings.focus->distance, settings.focus->range * 0.5F, radius,
                           std::max(std::min(2.0F * radius, c_largestBlur * height), 1.0F)};
    }
    // The shutter's time over the frame's, so smears are as long at 30 frames a second as at 240; half to each side.
    constants.motionBlur = {settings.motionBlur
                                ? *settings.motionBlur * c_filmShutter / std::max(view.seconds, 1.0F / 1000.0F) * 0.5F
                                : 0.0F,
                            longest, static_cast<float>(tile), view.nearPlane};
    constants.depth = device.bindlessIndex(view.depthTexture);
    constants.motion = view.motion ? device.bindlessIndex(view.motionTexture) : 0;
    constants.linearSampler = device.bindlessIndex(m_sampler);
    CameraPicture result = picture;
    if (focusing)
    {
        Result<CameraPicture> focused = addFocus(graph, result, view, buffer);
        if (!focused)
        {
            fail(focused.error());
            return picture;
        }
        result = *focused;
        constants.front = device.bindlessIndex(image(Slot::FrontFilled).texture);
    }
    if (settings.motionBlur)
    {
        if (Result<CameraPicture> blurred = addMotionBlur(graph, result, view, buffer, tile); blurred)
        {
            result = *blurred;
        }
        else
        {
            fail(blurred.error());
        }
    }
    // This slot's last frame is done (beginFrame() waited for it), so its buffer can be rewritten.
    std::memcpy(device.mappedMemory(buffer).data(), &constants, sizeof(constants));
    return result;
}

CameraPicture CameraEffects::addLook(RenderGraph& graph, std::uint32_t frameSlot, const CameraPicture& picture,
                                     const CameraEffectsSettings& settings, std::optional<BloomInput>& bloom)
{
    if ((!settings.grading && !settings.lens) || !ready())
    {
        return picture;
    }
    Rhi::IRhiDevice& device = m_device.device();
    Rhi::BufferHandle& buffer = m_lookConstants.at(frameSlot);
    const Slot target = otherPicture(picture.texture);
    Result<void> made = ensureConstants(buffer, sizeof(Shader::LookConstants));
    made = made ? ensure(graph, target, picture.width, picture.height) : made;
    if (!made)
    {
        fail(made.error());
        return picture;
    }
    const GradingSettings grading = settings.grading.value_or(GradingSettings{});
    const LensSettings lens = settings.lens.value_or(LensSettings{});
    const Math::Vec3 balance = balanceOf(grading);
    Shader::LookConstants constants{};
    constants.size = sizeOf(picture);
    constants.balance = {balance.x, balance.y, balance.z, grading.contrast};
    constants.shadows = {grading.shadows.r, grading.shadows.g, grading.shadows.b, grading.saturation};
    constants.midtones = {grading.midtones.r, grading.midtones.g, grading.midtones.b, lens.vignette};
    constants.highlights = {grading.highlights.r, grading.highlights.g, grading.highlights.b,
                            lens.grain * c_grainStrength};
    // Grains as large on a 4K screen as on a 1080p one.
    const float grainSize = std::max(std::round(static_cast<float>(picture.height) / 1080.0F), 1.0F);
    constants.lens = {lens.fringing * c_fringingAtCorner, bloom ? bloom->intensity : 0.0F, grainSize, 0.0F};
    constants.glow = bloom ? device.bindlessIndex(bloom->texture) : 0;
    constants.linearSampler = device.bindlessIndex(m_sampler);
    constants.seed = m_frame++;
    std::memcpy(device.mappedMemory(buffer).data(), &constants, sizeof(constants));
    std::vector<GraphAccess> reads{{picture.resource, Rhi::ResourceState::ShaderRead}};
    if (bloom)
    {
        reads.push_back({bloom->glow, Rhi::ResourceState::ShaderRead});
    }
    addStep(graph, {.entry = Entry::Look,
                    .name = "Colour grading",
                    .reads = std::move(reads),
                    .in = {picture.texture, {}},
                    .out = {target, Slot::Count},
                    .constants = buffer});
    bloom.reset();
    return {.resource = *image(target).resource,
            .texture = image(target).texture,
            .width = picture.width,
            .height = picture.height};
}

void CameraEffects::endFrame(const RenderGraph& graph)
{
    for (Image& image : m_images)
    {
        if (image.resource)
        {
            image.state = graph.finalState(*image.resource);
            image.resource.reset();
        }
        else if (image.texture.isSet())
        {
            m_device.device().destroy(image.texture); // its effect is off
            image = {};
        }
    }
}
} // namespace Meow2::Renderer
