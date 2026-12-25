/// @file
/// @brief GpuTimerVulkan: timestamp queries around passes.

#include "Graphics/Rhi/Vulkan/RhiGpuTimerVulkan.h"

#include <cstddef>
#include <vector>

namespace Meow2::Rhi
{
void GpuTimerVulkan::connect(VkPhysicalDevice physicalDevice, VkDevice device, std::uint32_t queueFamily)
{
    std::uint32_t count = 0;
    vkGetPhysicalDeviceQueueFamilyProperties(physicalDevice, &count, nullptr);
    std::vector<VkQueueFamilyProperties> families(count);
    vkGetPhysicalDeviceQueueFamilyProperties(physicalDevice, &count, families.data());
    const std::uint32_t validBits = families.at(queueFamily).timestampValidBits;
    if (validBits == 0)
    {
        return; // this queue has no timestamps
    }
    m_tickMask = validBits >= 64 ? ~0ULL : (1ULL << validBits) - 1;
    VkPhysicalDeviceProperties properties{};
    vkGetPhysicalDeviceProperties(physicalDevice, &properties);
    m_millisPerTick = static_cast<double>(properties.limits.timestampPeriod) * 1e-6; // nanoseconds
    const VkQueryPoolCreateInfo info{.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO,
                                     .queryType = VK_QUERY_TYPE_TIMESTAMP,
                                     .queryCount = GpuPassLog::c_maxTimestamps * c_maxFramesInFlight};
    m_device = device;
    if (vkCreateQueryPool(device, &info, nullptr, &m_pool) != VK_SUCCESS)
    {
        m_pool = VK_NULL_HANDLE; // no times, and nothing else changes
    }
}

void GpuTimerVulkan::disconnect()
{
    if (m_pool != VK_NULL_HANDLE)
    {
        vkDestroyQueryPool(m_device, m_pool, nullptr);
        m_pool = VK_NULL_HANDLE;
    }
}

void GpuTimerVulkan::beginFrame(std::uint32_t slot, VkCommandBuffer commands, FrameTimings& timings)
{
    m_slot = slot;
    m_timing = m_wanted && m_pool != VK_NULL_HANDLE;
    GpuPassLog& log = m_logs.at(slot);
    if (!m_timing)
    {
        log.reset();
        timings.passes.clear();
        timings.gpuMilliseconds = 0.0F;
        return;
    }
    if (const std::uint32_t written = log.timestamps(); written > 0)
    {
        std::vector<std::uint64_t> ticks(written);
        // Not waiting: the GPU is done with this slot. A frame that was never submitted has none, and is skipped.
        if (vkGetQueryPoolResults(m_device, m_pool, firstQuery(slot), written, ticks.size() * sizeof(std::uint64_t),
                                  ticks.data(), sizeof(std::uint64_t), VK_QUERY_RESULT_64_BIT) == VK_SUCCESS)
        {
            for (std::uint64_t& tick : ticks)
            {
                tick &= m_tickMask;
            }
            log.resolve(ticks, m_millisPerTick, timings);
        }
    }
    log.reset();
    vkCmdResetQueryPool(commands, m_pool, firstQuery(slot), GpuPassLog::c_maxTimestamps);
}

std::uint32_t GpuTimerVulkan::open(VkCommandBuffer commands, const char* name, std::uint32_t depth)
{
    if (!m_timing)
    {
        return GpuPassLog::c_untimed;
    }
    const std::uint32_t pass = m_logs.at(m_slot).open(name, depth);
    if (pass != GpuPassLog::c_untimed)
    {
        // Once everything before it has finished: a pass isn't charged for the one it waits for. D3D12 does the same.
        vkCmdWriteTimestamp2(commands, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, m_pool, firstQuery(m_slot) + (pass * 2));
    }
    return pass;
}

void GpuTimerVulkan::close(VkCommandBuffer commands, std::uint32_t pass)
{
    if (pass != GpuPassLog::c_untimed)
    {
        vkCmdWriteTimestamp2(commands, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, m_pool,
                             firstQuery(m_slot) + (pass * 2) + 1);
    }
}
} // namespace Meow2::Rhi
