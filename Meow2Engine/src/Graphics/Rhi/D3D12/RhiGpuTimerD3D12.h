/// @file
/// @brief Times passes on D3D12 with timestamp queries, for IRhiDevice::frameTimings().

#pragma once

#include "Graphics/Rhi/GpuPassLog.h"

#include <Meow2/Graphics/Rhi/RhiTypes.h>

#include <d3d12.h>
#include <wrl/client.h>

#include <array>
#include <atomic>
#include <cstdint>

namespace Meow2::Rhi
{
/// @brief One query heap and a buffer the CPU reads, a part of each per frame slot.
/// @par Thread safety
/// open() and close() from any thread recording a list of the frame. The rest on the thread that runs frames.
class GpuTimerD3D12
{
public:
    /// @brief Makes the queries. When that fails nothing is ever timed.
    /// @param device The device.
    /// @param queue  The direct queue.
    void connect(ID3D12Device* device, ID3D12CommandQueue* queue);

    /// @brief Times passes from the next frame on, or stops.
    /// @param on Whether to.
    void setWanted(bool on)
    {
        m_wanted = on;
    }

    /// @brief Reads what this slot timed last.
    /// @param[in] slot     The frame slot; the GPU is done with it.
    /// @param[out] timings Receives the passes; emptied when nothing is timed.
    void beginFrame(std::uint32_t slot, FrameTimings& timings);

    /// @brief Copies the frame's timestamps to where the CPU reads them.
    /// @param list The frame's last list, recording.
    void endFrame(ID3D12GraphicsCommandList* list);

    /// @brief Writes a pass's first timestamp.
    /// @param list  The command list.
    /// @param name  Its marker's name.
    /// @param depth Markers open around it.
    /// @return What close() needs.
    [[nodiscard]] std::uint32_t open(ID3D12GraphicsCommandList* list, const char* name, std::uint32_t depth);

    /// @brief Writes its last one.
    /// @param list The command list.
    /// @param pass From open().
    void close(ID3D12GraphicsCommandList* list, std::uint32_t pass);

private:
    /// @brief Where a slot's queries start in the heap.
    [[nodiscard]] static std::uint32_t firstQuery(std::uint32_t slot)
    {
        return slot * GpuPassLog::c_maxTimestamps;
    }

    Microsoft::WRL::ComPtr<ID3D12QueryHeap> m_heap;
    Microsoft::WRL::ComPtr<ID3D12Resource> m_readback; ///< Null when nothing can be timed.
    double m_millisPerTick = 0.0;
    std::atomic<bool> m_wanted{false}; ///< setWanted().
    bool m_timing = false;             ///< Whether this frame is timed.
    std::uint32_t m_slot = 0;          ///< This frame's slot.
    std::array<GpuPassLog, c_maxFramesInFlight> m_logs{};
};
} // namespace Meow2::Rhi
