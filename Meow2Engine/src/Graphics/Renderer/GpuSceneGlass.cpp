/// @file
/// @brief GpuScene's glass and liquids: surfaces that show what's behind them (docs/wiki/Rendering.md, Glass).

#include <Meow2/Graphics/Renderer/GpuScene.h>
#include <Meow2/Graphics/Renderer/RenderDevice.h>

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstring>
#include <utility>
#include <vector>

namespace Meow2::Renderer
{
namespace
{
/// @brief [numthreads] of csPictureBehind, both ways.
constexpr std::uint32_t c_groupSize = 8;

/// @brief Most levels of the picture behind glass: enough for the roughest at 1024 lines, whose blur spans them all.
constexpr std::uint32_t c_mostLevels = 11;

/// @brief The sides each list of MEOW2_DRAW_LIST_* leaves out.
constexpr std::array<Rhi::CullMode, MEOW2_DRAW_LIST_COUNT> c_culled{Rhi::CullMode::Back, Rhi::CullMode::Front,
                                                                    Rhi::CullMode::None};
} // namespace

Result<void> GpuScene::createGlassPipelines()
{
    // Glass writes depth and replaces the pixel (it already contains what's behind), so of one object's surfaces the
    // nearest shows, whatever order its triangles come in.
    GlassPipelines made{};
    for (std::uint32_t list = 0; list < MEOW2_DRAW_LIST_COUNT; ++list)
    {
        for (const bool motion : {false, true})
        {
            GraphicsPipelineRequest request{.shader = m_desc.shader,
                                            .vertexEntry = motion ? "vsGlass" : "vsBlend",
                                            .pixelEntry = motion ? "psGlassMotion" : "psGlass",
                                            .colorFormat = m_desc.colorFormat,
                                            .depthFormat = Rhi::RhiFormat::D32Float,
                                            .cull = c_culled[list],
                                            .multisampled = !motion, // the motion target is deferred shading's
                                            .name = motion ? "Draw glass (with motion)" : "Draw glass"};
            if (motion)
            {
                request.extraColorFormats[0] = Rhi::RhiFormat::Rg16Float; // the G-buffer's motion vectors
            }
            Result<PipelineId> pipeline = m_pipelines.add(request);
            if (!pipeline)
            {
                return Unexpected<Error>{pipeline.error()};
            }
            (motion ? made.motion : made.forward)[list] = *pipeline;
        }
    }
    // Every other blended surface over deferred lighting: as m_blendPipeline, with its motion where it can be seen.
    GraphicsPipelineRequest blend{.shader = m_desc.shader,
                                  .vertexEntry = "vsGlass",
                                  .pixelEntry = "psBlendMotion",
                                  .colorFormat = m_desc.colorFormat,
                                  .depthFormat = Rhi::RhiFormat::D32Float,
                                  .depthWrite = false,
                                  .cull = Rhi::CullMode::None,
                                  .blend = Rhi::BlendMode::Alpha,
                                  .name = "Draw blended instances (with motion)"};
    blend.extraColorFormats[0] = Rhi::RhiFormat::Rg16Float;
    Result<PipelineId> pipeline = m_pipelines.add(blend);
    if (!pipeline)
    {
        return Unexpected<Error>{pipeline.error()};
    }
    made.blendMotion = *pipeline;
    m_glassPipelines = made;
    return {};
}

void GpuScene::destroyGlass(Rhi::IRhiDevice& device, Glass& glass)
{
    device.destroy(glass.picture.texture); // deferred until the GPU is done with it
    glass = {};
}

std::vector<GpuScene::BlendDraw> GpuScene::blendDraws(const View& view) const
{
    std::vector<BlendDraw> draws;
    draws.reserve(view.blendOrder.size());
    for (const std::uint32_t slot : view.blendOrder)
    {
        if (slot >= m_instances.size() || (m_instances[slot].flags & MEOW2_INSTANCE_FREE) != 0)
        {
            continue;
        }
        const InstanceRecord& record = m_instances[slot];
        if (record.desc.mesh >= m_meshes.size() || record.desc.material >= m_materials.size())
        {
            continue;
        }
        BlendDraw draw{.slot = slot,
                       .indexCount = static_cast<std::uint32_t>(drawnMesh(record.desc.mesh).indices.size()),
                       .pipeline = view.frameDeferred ? m_glassPipelines->blendMotion : *m_blendPipeline,
                       .motion = view.frameDeferred};
        const MaterialDesc& material = m_materials[record.desc.material];
        // The pipeline is chosen now, not when the pass records: another view of this scene may be added with a
        // different override (or none) before the graph runs (the editor's debug views are for one viewport).
        if (m_override)
        {
            draw.pipeline = m_override->blend; // debug views show glass as any other blended surface
            draw.motion = false;
        }
        else if (material.transmission > 0.0F)
        {
            const std::uint32_t list = material.doubleSided                            ? MEOW2_DRAW_LIST_DOUBLE_SIDED
                                       : (record.flags & MEOW2_INSTANCE_MIRRORED) != 0 ? MEOW2_DRAW_LIST_MIRRORED
                                                                                       : MEOW2_DRAW_LIST_BACK;
            draw.glass = true;
            draw.pipeline = (draw.motion ? m_glassPipelines->motion : m_glassPipelines->forward)[list];
        }
        draw.pipeline = m_pipelines.variant(draw.pipeline, view.multisampled.frame);
        draws.push_back(draw);
    }
    return draws;
}

void GpuScene::addPictureBehindPass(View& view, RenderGraph& graph, std::uint32_t frameSlot, Rhi::TextureHandle color,
                                    GraphResource colorResource, Rhi::TextureHandle depth)
{
    using Rhi::ResourceState;
    Rhi::IRhiDevice& device = m_device.device();
    if (!m_screenSpacePipelines || !m_screenSpacePipelines->behind || !device.adapter().storageReads ||
        !ensureScreenSampler())
    {
        return;
    }
    Glass& glass = view.glass;
    const Rhi::TextureInfo target = device.textureInfo(color);
    if (!glass.picture.texture.isSet() || glass.width != target.width || glass.height != target.height)
    {
        device.destroy(glass.picture.texture);
        glass.picture = {};
        const auto all = static_cast<std::uint32_t>(std::bit_width(std::max(target.width, target.height)));
        Result<Rhi::TextureHandle> made = device.createTexture({.width = target.width,
                                                                .height = target.height,
                                                                .format = Rhi::RhiFormat::Rgba16Float,
                                                                .mipLevels = std::min(all, c_mostLevels),
                                                                .storage = true,
                                                                .tag = Memory::MemTag::Renderer,
                                                                .name = "Picture behind glass"});
        if (!made)
        {
            return; // out of GPU memory: glass shows the surroundings
        }
        glass.picture.texture = *made;
        glass.width = target.width;
        glass.height = target.height;
    }
    glass.frame = true;
    glass.picture.resource = graph.import(glass.picture.texture, glass.picture.state, "Picture behind glass");
    // Heap indices, exact as floats.
    std::byte* const constants = device.mappedMemory(view.frameBuffers[frameSlot]).data();
    const auto index = static_cast<float>(device.bindlessIndex(glass.picture.texture));
    const auto sampler = static_cast<float>(device.bindlessIndex(m_screenSampler));
    std::memcpy(constants + offsetof(Shader::FrameConstants, skyColor) + offsetof(Shader::float4, w), &index,
                sizeof(index));
    std::memcpy(constants + offsetof(Shader::FrameConstants, previousCameraPosition) + offsetof(Shader::float4, w),
                &sampler, sizeof(sampler));

    const std::uint32_t levels = device.textureInfo(glass.picture.texture).mipLevels;
    std::array<std::uint32_t, c_mostLevels> targets{};
    for (std::uint32_t level = 0; level < levels; ++level)
    {
        targets[level] = device.bindlessStorageIndex(glass.picture.texture, level);
    }
    Shader::PushConstants push{};
    push.frameBuffer = device.bindlessIndex(color);
    push.userData = device.bindlessIndex(depth);
    graph.addPass({.name = "Picture behind glass",
                   .accesses = {{colorResource, ResourceState::ShaderRead},
                                {view.depthResource, ResourceState::ShaderRead},
                                {glass.picture.resource, ResourceState::ShaderWrite}},
                   .record =
                       [this, push, targets, levels, picture = glass.picture.texture, width = target.width,
                        height = target.height](Rhi::IRhiCommandList& list)
                   {
                       list.setPipeline(m_pipelines.get(*m_screenSpacePipelines->behind));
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
                           list.dispatch((std::max(width >> level, 1U) + c_groupSize - 1) / c_groupSize,
                                         (std::max(height >> level, 1U) + c_groupSize - 1) / c_groupSize);
                       }
                   },
                   .small = true});
}
} // namespace Meow2::Renderer
