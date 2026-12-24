/// @file
/// @brief Acceleration structures on D3D12 (DXR): creating, building and destroying them.

#include "Graphics/Rhi/D3D12/RhiDeviceD3D12.h"
#include "Meow2/Core/Assert.h"
#include "Meow2/Core/Memory/MemTag.h"

#include <mutex>
#include <utility>

namespace Meow2::Rhi
{
namespace
{
// Rays are traced far more often than most structures are built, so those builds take their time; a dynamic mesh's are
// only traced for a frame.
constexpr D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAGS c_buildFlags =
    D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_TRACE;
constexpr D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAGS c_dynamicBuildFlags =
    D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_BUILD;

static_assert(sizeof(RayInstance) == sizeof(D3D12_RAYTRACING_INSTANCE_DESC));
static_assert(c_rayInstanceNonOpaque == D3D12_RAYTRACING_INSTANCE_FLAG_FORCE_NON_OPAQUE);

/// @brief A mesh's one geometry: a list of solid triangles.
/// @param vertexCount How many positions.
/// @param positions   Their address; 0 when only asking for sizes.
/// @param indexCount  How many indices.
/// @param indices     The indices' address.
/// @return The description.
D3D12_RAYTRACING_GEOMETRY_DESC triangles(std::uint32_t vertexCount, D3D12_GPU_VIRTUAL_ADDRESS positions,
                                         std::uint32_t indexCount, D3D12_GPU_VIRTUAL_ADDRESS indices)
{
    return {.Type = D3D12_RAYTRACING_GEOMETRY_TYPE_TRIANGLES,
            .Flags = D3D12_RAYTRACING_GEOMETRY_FLAG_OPAQUE,
            .Triangles = {.Transform3x4 = 0,
                          .IndexFormat = DXGI_FORMAT_R32_UINT,
                          .VertexFormat = DXGI_FORMAT_R32G32B32_FLOAT,
                          .IndexCount = indexCount,
                          .VertexCount = vertexCount,
                          .IndexBuffer = indices,
                          .VertexBuffer = {.StartAddress = positions, .StrideInBytes = 3 * sizeof(float)}}};
}

/// @brief What to build a mesh from.
/// @param geometry Its geometry; must outlive the result.
/// @param dynamic  AccelerationStructureDesc::dynamic.
/// @return The description.
D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS meshInputs(const D3D12_RAYTRACING_GEOMETRY_DESC& geometry,
                                                                bool dynamic)
{
    return {.Type = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL,
            .Flags = dynamic ? c_dynamicBuildFlags : c_buildFlags,
            .NumDescs = 1,
            .DescsLayout = D3D12_ELEMENTS_LAYOUT_ARRAY,
            .pGeometryDescs = &geometry};
}

/// @brief What to build a scene from.
/// @param instances The records' address; 0 when only asking for sizes.
/// @param count     How many.
/// @return The description.
D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS sceneInputs(D3D12_GPU_VIRTUAL_ADDRESS instances,
                                                                 std::uint32_t count)
{
    return {.Type = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL,
            .Flags = c_buildFlags,
            .NumDescs = count,
            .DescsLayout = D3D12_ELEMENTS_LAYOUT_ARRAY,
            .InstanceDescs = instances};
}
} // namespace

Result<AccelerationStructureHandle> RhiDeviceD3D12::createAccelerationStructure(const AccelerationStructureDesc& desc)
{
    MEOW2_ASSERT(m_adapter.rayQueries, "This GPU can't trace rays (RhiAdapterInfo::rayQueries)");
    const bool mesh = desc.kind == AccelerationStructureKind::Mesh;
    MEOW2_ASSERT(!mesh || (desc.vertexCount > 0 && desc.indexCount > 0 && desc.indexCount % 3 == 0),
                 "A mesh structure needs whole triangles");
    MEOW2_ASSERT(mesh || desc.maxInstances > 0, "A scene structure needs room for instances");
    const Memory::MemTagScope tag{Memory::MemTag::Rhi};
    const D3D12_RAYTRACING_GEOMETRY_DESC geometry = triangles(desc.vertexCount, 0, desc.indexCount, 0);
    const D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS inputs =
        mesh ? meshInputs(geometry, desc.dynamic) : sceneInputs(0, desc.maxInstances);
    D3D12_RAYTRACING_ACCELERATION_STRUCTURE_PREBUILD_INFO sizes{};
    m_device->GetRaytracingAccelerationStructurePrebuildInfo(&inputs, &sizes);

    AccelerationStructureD3D12 record{.kind = desc.kind,
                                      .vertexCount = desc.vertexCount,
                                      .indexCount = desc.indexCount,
                                      .maxInstances = desc.maxInstances,
                                      .dynamic = desc.dynamic};
    Result<BufferHandle> storage =
        makeBuffer({.size = sizes.ResultDataMaxSizeInBytes, .tag = desc.tag, .name = desc.name}, true);
    if (!storage)
    {
        return Unexpected<Error>{storage.error()};
    }
    record.buffer = *storage;
    record.address = buffer(record.buffer).resource->GetGPUVirtualAddress();
    // The scratch start needs 256-byte alignment; buffers start on at least that.
    Result<BufferHandle> scratch =
        createBuffer({.size = sizes.ScratchDataSizeInBytes, .tag = desc.tag, .name = desc.name + " (scratch)"});
    if (!scratch)
    {
        destroy(record.buffer);
        return Unexpected<Error>{scratch.error()};
    }
    record.scratch = *scratch;

    const std::scoped_lock lock{m_resourceMutex};
    return m_structures.create(record);
}

void RhiDeviceD3D12::destroy(AccelerationStructureHandle handle)
{
    AccelerationStructureD3D12 record;
    {
        const std::scoped_lock lock{m_resourceMutex};
        const AccelerationStructureD3D12* found = m_structures.get(handle);
        if (found == nullptr)
        {
            return;
        }
        record = *found;
        m_structures.destroy(handle);
    }
    destroy(record.buffer);
    destroy(record.scratch);
}

void RhiDeviceD3D12::releaseScratch(AccelerationStructureHandle handle)
{
    BufferHandle scratch{};
    {
        const std::scoped_lock lock{m_resourceMutex};
        if (AccelerationStructureD3D12* found = m_structures.get(handle); found != nullptr)
        {
            scratch = std::exchange(found->scratch, {});
        }
    }
    destroy(scratch);
}

std::uint32_t RhiDeviceD3D12::bindlessIndex(AccelerationStructureHandle handle)
{
    return bindlessIndex(accelerationStructureBuffer(handle));
}

std::uint64_t RhiDeviceD3D12::accelerationStructureAddress(AccelerationStructureHandle handle)
{
    const std::shared_lock lock{m_resourceMutex};
    const AccelerationStructureD3D12* found = m_structures.get(handle);
    return found != nullptr ? found->address : 0;
}

BufferHandle RhiDeviceD3D12::accelerationStructureBuffer(AccelerationStructureHandle handle)
{
    const std::shared_lock lock{m_resourceMutex};
    const AccelerationStructureD3D12* found = m_structures.get(handle);
    return found != nullptr ? found->buffer : BufferHandle{};
}

AccelerationStructureD3D12 RhiDeviceD3D12::structure(AccelerationStructureHandle handle)
{
    const std::shared_lock lock{m_resourceMutex};
    const AccelerationStructureD3D12* found = m_structures.get(handle);
    MEOW2_ASSERT(found != nullptr, "Stale acceleration structure handle");
    return found != nullptr ? *found : AccelerationStructureD3D12{};
}

void RhiCommandListD3D12::buildMeshStructure(AccelerationStructureHandle structure, BufferHandle positions,
                                             BufferHandle indices)
{
    const AccelerationStructureD3D12 record = m_device.structure(structure);
    MEOW2_ASSERT(record.kind == AccelerationStructureKind::Mesh, "buildMeshStructure() on a scene structure");
    MEOW2_ASSERT(record.scratch.isSet(), "A mesh structure that isn't dynamic is built once");
    const D3D12_RAYTRACING_GEOMETRY_DESC geometry =
        triangles(record.vertexCount, m_device.buffer(positions).resource->GetGPUVirtualAddress(), record.indexCount,
                  m_device.buffer(indices).resource->GetGPUVirtualAddress());
    if (record.dynamic)
    {
        waitForScratch();
    }
    build(record, meshInputs(geometry, record.dynamic));
    if (!record.dynamic)
    {
        m_device.releaseScratch(structure);
    }
}

void RhiCommandListD3D12::buildSceneStructure(AccelerationStructureHandle structure, BufferHandle instances,
                                              std::uint32_t count)
{
    const AccelerationStructureD3D12 record = m_device.structure(structure);
    MEOW2_ASSERT(record.kind == AccelerationStructureKind::Scene, "buildSceneStructure() on a mesh structure");
    MEOW2_ASSERT(count <= record.maxInstances, "More instances than the structure was made for");
    waitForScratch();
    build(record, sceneInputs(m_device.buffer(instances).resource->GetGPUVirtualAddress(), count));
}

void RhiCommandListD3D12::waitForScratch()
{
    const D3D12_GLOBAL_BARRIER scratch{.SyncBefore = D3D12_BARRIER_SYNC_BUILD_RAYTRACING_ACCELERATION_STRUCTURE,
                                       .SyncAfter = D3D12_BARRIER_SYNC_BUILD_RAYTRACING_ACCELERATION_STRUCTURE,
                                       .AccessBefore = D3D12_BARRIER_ACCESS_UNORDERED_ACCESS,
                                       .AccessAfter = D3D12_BARRIER_ACCESS_UNORDERED_ACCESS};
    const D3D12_BARRIER_GROUP group{.Type = D3D12_BARRIER_TYPE_GLOBAL, .NumBarriers = 1, .pGlobalBarriers = &scratch};
    m_list->Barrier(1, &group);
}

void RhiCommandListD3D12::build(const AccelerationStructureD3D12& record,
                                const D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS& inputs)
{
    MEOW2_ASSERT(!m_rendering, "Acceleration structures are built between passes");
    const D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_DESC desc{
        .DestAccelerationStructureData = record.address,
        .Inputs = inputs,
        .ScratchAccelerationStructureData = m_device.buffer(record.scratch).resource->GetGPUVirtualAddress()};
    m_list->BuildRaytracingAccelerationStructure(&desc, 0, nullptr);
}
} // namespace Meow2::Rhi
