#pragma once

/// @file
/// @brief What both backends share to destroy GPU objects late: only once the GPU has finished with them, and a few at
///        a time.

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <mutex>

namespace Meow2::Rhi
{
/// @brief GPU objects waiting to be destroyed.
///
/// Giving memory back to the driver takes time: a whole scene's textures and buffers at once took up to 230 ms, which
/// froze the game. So a frame destroys only what fits in a budget, and the rest waits for the next ones. A thread of
/// its own didn't help: the driver holds a lock meanwhile that the drawing thread needs too.
/// @par Thread safety
/// add() may be called from any thread. The other functions from one thread at a time.
class DestroyQueue
{
public:
    /// @brief How long one frame spends destroying. What its last object takes comes on top.
    static constexpr std::chrono::milliseconds c_frameBudget{2};
    /// @brief At least one of this many things that could be destroyed is, whatever it takes, so a steady stream of
    ///        them (a window being resized) can't pile up.
    static constexpr std::size_t c_leastShare = 32;

    /// @brief Adds something to destroy.
    /// @param value   The fence or timeline value the GPU reaches when it has finished with it.
    /// @param destroy Destroys it. Called without a lock held.
    void add(std::uint64_t value, std::function<void()> destroy);

    /// @brief Destroys things the GPU has finished with, oldest first, until the budget is used up.
    /// @param reached The value the GPU has reached.
    /// @param budget  How long to go on. Zero still destroys the least share.
    void destroySome(std::uint64_t reached, std::chrono::steady_clock::duration budget = c_frameBudget);

    /// @brief Destroys everything the GPU has finished with.
    /// @param reached The value the GPU has reached.
    void destroyAll(std::uint64_t reached);

private:
    /// @brief Something to destroy.
    struct Item
    {
        std::uint64_t value = 0;       ///< When the GPU has finished with it.
        std::function<void()> destroy; ///< Destroys it.
    };

    /// @brief Moves what the GPU has finished with from m_waiting to m_ready.
    void takeReady(std::uint64_t reached);

    /// @brief Destroys the oldest of m_ready.
    void destroyNext();

    std::mutex m_mutex;         ///< Guards m_waiting.
    std::deque<Item> m_waiting; ///< The GPU may still use these.
    std::deque<Item> m_ready;   ///< These can go; only touched by the destroying thread.
};
} // namespace Meow2::Rhi
