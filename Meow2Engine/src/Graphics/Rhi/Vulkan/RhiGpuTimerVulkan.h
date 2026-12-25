/// @file
/// @brief Times passes on Vulkan with timestamp queries, for IRhiDevice::frameTimings().

#pragma once

#include "Graphics/Rhi/GpuPassLog.h"

#include <Meow2/Graphics/Rhi/RhiTypes.h>

#include <volk.h>

#include <array>
#include <atomic>
#include <cstdint>

namespace Meow2::Rhi
{
/// @brief One query pool, a part of it per frame slot.
/// @par Thread safety
/// open() and close() from any thread recording a list of the frame. The rest on the thread that runs frames.
class GpuTimerVulkan
{
public:
    /// @brief Makes the queries. Without timestamps on this queue nothing is ever timed.
    /// @param physicalDevice The GPU.
    /// @param device         The device.
    /// @param queueFamily    The queue's family.
    void connect(VkPhysicalDevice physicalDevice, VkDevice device, std::uint32_t queueFamily);

    /// @brief Destroys them. Call before the device goes away, with the GPU idle.
    void disconnect();

    /// @brief Times passes from the next frame on, or stops.
    /// @param on Whether to.
    void setWanted(bool on)
    {
        m_wanted = on;
    }

    /// @brief Reads what this slot timed last and gets it ready again.
    /// @param[in] slot     The frame slot; the GPU is done with it.
    /// @param[in] commands The frame's first command buffer, recording, outside any rendering.
    /// @param[out] timings Receives the passes; emptied when nothing is timed.
    void beginFrame(std::uint32_t slot, VkCommandBuffer commands, FrameTimings& timings);

    /// @brief Writes a pass's first timestamp.
    /// @param commands The command buffer.
    /// @param name     Its marker's name.
    /// @param depth    Markers open around it.
    /// @return What close() needs.
    [[nodiscard]] std::uint32_t open(VkCommandBuffer commands, const char* name, std::uint32_t depth);

    /// @brief Writes its last one.
    /// @param commands The command buffer.
    /// @param pass     From open().
    void close(VkCommandBuffer commands, std::uint32_t pass);

private:
    /// @brief Where a slot's queries start in the pool.
    [[nodiscard]] static std::uint32_t firstQuery(std::uint32_t slot)
    {
        return slot * GpuPassLog::c_maxTimestamps;
    }

    VkDevice m_device = VK_NULL_HANDLE;
    VkQueryPool m_pool = VK_NULL_HANDLE;
    double m_millisPerTick = 0.0;
    std::uint64_t m_tickMask = 0;      ///< The bits of a timestamp that mean something.
    std::atomic<bool> m_wanted{false}; ///< setWanted().
    bool m_timing = false;             ///< Whether this frame is timed.
    std::uint32_t m_slot = 0;          ///< This frame's slot.
    std::array<GpuPassLog, c_maxFramesInFlight> m_logs{};
};
} // namespace Meow2::Rhi
