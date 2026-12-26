/// @file
/// @brief GpuScene's ambient occlusion and reflections worked out from the picture (shaders/ScreenSpace.hlsl,
///        docs/wiki/ScreenSpace.md).

#include <Meow2/Graphics/Renderer/GpuScene.h>
#include <Meow2/Graphics/Renderer/RenderDevice.h>
#include <Meow2/Scene/Environment.h>

#include <DirectXMath.h>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstring>
#include <tuple>
#include <utility>
#include <vector>

namespace Meow2::Renderer
{
namespace
{
/// @brief [numthreads] of every pass here, both ways.
constexpr std::uint32_t c_groupSize = 8;

/// @brief Levels of the nearest-depth pyramid: the last one's texels cover 64 pixels.
constexpr std::uint32_t c_pyramidLevels = 6;

/// @brief Most levels of the kept picture: the last one's texels cover 64 pixels, wider than any reflection's blur.
constexpr std::uint32_t c_mostPictureLevels = 7;

/// @brief Most levels of the traced reflections, enough for the widest blur's samples to touch (ScreenSpace.hlsl).
constexpr std::uint32_t c_mostTracedLevels = 6;

/// @brief How thick surfaces count as, in metres: a ray that passes farther behind one goes on.
constexpr float c_thickness = 0.3F;

/// @brief The brightest light kept for reflections, in the scene's units: the sun's disc is far brighter.
constexpr float c_brightest = 200.0F;

/// @brief Turns of the occlusion's pattern from frame to frame, as shares of its period (Jimenez et al. 2016).
constexpr std::array<float, 6> c_turns{60.0F / 360.0F,  300.0F / 360.0F, 180.0F / 360.0F,
                                       240.0F / 360.0F, 120.0F / 360.0F, 0.0F};

/// @brief And its shifts along the slices.
constexpr std::array<float, 4> c_shifts{0.0F, 0.5F, 0.25F, 0.75F};

/// @brief Groups that cover `count` texels.
constexpr std::uint32_t groupsFor(std::uint32_t count)
{
    return (count + c_groupSize - 1) / c_groupSize;
}

/// @brief A value in a range, or a fallback for one that isn't a number.
float within(float value, float low, float high, float fallback)
{
    return std::isfinite(value) ? std::clamp(value, low, high) : fallback;
}

/// @brief Forgets a texture, destroying it if it's there.
template <class Tracked>
void drop(Rhi::IRhiDevice& device, Tracked& tracked)
{
    device.destroy(tracked.texture);
    tracked = {};
}
} // namespace

ScreenSpaceSettings screenSpaceSettings(const Scene::Environment& environment)
{
    if (environment.mode == Scene::SceneMode::TwoD)
    {
        return {}; // sprites and tiles have no depth to work with
    }
    const ScreenSpaceSettings defaults{};
    return {.occlusion = environment.ambientOcclusion,
            .occlusionRadius = within(environment.occlusionRadius, 0.01F, 100.0F, defaults.occlusionRadius),
            .occlusionStrength = within(environment.occlusionStrength, 0.0F, 10.0F, defaults.occlusionStrength),
            .reflections = environment.screenReflections,
            .reflectionRoughness = within(environment.reflectionRoughness, 0.0F, 1.0F, defaults.reflectionRoughness)};
}

Result<void> GpuScene::createScreenSpacePipelines()
{
    if (!m_desc.screenSpaceShader.isValid())
    {
        return {};
    }
    const auto add = [this](PipelineId& out, const char* entry, const char* name) -> Result<void>
    {
        Result<PipelineId> pipeline =
            m_pipelines.add(ComputePipelineRequest{.shader = m_desc.screenSpaceShader, .entry = entry, .name = name});
        if (!pipeline)
        {
            return Unexpected<Error>{pipeline.error()};
        }
        out = *pipeline;
        return {};
    };
    ScreenSpacePipelines made{};
    if (Result<void> added = add(made.occlusion, "csOcclusion", "Ambient occlusion"); !added)
    {
        return added;
    }
    if (Result<void> added = add(made.smoothOcclusion, "csSmoothOcclusion", "Smooth occlusion"); !added)
    {
        return added;
    }
    if (m_device.device().adapter().storageReads)
    {
        for (const auto& [pipeline, entry, name] :
             {std::tuple{&made.nearest, "csNearestDepth", "Nearest depth"},
              std::tuple{&made.reflect, "csReflect", "Reflections"},
              std::tuple{&made.shrink, "csShrinkReflections", "Shrink reflections"},
              std::tuple{&made.blur, "csBlurReflections", "Blur reflections"},
              std::tuple{&made.keep, "csKeepPicture", "Keep picture"},
              std::tuple{&made.behind, "csPictureBehind", "Picture behind glass"}})
        {
            if (Result<void> added = add(pipeline->emplace(), entry, name); !added)
            {
                return added;
            }
        }
    }
    m_screenSpacePipelines = made;
    return {};
}

bool GpuScene::screenReflectionsSupported() const
{
    // Asked each time: a backend switch can bring a device that can't.
    return m_screenSpacePipelines && m_screenSpacePipelines->reflect && m_device.device().adapter().storageReads;
}

void GpuScene::destroyScreenSpace(Rhi::IRhiDevice& device, ScreenSpace& screen)
{
    for (TrackedTexture* texture : {&screen.roughOcclusion, &screen.occlusion, &screen.depthPyramid, &screen.traced,
                                    &screen.widths, &screen.reflections, &screen.picture})
    {
        device.destroy(texture->texture); // deferred until the GPU is done with it
    }
    for (const Rhi::BufferHandle buffer : screen.constants)
    {
        device.destroy(buffer);
    }
    screen = {};
}

bool GpuScene::ensureScreenSampler()
{
    if (!m_screenSampler.isSet())
    {
        Result<Rhi::SamplerHandle> made = m_device.device().createSampler({.filter = Rhi::SamplerFilter::Linear,
                                                                           .addressU = Rhi::SamplerAddress::Clamp,
                                                                           .addressV = Rhi::SamplerAddress::Clamp,
                                                                           .name = "Kept picture"});
        if (!made)
        {
            return false;
        }
        m_screenSampler = *made;
    }
    return true;
}

bool GpuScene::ensureScreenSpace(Rhi::IRhiDevice& device, View& view, bool occlusion, bool reflections)
{
    ScreenSpace& screen = view.screen;
    if (screen.width != view.gBufferWidth || screen.height != view.gBufferHeight || (!occlusion && !reflections))
    {
        destroyScreenSpace(device, screen);
        screen.width = view.gBufferWidth;
        screen.height = view.gBufferHeight;
    }
    // Dozens of megabytes at 4K: not kept for a setting that's off.
    if (!occlusion)
    {
        drop(device, screen.roughOcclusion);
        drop(device, screen.occlusion);
    }
    if (!reflections)
    {
        drop(device, screen.depthPyramid);
        drop(device, screen.traced);
        drop(device, screen.widths);
        drop(device, screen.reflections);
        drop(device, screen.picture);
        screen.history = false;
    }
    if (!occlusion && !reflections)
    {
        return false;
    }
    if (!ensureScreenSampler())
    {
        return false;
    }
    for (Rhi::BufferHandle& constants : screen.constants)
    {
        if (!constants.isSet())
        {
            Result<Rhi::BufferHandle> made = device.createBuffer({.size = sizeof(Shader::ScreenSpaceConstants),
                                                                  .memory = Rhi::RhiMemory::Upload,
                                                                  .tag = Memory::MemTag::Renderer,
                                                                  .name = "Screen-space constants"});
            if (!made)
            {
                return false;
            }
            constants = *made;
        }
    }
    const auto texture = [&device](TrackedTexture& out, std::uint32_t width, std::uint32_t height,
                                   Rhi::RhiFormat format, std::uint32_t levels, const char* name)
    {
        if (!out.texture.isSet())
        {
            Result<Rhi::TextureHandle> made = device.createTexture({.width = width,
                                                                    .height = height,
                                                                    .format = format,
                                                                    .mipLevels = levels,
                                                                    .storage = true,
                                                                    .tag = Memory::MemTag::Renderer,
                                                                    .name = name});
            out = {.texture = made ? *made : Rhi::TextureHandle{}};
        }
        return out.texture.isSet();
    };
    const std::uint32_t width = screen.width;
    const std::uint32_t height = screen.height;
    if (occlusion && (!texture(screen.roughOcclusion, (width + 1) / 2, (height + 1) / 2, Rhi::RhiFormat::R8Unorm, 1,
                               "Rough occlusion") ||
                      !texture(screen.occlusion, width, height, Rhi::RhiFormat::R8Unorm, 1, "Ambient occlusion")))
    {
        return false;
    }
    if (reflections)
    {
        // Rounded up so that each level is exactly half the one before, and a pixel's texel is just a shift away.
        constexpr std::uint32_t c_covers = 1U << c_pyramidLevels;
        const auto pyramidSize = [](std::uint32_t pixels)
        {
            return (pixels + c_covers - 1) / c_covers * c_covers / 2;
        };
        const auto allLevels = static_cast<std::uint32_t>(std::bit_width(std::max(width, height)));
        const std::uint32_t levels = std::min(allLevels, c_mostPictureLevels);
        const std::uint32_t tracedLevels = std::min(allLevels, c_mostTracedLevels);
        if (!texture(screen.depthPyramid, pyramidSize(width), pyramidSize(height), Rhi::RhiFormat::R32Float,
                     c_pyramidLevels, "Nearest depth") ||
            !texture(screen.traced, width, height, Rhi::RhiFormat::Rgba16Float, tracedLevels, "Traced reflections") ||
            !texture(screen.widths, width, height, Rhi::RhiFormat::Rg16Float, tracedLevels, "Reflection widths") ||
            !texture(screen.reflections, width, height, Rhi::RhiFormat::Rgba16Float, 1, "Reflections") ||
            !texture(screen.picture, width, height, Rhi::RhiFormat::Rgba16Float, levels, "Kept picture"))
        {
            return false;
        }
    }
    return true;
}

void GpuScene::addScreenSpacePasses(View& view, RenderGraph& graph, std::uint32_t frameSlot,
                                    Shader::DeferredInputs& inputs, std::vector<GraphAccess>& results)
{
    using namespace DirectX;
    using Rhi::ResourceState;
    Rhi::IRhiDevice& device = m_device.device();
    ScreenSpace& screen = view.screen;
    const bool occlusion = m_screenSpaceSettings.occlusion && m_screenSpaceSettings.occlusionStrength > 0.0F &&
                           m_screenSpacePipelines.has_value();
    const bool reflections = m_screenSpaceSettings.reflections && screenReflectionsSupported();
    screen.frameOcclusion = false;
    screen.frameReflections = false;
    if (!ensureScreenSpace(device, view, occlusion, reflections))
    {
        return;
    }
    screen.frameOcclusion = occlusion;
    screen.frameReflections = reflections;

    Shader::ScreenSpaceConstants constants{};
    const XMMATRIX inverse = XMMatrixInverse(nullptr, XMLoadFloat4x4(&view.drawnRelative));
    constants.viewProjection = view.drawnRelative;
    XMStoreFloat4x4(&constants.inverseViewProjection, inverse);
    const auto width = static_cast<float>(screen.width);
    const auto height = static_cast<float>(screen.height);
    constants.size = {width, height, 1.0F / width, 1.0F / height};
    const XMVECTOR middle = XMVector3TransformCoord(XMVectorSet(0.0F, 0.0F, 0.5F, 0.0F), inverse);
    const auto axis = [&](float x, float y)
    {
        Math::Vec4 out;
        const XMVECTOR point = XMVector3TransformCoord(XMVectorSet(x, y, 0.5F, 0.0F), inverse);
        XMStoreFloat4(&out, XMVector3Normalize(XMVectorSubtract(point, middle)));
        return out;
    };
    constants.right = axis(1.0F, 0.0F);
    constants.up = axis(0.0F, 1.0F);
    // depth = (z * m33 + m43) / (z * m34 + m44), solved for z: it holds for perspective and orthographic cameras.
    const Math::Mat4& projection = view.projection;
    constants.depthToView = {projection._43, projection._44, projection._34, projection._33};
    constants.scale = {std::abs(projection._22) * height * 0.5F, projection._34, projection._44, 0.0F};
    // A pattern that turns every frame only helps where frames are averaged; without that it would flicker.
    const std::uint32_t turn = view.jittered ? ++screen.frameNumber : 0U;
    constants.occlusion = {m_screenSpaceSettings.occlusionRadius, m_screenSpaceSettings.occlusionStrength,
                           view.jittered ? c_turns[turn % c_turns.size()] : 0.0F,
                           view.jittered ? c_shifts[turn / c_turns.size() % c_shifts.size()] : 0.0F};
    constants.reflection = {m_screenSpaceSettings.reflectionRoughness, c_thickness,
                            1.0F / std::max(m_lighting.exposure, 1e-6F), c_brightest};
    constants.depth = inputs.depth;
    constants.albedo = inputs.albedo;
    constants.normal = inputs.normal;
    constants.material = inputs.material;
    constants.emissive = inputs.emissive;
    constants.motion = device.bindlessIndex(view.gBuffer[4]);
    constants.linearSampler = device.bindlessIndex(m_screenSampler);
    if (occlusion)
    {
        constants.roughOcclusion = device.bindlessIndex(screen.roughOcclusion.texture);
    }
    if (reflections)
    {
        const Rhi::TextureInfo pyramid = device.textureInfo(screen.depthPyramid.texture);
        constants.depthPyramid = device.bindlessIndex(screen.depthPyramid.texture);
        constants.pyramidLevels = c_pyramidLevels;
        constants.pyramidWidth = pyramid.width;
        constants.pyramidHeight = pyramid.height;
        constants.picture = device.bindlessIndex(screen.picture.texture);
        constants.pictureLevels = device.textureInfo(screen.picture.texture).mipLevels;
        constants.tracedReflections = device.bindlessIndex(screen.traced.texture);
        constants.reflectionWidths = device.bindlessIndex(screen.widths.texture);
    }
    std::memcpy(device.mappedMemory(screen.constants[frameSlot]).data(), &constants, sizeof(constants));

    Shader::PushConstants push{};
    push.userData = device.bindlessIndex(screen.constants[frameSlot]);
    const auto addPass = [&](const char* name, PipelineId pipeline, Rhi::TextureHandle output, std::uint32_t wide,
                             std::uint32_t high, std::vector<GraphAccess> accesses)
    {
        Shader::PushConstants own = push;
        own.instanceBuffer = device.bindlessStorageIndex(output);
        graph.addPass({.name = name,
                       .accesses = std::move(accesses),
                       .record =
                           [this, pipeline, own, wide, high](Rhi::IRhiCommandList& list)
                       {
                           list.setPipeline(m_pipelines.get(pipeline));
                           list.setPushConstants(own);
                           list.dispatch(groupsFor(wide), groupsFor(high));
                       },
                       .small = true});
    };
    const GraphAccess readDepth{view.depthResource, ResourceState::ShaderRead};
    const GraphAccess readNormals{view.gBufferResources[1], ResourceState::ShaderRead};
    if (occlusion)
    {
        TrackedTexture& rough = screen.roughOcclusion;
        rough.resource = graph.import(rough.texture, rough.state, "Rough occlusion");
        screen.occlusion.resource = graph.import(screen.occlusion.texture, screen.occlusion.state, "Ambient occlusion");
        addPass("Ambient occlusion", m_screenSpacePipelines->occlusion, rough.texture, (screen.width + 1) / 2,
                (screen.height + 1) / 2, {readDepth, readNormals, {rough.resource, ResourceState::ShaderWrite}});
        addPass("Smooth occlusion", m_screenSpacePipelines->smoothOcclusion, screen.occlusion.texture, screen.width,
                screen.height,
                {readDepth,
                 readNormals,
                 {rough.resource, ResourceState::ShaderRead},
                 {screen.occlusion.resource, ResourceState::ShaderWrite}});
        inputs.occlusion = device.bindlessIndex(screen.occlusion.texture);
        results.push_back({screen.occlusion.resource, ResourceState::ShaderRead});
    }
    if (!reflections)
    {
        return;
    }
    screen.picture.resource = graph.import(screen.picture.texture, screen.picture.state, "Kept picture");
    screen.depthPyramid.resource =
        graph.import(screen.depthPyramid.texture, screen.depthPyramid.state, "Nearest depth");
    screen.traced.resource = graph.import(screen.traced.texture, screen.traced.state, "Traced reflections");
    screen.widths.resource = graph.import(screen.widths.texture, screen.widths.state, "Reflection widths");
    screen.reflections.resource = graph.import(screen.reflections.texture, screen.reflections.state, "Reflections");
    if (!screen.history)
    {
        return; // the first frame has no picture to reflect: the sky and the bounced light, as without reflections
    }
    std::array<std::uint32_t, c_pyramidLevels> levels{};
    for (std::uint32_t level = 0; level < c_pyramidLevels; ++level)
    {
        levels[level] = device.bindlessStorageIndex(screen.depthPyramid.texture, level);
    }
    graph.addPass({.name = "Nearest depth",
                   .accesses = {readDepth, {screen.depthPyramid.resource, ResourceState::ShaderWrite}},
                   .record =
                       [this, push, levels, pyramid = screen.depthPyramid.texture, wide = constants.pyramidWidth,
                        high = constants.pyramidHeight](Rhi::IRhiCommandList& list)
                   {
                       list.setPipeline(m_pipelines.get(*m_screenSpacePipelines->nearest));
                       for (std::uint32_t level = 0; level < c_pyramidLevels; ++level)
                       {
                           Shader::PushConstants own = push;
                           own.instance = level;
                           own.instanceBuffer = levels[level];
                           if (level > 0) // each level reads the one before
                           {
                               own.frameBuffer = levels[level - 1];
                               list.barrier(pyramid, ResourceState::ShaderWrite, ResourceState::ShaderWrite);
                           }
                           list.setPushConstants(own);
                           list.dispatch(groupsFor(wide >> level), groupsFor(high >> level));
                       }
                   },
                   .small = true});
    std::vector<GraphAccess> accesses{readDepth,
                                      {screen.depthPyramid.resource, ResourceState::ShaderRead},
                                      {screen.picture.resource, ResourceState::ShaderRead},
                                      {screen.traced.resource, ResourceState::ShaderWrite},
                                      {screen.widths.resource, ResourceState::ShaderWrite}};
    std::vector<GraphAccess> blurAccesses{readDepth,
                                          {screen.traced.resource, ResourceState::ShaderRead},
                                          {screen.widths.resource, ResourceState::ShaderRead},
                                          {screen.reflections.resource, ResourceState::ShaderWrite}};
    for (const GraphResource resource : view.gBufferResources)
    {
        accesses.push_back({resource, ResourceState::ShaderRead});
        blurAccesses.push_back({resource, ResourceState::ShaderRead});
    }
    // The passes write the light and its widths together: two heap indices of 16 bits in one constant.
    const std::uint32_t tracedLevels = device.textureInfo(screen.traced.texture).mipLevels;
    std::array<std::uint32_t, c_mostTracedLevels> pairs{};
    for (std::uint32_t level = 0; level < tracedLevels; ++level)
    {
        pairs[level] = device.bindlessStorageIndex(screen.traced.texture, level) |
                       device.bindlessStorageIndex(screen.widths.texture, level) << 16U;
    }
    graph.addPass({.name = "Reflections",
                   .accesses = std::move(accesses),
                   .record =
                       [this, push, pairs, tracedLevels, traced = screen.traced.texture, widths = screen.widths.texture,
                        wide = screen.width, high = screen.height](Rhi::IRhiCommandList& list)
                   {
                       list.setPipeline(m_pipelines.get(*m_screenSpacePipelines->reflect));
                       for (std::uint32_t level = 0; level < tracedLevels; ++level)
                       {
                           Shader::PushConstants own = push;
                           own.instance = level;
                           own.instanceBuffer = pairs[level];
                           if (level > 0) // each level reads the one before
                           {
                               own.frameBuffer = pairs[level - 1];
                               list.barrier(traced, ResourceState::ShaderWrite, ResourceState::ShaderWrite);
                               list.barrier(widths, ResourceState::ShaderWrite, ResourceState::ShaderWrite);
                           }
                           if (level == 1)
                           {
                               list.setPipeline(m_pipelines.get(*m_screenSpacePipelines->shrink));
                           }
                           list.setPushConstants(own);
                           list.dispatch(groupsFor(std::max(wide >> level, 1U)),
                                         groupsFor(std::max(high >> level, 1U)));
                       }
                   },
                   .small = true});
    addPass("Blur reflections", *m_screenSpacePipelines->blur, screen.reflections.texture, screen.width, screen.height,
            std::move(blurAccesses));
    inputs.reflections = device.bindlessIndex(screen.reflections.texture);
    results.push_back({screen.reflections.resource, ResourceState::ShaderRead});
}

void GpuScene::addKeepPicturePass(View& view, RenderGraph& graph, std::uint32_t frameSlot, Rhi::TextureHandle color,
                                  GraphResource colorResource)
{
    using Rhi::ResourceState;
    ScreenSpace& screen = view.screen;
    if (!screen.frameReflections)
    {
        return;
    }
    Rhi::IRhiDevice& device = m_device.device();
    const std::uint32_t levels = device.textureInfo(screen.picture.texture).mipLevels;
    std::array<std::uint32_t, c_mostPictureLevels> targets{};
    for (std::uint32_t level = 0; level < levels; ++level)
    {
        targets[level] = device.bindlessStorageIndex(screen.picture.texture, level);
    }
    Shader::PushConstants push{};
    push.userData = device.bindlessIndex(screen.constants[frameSlot]);
    push.frameBuffer = device.bindlessIndex(color);
    graph.addPass({.name = "Keep picture",
                   .accesses = {{colorResource, ResourceState::ShaderRead},
                                {screen.picture.resource, ResourceState::ShaderWrite}},
                   .record =
                       [this, push, targets, levels, picture = screen.picture.texture, width = screen.width,
                        height = screen.height](Rhi::IRhiCommandList& list)
                   {
                       list.setPipeline(m_pipelines.get(*m_screenSpacePipelines->keep));
                       for (std::uint32_t level = 0; level < levels; ++level)
                       {
                           Shader::PushConstants own = push;
                           own.instance = level;
                           own.instanceBuffer = targets[level];
                           if (level > 0) // each level reads the one before
                           {
                               own.frameBuffer = targets[level - 1];
                               list.barrier(picture, ResourceState::ShaderWrite, ResourceState::ShaderWrite);
                           }
                           list.setPushConstants(own);
                           list.dispatch(groupsFor(std::max(width >> level, 1U)),
                                         groupsFor(std::max(height >> level, 1U)));
                       }
                   },
                   .small = true});
}

void GpuScene::endScreenSpace(ScreenSpace& screen, const RenderGraph& graph)
{
    if (screen.frameOcclusion)
    {
        screen.roughOcclusion.state = graph.finalState(screen.roughOcclusion.resource);
        screen.occlusion.state = graph.finalState(screen.occlusion.resource);
    }
    if (screen.frameReflections)
    {
        for (TrackedTexture* texture :
             {&screen.depthPyramid, &screen.traced, &screen.widths, &screen.reflections, &screen.picture})
        {
            texture->state = graph.finalState(texture->resource);
        }
    }
    screen.history = screen.frameReflections; // a frame without them kept no picture
    screen.frameOcclusion = false;
    screen.frameReflections = false;
}
} // namespace Meow2::Renderer
