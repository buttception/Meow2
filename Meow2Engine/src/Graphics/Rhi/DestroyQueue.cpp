#include "Graphics/Rhi/DestroyQueue.h"

#include <algorithm>
#include <iterator>
#include <utility>

namespace Meow2::Rhi
{
void DestroyQueue::add(std::uint64_t value, std::function<void()> destroy)
{
    const std::scoped_lock lock{m_mutex};
    m_waiting.push_back({.value = value, .destroy = std::move(destroy)});
}

void DestroyQueue::destroySome(std::uint64_t reached, std::chrono::steady_clock::duration budget)
{
    takeReady(reached);
    const auto end = std::chrono::steady_clock::now() + budget;
    for (std::size_t least = (m_ready.size() + c_leastShare - 1) / c_leastShare;
         !m_ready.empty() && (least > 0 || std::chrono::steady_clock::now() < end); least -= least > 0 ? 1 : 0)
    {
        destroyNext();
    }
}

void DestroyQueue::destroyAll(std::uint64_t reached)
{
    takeReady(reached);
    while (!m_ready.empty())
    {
        destroyNext();
    }
}

void DestroyQueue::takeReady(std::uint64_t reached)
{
    const std::scoped_lock lock{m_mutex};
    const auto later =
        std::ranges::stable_partition(m_waiting, [reached](const Item& item) { return item.value <= reached; });
    m_ready.insert(m_ready.end(), std::make_move_iterator(m_waiting.begin()), std::make_move_iterator(later.begin()));
    m_waiting.erase(m_waiting.begin(), later.begin());
}

void DestroyQueue::destroyNext()
{
    const Item item = std::move(m_ready.front());
    m_ready.pop_front();
    item.destroy();
}
} // namespace Meow2::Rhi
