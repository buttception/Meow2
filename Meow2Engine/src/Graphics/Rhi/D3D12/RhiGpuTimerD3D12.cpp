/// @file
/// @brief GpuTimerD3D12: timestamp queries around passes.

#include "Graphics/Rhi/D3D12/RhiGpuTimerD3D12.h"

#include <cstddef>
#include <span>

namespace Meow2::Rhi
{
void GpuTimerD3D12::connect(ID3D12Device* device, ID3D12CommandQueue* queue)
{
    UINT64 ticksPerSecond = 0;
    if (FAILED(queue->GetTimestampFrequency(&ticksPerSecond)) || ticksPerSecond == 0)
    {
        return;
    }
    m_millisPerTick = 1000.0 / static_cast<double>(ticksPerSecond);
    constexpr UINT c_queries = GpuPassLog::c_maxTimestamps * c_maxFramesInFlight;
    const D3D12_QUERY_HEAP_DESC heap{.Type = D3D12_QUERY_HEAP_TYPE_TIMESTAMP, .Count = c_queries, .NodeMask = 0};
    if (FAILED(device->CreateQueryHeap(&heap, IID_PPV_ARGS(&m_heap))))
    {
        return;
    }
    D3D12_HEAP_PROPERTIES memory{};
    memory.Type = D3D12_HEAP_TYPE_READBACK;
    D3D12_RESOURCE_DESC buffer{};
    buffer.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    buffer.Width = UINT64{c_queries} * sizeof(std::uint64_t);
    buffer.Height = 1;
    buffer.DepthOrArraySize = 1;
    buffer.MipLevels = 1;
    buffer.SampleDesc.Count = 1;
    buffer.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    if (SUCCEEDED(device->CreateCommittedResource(&memory, D3D12_HEAP_FLAG_NONE, &buffer,
                                                  D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&m_readback))))
    {
        m_readback->SetName(L"Pass timestamps");
    }
}

void GpuTimerD3D12::beginFrame(std::uint32_t slot, FrameTimings& timings)
{
    m_slot = slot;
    m_timing = m_wanted && m_readback != nullptr;
    GpuPassLog& log = m_logs.at(slot);
    if (!m_timing)
    {
        timings.passes.clear();
        timings.gpuMilliseconds = 0.0F;
    }
    else if (const std::uint32_t written = log.timestamps(); written > 0)
    {
        const std::size_t first = firstQuery(slot);
        const D3D12_RANGE read{.Begin = first * sizeof(std::uint64_t),
                               .End = (first + written) * sizeof(std::uint64_t)};
        void* mapped = nullptr;
        if (SUCCEEDED(m_readback->Map(0, &read, &mapped)))
        {
            log.resolve(std::span{static_cast<const std::uint64_t*>(mapped) + first, written}, m_millisPerTick,
                        timings);
            constexpr D3D12_RANGE c_nothingWritten{.Begin = 0, .End = 0};
            m_readback->Unmap(0, &c_nothingWritten);
        }
    }
    log.reset();
}

void GpuTimerD3D12::endFrame(ID3D12GraphicsCommandList* list)
{
    if (const std::uint32_t written = m_logs.at(m_slot).timestamps(); m_timing && written > 0)
    {
        const std::uint32_t first = firstQuery(m_slot);
        list->ResolveQueryData(m_heap.Get(), D3D12_QUERY_TYPE_TIMESTAMP, first, written, m_readback.Get(),
                               UINT64{first} * sizeof(std::uint64_t));
    }
}

std::uint32_t GpuTimerD3D12::open(ID3D12GraphicsCommandList* list, const char* name, std::uint32_t depth)
{
    if (!m_timing)
    {
        return GpuPassLog::c_untimed;
    }
    const std::uint32_t pass = m_logs.at(m_slot).open(name, depth);
    if (pass != GpuPassLog::c_untimed)
    {
        list->EndQuery(m_heap.Get(), D3D12_QUERY_TYPE_TIMESTAMP, firstQuery(m_slot) + (pass * 2));
    }
    return pass;
}

void GpuTimerD3D12::close(ID3D12GraphicsCommandList* list, std::uint32_t pass)
{
    if (pass != GpuPassLog::c_untimed)
    {
        list->EndQuery(m_heap.Get(), D3D12_QUERY_TYPE_TIMESTAMP, firstQuery(m_slot) + (pass * 2) + 1);
    }
}
} // namespace Meow2::Rhi
