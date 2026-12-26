/// @file
/// @brief GpuScene's occlusion culling: the camera's cull records, the depth pyramid and the passes of both phases
///        (shaders/Occlusion.hlsli, docs/wiki/Occlusion.md).

#include "Meow2/Graphics/Renderer/GpuScene.h"
#include "Meow2/Graphics/Renderer/RenderDevice.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cstring>
#include <utility>

namespace Meow2::Renderer
{
namespace
{
constexpr std::uint32_t c_cullGroupSize = 64;   // [numthreads] of csCull
constexpr std::uint32_t c_pyramidGroupSize = 8; // and of csBuild, both ways
} // namespace

void GpuScene::setOcclusionCulling(OcclusionCulling mode, ViewId viewId)
{
    view(viewId).occlusion.mode = m_pyramidPipeline ? mode : OcclusionCulling::Off;
}

OcclusionStats GpuScene::occlusionStats(ViewId viewId) const
{
    return view(viewId).occlusion.stats;
}

void GpuScene::destroyOcclusion(Rhi::IRhiDevice& device, Occlusion& occlusion)
{
    device.destroy(occlusion.pyramid);
    device.destroy(occlusion.hidden);
    const OcclusionCulling mode = occlusion.mode;
    occlusion = {};
    occlusion.mode = mode; // the choice stays
}

bool GpuScene::ensureOcclusion(Rhi::IRhiDevice& device, Occlusion& occlusion, Rhi::TextureHandle depth)
{
    if (device.bindlessIndex(depth) == Rhi::c_invalidBindlessIndex)
    {
        return false; // a depth target shaders can't read
    }
    if (!occlusion.hidden.isSet())
    {
        Result<Rhi::BufferHandle> hidden =
            device.createBuffer({.size = std::uint64_t{m_desc.instanceCapacity} * sizeof(std::uint32_t),
                                 .memory = Rhi::RhiMemory::GpuOnly,
                                 .tag = Memory::MemTag::Renderer,
                                 .name = "Hidden instances"});
        if (!hidden)
        {
            return false;
        }
        occlusion.hidden = *hidden;
        occlusion.hiddenState = Rhi::ResourceState::Undefined;
    }
    const Rhi::TextureInfo info = device.textureInfo(depth);
    if (occlusion.pyramid.isSet() && occlusion.depthWidth == info.width && occlusion.depthHeight == info.height)
    {
        return true;
    }
    device.destroy(occlusion.pyramid); // deferred until the GPU is done with it
    occlusion.pyramid = {};
    occlusion.filled = false;
    const std::uint32_t width = std::bit_floor(std::max(info.width, 1U));
    const std::uint32_t height = std::bit_floor(std::max(info.height, 1U));
    // Down to where the shorter side is one texel. All levels together are less than 4/3 of the first.
    const auto levels = static_cast<std::uint32_t>(std::bit_width(std::min(width, height)));
    std::uint64_t texels = 0;
    for (std::uint32_t level = 0; level < levels; ++level)
    {
        texels += std::uint64_t{width >> level} * (height >> level);
    }
    Result<Rhi::BufferHandle> pyramid = device.createBuffer({.size = texels * sizeof(float),
                                                             .memory = Rhi::RhiMemory::GpuOnly,
                                                             .tag = Memory::MemTag::Renderer,
                                                             .name = "Depth pyramid"});
    if (!pyramid)
    {
        return false;
    }
    occlusion.pyramid = *pyramid;
    occlusion.pyramidState = Rhi::ResourceState::Undefined;
    occlusion.depthWidth = info.width;
    occlusion.depthHeight = info.height;
    occlusion.width = width;
    occlusion.height = height;
    occlusion.levels = levels;
    return true;
}

void GpuScene::beginOcclusion(View& view, RenderGraph& graph, std::uint32_t frameSlot, Rhi::TextureHandle depth)
{
    Rhi::IRhiDevice& device = m_device.device();
    Occlusion& occlusion = view.occlusion;
    occlusion.frame =
        occlusion.mode != OcclusionCulling::Off && !m_instances.empty() && ensureOcclusion(device, occlusion, depth);
    occlusion.second = occlusion.frame && occlusion.mode == OcclusionCulling::On;
    occlusion.listsForAll = false;

    // The camera's records: the same but for which instances, which lists, and which depth they test against.
    std::array<Shader::CullConstants, MEOW2_CULL_RECORD_COUNT> records{};
    records.fill(view.cull);
    if (occlusion.frame)
    {
        occlusion.pyramidResource = graph.import(occlusion.pyramid, occlusion.pyramidState, "Depth pyramid");
        occlusion.hiddenResource = graph.import(occlusion.hidden, occlusion.hiddenState, "Hidden instances");
        for (Shader::CullConstants& record : records)
        {
            record.pyramidBuffer = device.bindlessIndex(occlusion.pyramid);
            record.pyramidWidth = occlusion.width;
            record.pyramidHeight = occlusion.height;
            record.pyramidLevels = occlusion.levels;
            record.hiddenBuffer = device.bindlessStorageIndex(occlusion.hidden);
        }
        Shader::CullConstants& first = records[MEOW2_CULL_RECORD_FIRST];
        first.occlusionViewProjection = occlusion.relative;
        first.occlusionCamera = occlusion.camera;
        first.flags |= MEOW2_CULL_COUNT | (occlusion.filled ? MEOW2_CULL_TEST_DEPTH : 0U) |
                       (occlusion.second ? MEOW2_CULL_REMEMBER : 0U);
        Shader::CullConstants& second = records[MEOW2_CULL_RECORD_SECOND];
        second.occlusionViewProjection = view.drawnRelative; // the pyramid is this frame's by then
        second.occlusionCamera = view.camera;
        second.flags |= MEOW2_CULL_TEST_DEPTH | MEOW2_CULL_RETRY;
        second.listBase = MEOW2_DRAW_LIST_SLOTS;
    }
    std::memcpy(device.mappedMemory(view.cullBuffers[frameSlot]).data(), records.data(), sizeof(records));
}

void GpuScene::endOcclusion(View& view, const RenderGraph& graph)
{
    Occlusion& occlusion = view.occlusion;
    if (!occlusion.frame)
    {
        occlusion.stats = {};
        return;
    }
    occlusion.pyramidState = graph.finalState(occlusion.pyramidResource);
    occlusion.hiddenState = graph.finalState(occlusion.hiddenResource);
    if (occlusion.second)
    {
        occlusion.filled = true;
        occlusion.relative = view.drawnRelative;
        occlusion.camera = view.camera;
    }
}

void GpuScene::addCullPasses(View& view, RenderGraph& graph, std::uint32_t frameSlot, std::uint32_t record, bool debug)
{
    using Rhi::ResourceState;
    const View* const v = &view; // for the passes' lambdas: views live behind unique_ptrs, so the address is stable
    const bool meshlets = view.frameUsesMeshlets;
    const bool occluding = view.occlusion.frame;
    const bool second = record == MEOW2_CULL_RECORD_SECOND;
    const char* const suffix = second ? " (second)" : (record == MEOW2_CULL_RECORD_ALL ? " (all)" : "");
    if (!second) // the first phase's clear also covers the second's lists, which its task shaders start to fill
    {
        graph.addPass({.name = std::string{"Clear draw count"} + suffix,
                       .accesses = {{view.countResource, ResourceState::CopyTarget}},
                       .record = [v](Rhi::IRhiCommandList& list) { list.fillBuffer(v->countBuffer, 0); },
                       .small = true,
                       .debug = debug});
        if (meshlets || occluding)
        {
            graph.addPass({.name = std::string{"Clear meshlet counts"} + suffix,
                           .accesses = {{view.taskCountResource, ResourceState::CopyTarget}},
                           .record = [v](Rhi::IRhiCommandList& list) { list.fillBuffer(v->taskCountBuffer, 0); },
                           .small = true,
                           .debug = debug});
        }
    }
    std::vector<GraphAccess> accesses = instanceReads();
    accesses.push_back({view.countResource, ResourceState::ShaderWrite});
    accesses.push_back({view.drawResource, ResourceState::ShaderWrite});
    if (meshlets)
    {
        accesses.push_back({view.taskResource, ResourceState::ShaderWrite});
    }
    if (meshlets || occluding)
    {
        accesses.push_back({view.taskCountResource, ResourceState::ShaderWrite});
    }
    if (occluding && record != MEOW2_CULL_RECORD_ALL)
    {
        accesses.push_back({view.occlusion.pyramidResource, ResourceState::ShaderRead});
        accesses.push_back({view.occlusion.hiddenResource, ResourceState::ShaderWrite});
    }
    Shader::PushConstants push{};
    push.userData = m_device.device().bindlessIndex(view.cullBuffers[frameSlot]);
    push.instance = record;
    const auto slotCount = static_cast<std::uint32_t>(m_instances.size());
    graph.addPass({.name = std::string{"Cull instances"} + suffix,
                   .accesses = std::move(accesses),
                   .record =
                       [this, push, slotCount](Rhi::IRhiCommandList& list)
                   {
                       if (slotCount == 0)
                       {
                           return; // an empty scene, or one of UI and sprites only: D3D12 warns about no groups
                       }
                       list.setPipeline(m_pipelines.get(*m_cullPipeline));
                       list.setPushConstants(push);
                       list.dispatch((slotCount + c_cullGroupSize - 1) / c_cullGroupSize);
                   },
                   .small = true,
                   .debug = debug});
    if (meshlets)
    {
        graph.addPass({.name = std::string{"Task arguments"} + suffix,
                       .accesses = {{view.taskCountResource, ResourceState::ShaderWrite},
                                    {view.taskArgsResource, ResourceState::ShaderWrite}},
                       .record =
                           [this, push](Rhi::IRhiCommandList& list)
                       {
                           list.setPipeline(m_pipelines.get(*m_taskArgsPipeline));
                           list.setPushConstants(push);
                           list.dispatch(1);
                       },
                       .small = true,
                       .debug = debug});
    }
}

void GpuScene::addPyramidPass(View& view, RenderGraph& graph, Rhi::TextureHandle depth)
{
    using Rhi::ResourceState;
    Rhi::IRhiDevice& device = m_device.device();
    const Occlusion& occlusion = view.occlusion;
    Shader::PushConstants push{};
    push.frameBuffer = device.bindlessIndex(depth);
    push.instanceBuffer = device.bindlessStorageIndex(occlusion.pyramid);
    push.userData = occlusion.width | (occlusion.height << 16U);
    graph.addPass({.name = "Depth pyramid",
                   .accesses = {{view.depthResource, ResourceState::ShaderRead},
                                {occlusion.pyramidResource, ResourceState::ShaderWrite}},
                   .record =
                       [this, push, pyramid = occlusion.pyramid, width = occlusion.width, height = occlusion.height,
                        levels = occlusion.levels](Rhi::IRhiCommandList& list)
                   {
                       list.setPipeline(m_pipelines.get(*m_pyramidPipeline));
                       for (std::uint32_t level = 0; level < levels; ++level)
                       {
                           if (level > 0) // each level reads the one before
                           {
                               list.barrier(pyramid, ResourceState::ShaderWrite, ResourceState::ShaderWrite);
                           }
                           Shader::PushConstants levelPush = push;
                           levelPush.instance = level;
                           list.setPushConstants(levelPush);
                           list.dispatch(((width >> level) + c_pyramidGroupSize - 1) / c_pyramidGroupSize,
                                         ((height >> level) + c_pyramidGroupSize - 1) / c_pyramidGroupSize);
                       }
                   },
                   .small = true});
}
} // namespace Meow2::Renderer
