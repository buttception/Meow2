/// @file
/// @brief GpuPassLog: a frame's timed passes and what their timestamps mean.

#include "Graphics/Rhi/GpuPassLog.h"

#include <algorithm>
#include <cstddef>
#include <vector>

namespace Meow2::Rhi
{
std::uint32_t GpuPassLog::open(const char* name, std::uint32_t depth)
{
    const std::uint32_t pass = m_opened.fetch_add(1);
    if (pass >= c_maxPasses)
    {
        return c_untimed;
    }
    m_passes[pass].name = name; // keeps its memory from frame to frame
    m_passes[pass].depth = depth;
    return pass;
}

std::uint32_t GpuPassLog::timestamps() const
{
    return std::min(m_opened.load(), c_maxPasses) * 2;
}

void GpuPassLog::resolve(std::span<const std::uint64_t> ticks, double millisPerTick, FrameTimings& timings) const
{
    timings.passes.clear();
    timings.gpuMilliseconds = 0.0F;
    // Lists are recorded side by side, so passes were numbered in any order: sort by when the GPU started them.
    // Started on the same tick (an empty pass), the one opened first goes first, so a nested pass follows its parent.
    std::vector<std::uint32_t> order;
    for (std::uint32_t pass = 0; pass < ticks.size() / 2; ++pass)
    {
        if (ticks[(std::size_t{pass} * 2) + 1] >= ticks[std::size_t{pass} * 2]) // not when the counter wrapped around
        {
            order.push_back(pass);
        }
    }
    std::ranges::sort(order,
                      [&](std::uint32_t a, std::uint32_t b)
                      {
                          const std::uint64_t startA = ticks[std::size_t{a} * 2];
                          const std::uint64_t startB = ticks[std::size_t{b} * 2];
                          return startA != startB ? startA < startB : a < b;
                      });
    std::uint64_t busy = 0;
    std::uint64_t until = 0; // where the passes counted so far end
    for (const std::uint32_t pass : order)
    {
        const std::uint64_t start = ticks[std::size_t{pass} * 2];
        const std::uint64_t end = ticks[(std::size_t{pass} * 2) + 1];
        timings.passes.push_back({.name = m_passes[pass].name,
                                  .milliseconds = static_cast<float>(static_cast<double>(end - start) * millisPerTick),
                                  .depth = m_passes[pass].depth});
        if (m_passes[pass].depth == 0 && end > until)
        {
            busy += end - std::max(start, until); // passes that overlap count once
            until = end;
        }
    }
    timings.gpuMilliseconds = static_cast<float>(static_cast<double>(busy) * millisPerTick);
}
} // namespace Meow2::Rhi
