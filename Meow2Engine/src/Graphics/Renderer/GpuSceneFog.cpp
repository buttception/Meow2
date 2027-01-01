/// @file
/// @brief GpuScene's fog and light shafts (shaders/Fog.hlsl, docs/wiki/Fog.md).

#include <Meow2/Graphics/Renderer/GpuScene.h>
#include <Meow2/Graphics/Renderer/RenderDevice.h>
#include <Meow2/Scene/Environment.h>

#include <DirectXMath.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <tuple>
#include <utility>
#include <vector>

namespace Meow2::Renderer
{
namespace
{
/// @brief [numthreads] of both compute passes, both ways.
constexpr std::uint32_t c_groupSize = 8;

/// @brief Cells down the grid, whatever the picture's size: fog is soft, and its cost then doesn't grow with 4K.
constexpr std::uint32_t c_cellsHigh = 108;

/// @brief Fewest and most cells across.
constexpr float c_fewestWide = 16.0F;
constexpr float c_mostWide = 256.0F;

/// @brief A value in a range, or a fallback for one that isn't a number.
float within(float value, float low, float high, float fallback)
{
    return std::isfinite(value) ? std::clamp(value, low, high) : fallback;
}

/// @brief A colour with no negative or infinite parts.
Math::Color light(const Math::Color& color, float most)
{
    return {within(color.r, 0.0F, most, 0.0F), within(color.g, 0.0F, most, 0.0F), within(color.b, 0.0F, most, 0.0F),
            1.0F};
}

/// @brief Groups that cover `count` texels.
constexpr std::uint32_t groupsFor(std::uint32_t count)
{
    return (count + c_groupSize - 1) / c_groupSize;
}

/// @brief Notes how a point of the grid is found from its place on the screen and its depth (FogConstants): the
///        projection solved for the position, along the camera's axes.
void writeAxes(Shader::FogConstants& constants, const Math::Mat4& view, const Math::Mat4& projection)
{
    // clip = (x p11 + z p31 + p41, y p22 + z p32 + p42, .., z p34 + p44), and screen = clip.xy / clip.w.
    const Math::Vec3 right{view._11, view._21, view._31};
    const Math::Vec3 up{view._12, view._22, view._32};
    const Math::Vec3 forward{view._13, view._23, view._33};
    const auto mix = [&](float x, float y, float z)
    {
        return Shader::float4{right.x * x + up.x * y + forward.x * z, right.y * x + up.y * y + forward.y * z,
                              right.z * x + up.z * y + forward.z * z, 0.0F};
    };
    const float inverseX = 1.0F / projection._11;
    const float inverseY = 1.0F / projection._22;
    constants.origin = mix(-projection._41 * inverseX, -projection._42 * inverseY, 0.0F);
    constants.originX = mix(projection._44 * inverseX, 0.0F, 0.0F);
    constants.originY = mix(0.0F, projection._44 * inverseY, 0.0F);
    constants.direction = mix(-projection._31 * inverseX, -projection._32 * inverseY, 1.0F);
    constants.directionX = mix(projection._34 * inverseX, 0.0F, 0.0F);
    constants.directionY = mix(0.0F, projection._34 * inverseY, 0.0F);
}
} // namespace

FogSettings fogSettings(const Scene::Environment& environment)
{
    if (environment.mode == Scene::SceneMode::TwoD)
    {
        return {}; // everything is at one depth
    }
    const FogSettings defaults{};
    return {.enabled = environment.fog,
            .color = light(environment.fogColor, 1.0F),
            .glow = light(environment.fogGlow, 1000.0F),
            .density = within(environment.fogDensity, 0.0F, 100.0F, defaults.density),
            .height = within(environment.fogHeight, -1.0e6F, 1.0e6F, defaults.height),
            .falloff = within(environment.fogFalloff, 0.0F, 100.0F, defaults.falloff),
            .anisotropy = within(environment.fogAnisotropy, -0.9F, 0.9F, defaults.anisotropy),
            .sky = within(environment.fogSky, 0.0F, 1.0F, defaults.sky),
            .shafts = environment.lightShafts,
            .distance = within(environment.fogDistance, 1.0F, 1000.0F, defaults.distance)};
}

Result<void> GpuScene::createFogPipelines()
{
    if (!m_desc.fogShader.isValid())
    {
        return {};
    }
    FogPipelines made{};
    for (const auto& [pipeline, entry, name] : {std::tuple{&made.scatter, "csScatter", "Light the fog"},
                                                std::tuple{&made.integrate, "csIntegrate", "Sum up the fog"}})
    {
        Result<PipelineId> added =
            m_pipelines.add(ComputePipelineRequest{.shader = m_desc.fogShader, .entry = entry, .name = name});
        if (!added)
        {
            return Unexpected<Error>{added.error()};
        }
        *pipeline = *added;
    }
    Result<PipelineId> apply = m_pipelines.add(GraphicsPipelineRequest{.shader = m_desc.fogShader,
                                                                       .vertexEntry = "vsFullscreen",
                                                                       .pixelEntry = "psFog",
                                                                       .colorFormat = m_desc.colorFormat,
                                                                       .depthFormat = Rhi::RhiFormat::Unknown,
                                                                       .depthWrite = false,
                                                                       .blend = Rhi::BlendMode::Alpha,
                                                                       .name = "Fog"});
    if (!apply)
    {
        return Unexpected<Error>{apply.error()};
    }
    made.apply = *apply;
    Result<PipelineId> perSample = m_pipelines.add(GraphicsPipelineRequest{.shader = m_desc.fogShader,
                                                                           .options = {{"MULTISAMPLED", "1"}},
                                                                           .vertexEntry = "vsFullscreen",
                                                                           .pixelEntry = "psFog",
                                                                           .colorFormat = m_desc.colorFormat,
                                                                           .depthFormat = Rhi::RhiFormat::Unknown,
                                                                           .depthWrite = false,
                                                                           .blend = Rhi::BlendMode::Alpha,
                                                                           .multisampled = true,
                                                                           .name = "Fog (per sample)"});
    if (!perSample)
    {
        return Unexpected<Error>{perSample.error()};
    }
    made.applyPerSample = *perSample;
    m_fogPipelines = made;
    return {};
}

void GpuScene::destroyFog(Rhi::IRhiDevice& device, Fog& fog)
{
    for (const TrackedTexture& texture : {fog.cells[0], fog.cells[1], fog.integrated})
    {
        device.destroy(texture.texture); // deferred until the GPU is done with it
    }
    for (const Rhi::BufferHandle buffer : fog.constants)
    {
        device.destroy(buffer);
    }
    fog = {.view = fog.view};
}

bool GpuScene::ensureFog(Rhi::IRhiDevice& device, View& view, bool grid, std::uint32_t width)
{
    Fog& fog = view.fog;
    if (fog.width != (grid ? width : 0U)) // another shape of picture, or the grid isn't needed any more: tens of MB
    {
        destroyFog(device, fog);
        fog.width = grid ? width : 0U;
        fog.height = grid ? c_cellsHigh : 0U;
    }
    if (!ensureScreenSampler())
    {
        return false;
    }
    for (Rhi::BufferHandle& constants : fog.constants)
    {
        if (!constants.isSet())
        {
            Result<Rhi::BufferHandle> made = device.createBuffer({.size = sizeof(Shader::FogConstants),
                                                                  .memory = Rhi::RhiMemory::Upload,
                                                                  .tag = Memory::MemTag::Renderer,
                                                                  .name = "Fog constants"});
            if (!made)
            {
                return false;
            }
            constants = *made;
        }
    }
    if (!grid)
    {
        return true;
    }
    for (const auto& [texture, name] :
         {std::pair{&fog.cells[0], "Fog cells A"}, std::pair{&fog.cells[1], "Fog cells B"},
          std::pair{&fog.integrated, "Fog summed up"}})
    {
        if (!texture->texture.isSet())
        {
            Result<Rhi::TextureHandle> made = device.createTexture({.width = fog.width * MEOW2_FOG_TILES,
                                                                    .height = fog.height * MEOW2_FOG_TILES,
                                                                    .format = Rhi::RhiFormat::Rgba16Float,
                                                                    .storage = true,
                                                                    .tag = Memory::MemTag::Renderer,
                                                                    .name = name});
            if (!made)
            {
                return false;
            }
            *texture = {.texture = *made};
        }
    }
    return true;
}

void GpuScene::addFogPasses(View& view, RenderGraph& graph, std::uint32_t frameSlot, Rhi::TextureHandle color,
                            GraphResource colorResource, Rhi::TextureHandle depth, const Shader::PushConstants& push,
                            std::vector<GraphAccess> reads)
{
    using Rhi::ResourceState;
    Rhi::IRhiDevice& device = m_device.device();
    Fog& fog = view.fog;
    fog.frameGrid = false;
    const bool wanted = m_fogSettings.enabled && m_fogSettings.density > 0.0F && m_fogPipelines.has_value();
    if (!wanted)
    {
        if (fog.constants[0].isSet())
        {
            destroyFog(device, fog);
        }
        return;
    }
    if (m_override)
    {
        return; // debug views show one property of each surface, not the air in front of it
    }
    const Rhi::TextureInfo target = device.textureInfo(color);
    const float wide = static_cast<float>(c_cellsHigh) * static_cast<float>(target.width) /
                       static_cast<float>(std::max(target.height, 1U));
    const bool grid = m_fogSettings.shafts;
    if (!ensureFog(device, view, grid, static_cast<std::uint32_t>(std::clamp(wide, c_fewestWide, c_mostWide))))
    {
        return;
    }
    // Other settings fade in over the average, but the cells of a longer or shorter grid are elsewhere.
    fog.history = fog.history && fog.distance == m_fogSettings.distance;
    fog.distance = m_fogSettings.distance;
    fog.frameGrid = grid;
    fog.frameNumber = fog.history ? fog.frameNumber + 1 : 0;

    Shader::FogConstants constants{};
    writeAxes(constants, fog.view, view.projection);
    constants.origin.w = grid ? m_fogSettings.distance : 0.0F;
    constants.color = {m_fogSettings.color.r, m_fogSettings.color.g, m_fogSettings.color.b, m_fogSettings.density};
    constants.glow = {m_fogSettings.glow.r, m_fogSettings.glow.g, m_fogSettings.glow.b, m_fogSettings.anisotropy};
    // The golden ratio's multiples spread evenly however many of them are averaged; the first frame is the middle.
    const float turn = 0.5F + static_cast<float>(fog.frameNumber % 1024U) * 0.618034F;
    constants.shape = {m_fogSettings.height, m_fogSettings.falloff, m_fogSettings.sky, turn - std::floor(turn)};
    constants.linearSampler = device.bindlessIndex(m_screenSampler);
    if (grid)
    {
        constants.previous = view.previousRelative;
        constants.previousCamera = view.previousCamera;
        constants.previousForward = {fog.lastForward.x, fog.lastForward.y, fog.lastForward.z, 0.0F};
        constants.gridWidth = fog.width;
        constants.gridHeight = fog.height;
        constants.scattering = device.bindlessIndex(fog.cells[fog.current].texture);
        constants.history = fog.history ? device.bindlessIndex(fog.cells[1 - fog.current].texture) : 0;
        constants.integrated = device.bindlessIndex(fog.integrated.texture);
        constants.sceneDepth = device.bindlessIndex(depth);
    }
    fog.lastForward = {fog.view._13, fog.view._23, fog.view._33};
    std::memcpy(device.mappedMemory(fog.constants[frameSlot]).data(), &constants, sizeof(constants));
    // Tells what's drawn later where to find it (a heap index, exact as a float).
    const auto index = static_cast<float>(device.bindlessIndex(fog.constants[frameSlot]));
    std::memcpy(device.mappedMemory(view.frameBuffers[frameSlot]).data() +
                    offsetof(Shader::FrameConstants, cameraPosition) + offsetof(Shader::float4, w),
                &index, sizeof(index));

    Shader::PushConstants own = push;
    own.userData = device.bindlessIndex(fog.constants[frameSlot]);
    if (grid)
    {
        TrackedTexture& now = fog.cells[fog.current];
        TrackedTexture& before = fog.cells[1 - fog.current];
        now.resource = graph.import(now.texture, now.state, "Fog cells");
        fog.integrated.resource = graph.import(fog.integrated.texture, fog.integrated.state, "Fog summed up");
        reads.push_back({now.resource, ResourceState::ShaderWrite});
        reads.push_back({view.depthResource, ResourceState::ShaderRead});
        if (fog.history)
        {
            before.resource = graph.import(before.texture, before.state, "Last frame's fog cells");
            reads.push_back({before.resource, ResourceState::ShaderRead});
        }
        const auto addPass = [&](const char* name, PipelineId pipeline, const TrackedTexture& output,
                                 std::uint32_t width, std::uint32_t height, std::vector<GraphAccess> accesses)
        {
            Shader::PushConstants passPush = own;
            passPush.instanceBuffer = device.bindlessStorageIndex(output.texture);
            graph.addPass({.name = name,
                           .accesses = std::move(accesses),
                           .record =
                               [this, pipeline, passPush, width, height](Rhi::IRhiCommandList& list)
                           {
                               list.setPipeline(m_pipelines.get(pipeline));
                               list.setPushConstants(passPush);
                               list.dispatch(groupsFor(width), groupsFor(height));
                           },
                           .small = true});
        };
        addPass("Light the fog", m_fogPipelines->scatter, now, fog.width * MEOW2_FOG_TILES,
                fog.height * MEOW2_FOG_TILES, std::move(reads));
        addPass("Sum up the fog", m_fogPipelines->integrate, fog.integrated, fog.width, fog.height,
                {{now.resource, ResourceState::ShaderRead}, {fog.integrated.resource, ResourceState::ShaderWrite}});
    }
    // With several samples each gets the fog in front of its own surface, or edges would have a seam.
    const Multisampled& samples = view.multisampled;
    const bool perSample = samples.frame > 1;
    own.instanceBuffer = device.bindlessIndex(perSample ? samples.depth : depth);
    std::vector<GraphAccess> accesses{
        {colorResource, ResourceState::ColorTarget},
        {perSample ? samples.depthResource : view.depthResource, ResourceState::ShaderRead}};
    const PipelineId pipeline =
        perSample ? m_pipelines.variant(m_fogPipelines->applyPerSample, samples.frame) : m_fogPipelines->apply;
    addFogReads(view, accesses);
    graph.addPass({.name = "Fog",
                   .accesses = std::move(accesses),
                   .record =
                       [this, own, color, pipeline](Rhi::IRhiCommandList& list)
                   {
                       list.beginRendering(Rhi::RenderTargets{.color = color});
                       list.setPipeline(m_pipelines.get(pipeline));
                       list.setPushConstants(own);
                       list.draw(3);
                       list.endRendering();
                   },
                   .small = true});
}

void GpuScene::addFogReads(const View& view, std::vector<GraphAccess>& accesses)
{
    if (view.fog.frameGrid)
    {
        accesses.push_back({view.fog.integrated.resource, Rhi::ResourceState::ShaderRead});
    }
}

void GpuScene::endFog(Fog& fog, const RenderGraph& graph)
{
    if (fog.frameGrid)
    {
        TrackedTexture& now = fog.cells[fog.current];
        TrackedTexture& before = fog.cells[1 - fog.current];
        now.state = graph.finalState(now.resource);
        fog.integrated.state = graph.finalState(fog.integrated.resource);
        if (fog.history)
        {
            before.state = graph.finalState(before.resource);
        }
        fog.current = 1 - fog.current;
    }
    fog.history = fog.frameGrid; // a frame without it leaves a gap in the average
    fog.frameGrid = false;
}
} // namespace Meow2::Renderer
