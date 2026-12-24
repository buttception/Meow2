/// @file
/// @brief Acceleration structures on Vulkan (VK_KHR_acceleration_structure): creating, building and destroying them.

#include "Graphics/Rhi/Vulkan/RhiDeviceVulkan.h"
#include "Meow2/Core/Assert.h"
#include "Meow2/Core/Memory/MemTag.h"

#include <algorithm>
#include <format>
#include <mutex>
#include <utility>

namespace Meow2::Rhi
{
namespace
{
/// @brief How to build: rays are traced far more often than most structures are built, so those builds take their time;
///        a dynamic mesh's are only traced for a frame.
/// @param dynamic AccelerationStructureDesc::dynamic.
/// @return The flags; the same for a structure's sizes and all its builds.
constexpr VkBuildAccelerationStructureFlagsKHR buildFlags(bool dynamic)
{
    return dynamic ? VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_BUILD_BIT_KHR
                   : VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR;
}

static_assert(sizeof(RayInstance) == sizeof(VkAccelerationStructureInstanceKHR));
static_assert(c_rayInstanceNonOpaque == VK_GEOMETRY_INSTANCE_FORCE_NO_OPAQUE_BIT_KHR);

/// @brief A buffer's GPU address.
/// @param device The device.
/// @param buffer The buffer.
/// @return The address.
VkDeviceAddress addressOf(VkDevice device, VkBuffer buffer)
{
    const VkBufferDeviceAddressInfo info{.sType = VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO, .buffer = buffer};
    return vkGetBufferDeviceAddress(device, &info);
}

/// @brief A mesh's one geometry: a list of solid triangles.
/// @param vertexCount How many positions.
/// @param positions   Their address; 0 when only asking for sizes.
/// @param indices     The indices' address; the same.
/// @return The description.
VkAccelerationStructureGeometryKHR triangles(std::uint32_t vertexCount, VkDeviceAddress positions,
                                             VkDeviceAddress indices)
{
    VkAccelerationStructureGeometryKHR geometry{.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR,
                                                .geometryType = VK_GEOMETRY_TYPE_TRIANGLES_KHR,
                                                .flags = VK_GEOMETRY_OPAQUE_BIT_KHR};
    geometry.geometry.triangles = {.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_TRIANGLES_DATA_KHR,
                                   .vertexFormat = VK_FORMAT_R32G32B32_SFLOAT,
                                   .vertexData = {.deviceAddress = positions},
                                   .vertexStride = 3 * sizeof(float),
                                   .maxVertex = vertexCount - 1,
                                   .indexType = VK_INDEX_TYPE_UINT32,
                                   .indexData = {.deviceAddress = indices}};
    return geometry;
}

/// @brief A scene's one geometry: a list of instances.
/// @param instances Their address; 0 when only asking for sizes.
/// @return The description.
VkAccelerationStructureGeometryKHR instanceList(VkDeviceAddress instances)
{
    VkAccelerationStructureGeometryKHR geometry{.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR,
                                                .geometryType = VK_GEOMETRY_TYPE_INSTANCES_KHR};
    geometry.geometry.instances = {.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_INSTANCES_DATA_KHR,
                                   .arrayOfPointers = VK_FALSE,
                                   .data = {.deviceAddress = instances}};
    return geometry;
}

/// @brief What to build, without where.
/// @param kind     A mesh or a scene.
/// @param dynamic  AccelerationStructureDesc::dynamic.
/// @param geometry Its geometry; must outlive the result.
/// @return The description.
VkAccelerationStructureBuildGeometryInfoKHR buildInfo(AccelerationStructureKind kind, bool dynamic,
                                                      const VkAccelerationStructureGeometryKHR& geometry)
{
    return {.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR,
            .type = kind == AccelerationStructureKind::Mesh ? VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR
                                                            : VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR,
            .flags = buildFlags(dynamic),
            .mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR,
            .geometryCount = 1,
            .pGeometries = &geometry};
}
} // namespace

Result<AccelerationStructureHandle> RhiDeviceVulkan::createAccelerationStructure(const AccelerationStructureDesc& desc)
{
    MEOW2_ASSERT(m_adapter.rayQueries, "This GPU can't trace rays (RhiAdapterInfo::rayQueries)");
    const bool mesh = desc.kind == AccelerationStructureKind::Mesh;
    MEOW2_ASSERT(!mesh || (desc.vertexCount > 0 && desc.indexCount > 0 && desc.indexCount % 3 == 0),
                 "A mesh structure needs whole triangles");
    MEOW2_ASSERT(mesh || desc.maxInstances > 0, "A scene structure needs room for instances");
    const Memory::MemTagScope tag{Memory::MemTag::Rhi};
    const VkAccelerationStructureGeometryKHR geometry = mesh ? triangles(desc.vertexCount, 0, 0) : instanceList(0);
    const VkAccelerationStructureBuildGeometryInfoKHR info = buildInfo(desc.kind, desc.dynamic, geometry);
    const std::uint32_t count = mesh ? desc.indexCount / 3 : desc.maxInstances;
    VkAccelerationStructureBuildSizesInfoKHR sizes{.sType =
                                                       VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR};
    vkGetAccelerationStructureBuildSizesKHR(m_device, VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, &info, &count,
                                            &sizes);

    AccelerationStructureVulkan record{.kind = desc.kind,
                                       .vertexCount = desc.vertexCount,
                                       .indexCount = desc.indexCount,
                                       .maxInstances = desc.maxInstances,
                                       .dynamic = desc.dynamic};
    Result<BufferHandle> storage =
        makeBuffer({.size = sizes.accelerationStructureSize, .tag = desc.tag, .name = desc.name}, true);
    if (!storage)
    {
        return Unexpected<Error>{storage.error()};
    }
    record.buffer = *storage;
    // Room to move the start up to the alignment the driver wants.
    Result<BufferHandle> scratch = createBuffer(
        {.size = sizes.buildScratchSize + m_scratchAlignment, .tag = desc.tag, .name = desc.name + " (scratch)"});
    if (!scratch)
    {
        destroy(record.buffer);
        return Unexpected<Error>{scratch.error()};
    }
    record.scratch = *scratch;

    const BufferVulkan storageRecord = buffer(record.buffer);
    const VkAccelerationStructureCreateInfoKHR createInfo{.sType =
                                                              VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR,
                                                          .buffer = storageRecord.buffer,
                                                          .size = sizes.accelerationStructureSize,
                                                          .type = info.type};
    if (const VkResult result = vkCreateAccelerationStructureKHR(m_device, &createInfo, nullptr, &record.structure);
        result != VK_SUCCESS)
    {
        destroy(record.buffer);
        destroy(record.scratch);
        return fail(ErrorCode::OutOfMemory,
                    std::format("Acceleration structure '{}': {}", desc.name, vulkanResultName(result)));
    }
    setObjectName(VK_OBJECT_TYPE_ACCELERATION_STRUCTURE_KHR, reinterpret_cast<std::uint64_t>(record.structure),
                  desc.name.c_str());
    const VkAccelerationStructureDeviceAddressInfoKHR addressInfo{
        .sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_DEVICE_ADDRESS_INFO_KHR,
        .accelerationStructure = record.structure};
    record.address = vkGetAccelerationStructureDeviceAddressKHR(m_device, &addressInfo);

    // A scene's buffer slot describes the structure in it: nothing reads such a buffer any other way. Shaders never see
    // a mesh's structure, and Vulkan allows no descriptor of one.
    const VkWriteDescriptorSetAccelerationStructureKHR structureWrite{
        .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR,
        .accelerationStructureCount = 1,
        .pAccelerationStructures = &record.structure};
    const VkWriteDescriptorSet write{.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
                                     .pNext = &structureWrite,
                                     .dstSet = m_heapSet,
                                     .dstBinding = 1,
                                     .dstArrayElement = storageRecord.heapIndex,
                                     .descriptorCount = 1,
                                     .descriptorType = VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR};
    if (!mesh)
    {
        vkUpdateDescriptorSets(m_device, 1, &write, 0, nullptr);
    }

    const std::scoped_lock lock{m_resourceMutex};
    return m_structures.create(record);
}

void RhiDeviceVulkan::destroy(AccelerationStructureHandle handle)
{
    AccelerationStructureVulkan record;
    {
        const std::scoped_lock lock{m_resourceMutex};
        const AccelerationStructureVulkan* found = m_structures.get(handle);
        if (found == nullptr)
        {
            return;
        }
        record = *found;
        m_structures.destroy(handle);
    }
    // Before its buffer: deferred work runs in order.
    deferDestroy([this, structure = record.structure]
                 { vkDestroyAccelerationStructureKHR(m_device, structure, nullptr); });
    destroy(record.buffer);
    destroy(record.scratch);
}

void RhiDeviceVulkan::releaseScratch(AccelerationStructureHandle handle)
{
    BufferHandle scratch{};
    {
        const std::scoped_lock lock{m_resourceMutex};
        if (AccelerationStructureVulkan* found = m_structures.get(handle); found != nullptr)
        {
            scratch = std::exchange(found->scratch, {});
        }
    }
    destroy(scratch);
}

std::uint32_t RhiDeviceVulkan::bindlessIndex(AccelerationStructureHandle handle)
{
    return bindlessIndex(accelerationStructureBuffer(handle));
}

std::uint64_t RhiDeviceVulkan::accelerationStructureAddress(AccelerationStructureHandle handle)
{
    const std::shared_lock lock{m_resourceMutex};
    const AccelerationStructureVulkan* found = m_structures.get(handle);
    return found != nullptr ? found->address : 0;
}

BufferHandle RhiDeviceVulkan::accelerationStructureBuffer(AccelerationStructureHandle handle)
{
    const std::shared_lock lock{m_resourceMutex};
    const AccelerationStructureVulkan* found = m_structures.get(handle);
    return found != nullptr ? found->buffer : BufferHandle{};
}

AccelerationStructureVulkan RhiDeviceVulkan::structure(AccelerationStructureHandle handle)
{
    const std::shared_lock lock{m_resourceMutex};
    const AccelerationStructureVulkan* found = m_structures.get(handle);
    MEOW2_ASSERT(found != nullptr, "Stale acceleration structure handle");
    return found != nullptr ? *found : AccelerationStructureVulkan{};
}

void RhiCommandListVulkan::buildMeshStructure(AccelerationStructureHandle structure, BufferHandle positions,
                                              BufferHandle indices)
{
    const AccelerationStructureVulkan record = m_device.structure(structure);
    MEOW2_ASSERT(record.kind == AccelerationStructureKind::Mesh, "buildMeshStructure() on a scene structure");
    MEOW2_ASSERT(record.scratch.isSet(), "A mesh structure that isn't dynamic is built once");
    const VkAccelerationStructureGeometryKHR geometry =
        triangles(record.vertexCount, addressOf(m_device.device(), m_device.buffer(positions).buffer),
                  addressOf(m_device.device(), m_device.buffer(indices).buffer));
    if (record.dynamic)
    {
        waitForScratch();
    }
    build(record, geometry, record.indexCount / 3);
    if (!record.dynamic)
    {
        m_device.releaseScratch(structure);
    }
}

void RhiCommandListVulkan::buildSceneStructure(AccelerationStructureHandle structure, BufferHandle instances,
                                               std::uint32_t count)
{
    const AccelerationStructureVulkan record = m_device.structure(structure);
    MEOW2_ASSERT(record.kind == AccelerationStructureKind::Scene, "buildSceneStructure() on a mesh structure");
    MEOW2_ASSERT(count <= record.maxInstances, "More instances than the structure was made for");
    waitForScratch();
    build(record, instanceList(addressOf(m_device.device(), m_device.buffer(instances).buffer)), count);
}

void RhiCommandListVulkan::waitForScratch()
{
    const VkMemoryBarrier2 scratch{.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2,
                                   .srcStageMask = VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR,
                                   .srcAccessMask = VK_ACCESS_2_ACCELERATION_STRUCTURE_WRITE_BIT_KHR,
                                   .dstStageMask = VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR,
                                   .dstAccessMask = VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR |
                                                    VK_ACCESS_2_ACCELERATION_STRUCTURE_WRITE_BIT_KHR};
    const VkDependencyInfo dependency{
        .sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .memoryBarrierCount = 1, .pMemoryBarriers = &scratch};
    vkCmdPipelineBarrier2(m_commandBuffer, &dependency);
}

void RhiCommandListVulkan::build(const AccelerationStructureVulkan& record,
                                 const VkAccelerationStructureGeometryKHR& geometry, std::uint32_t count)
{
    MEOW2_ASSERT(!m_rendering, "Acceleration structures are built between passes");
    VkAccelerationStructureBuildGeometryInfoKHR info = buildInfo(record.kind, record.dynamic, geometry);
    info.dstAccelerationStructure = record.structure;
    const VkDeviceAddress alignment = m_device.scratchAlignment();
    const VkDeviceAddress scratch = addressOf(m_device.device(), m_device.buffer(record.scratch).buffer);
    info.scratchData.deviceAddress = (scratch + alignment - 1) / alignment * alignment;
    const VkAccelerationStructureBuildRangeInfoKHR range{.primitiveCount = count};
    const VkAccelerationStructureBuildRangeInfoKHR* ranges = &range;
    vkCmdBuildAccelerationStructuresKHR(m_commandBuffer, 1, &info, &ranges);
}
} // namespace Meow2::Rhi
