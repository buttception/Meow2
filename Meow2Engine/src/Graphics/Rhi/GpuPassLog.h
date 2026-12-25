#pragma once

/// @file
/// @brief What both backends share to time passes: which passes a frame timed, and turning their timestamps into times.

#include <Meow2/Graphics/Rhi/RhiTypes.h>

#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <span>
#include <string>

namespace Meow2::Rhi
{
/// @brief The passes one frame slot timed. Pass `i` writes timestamp `2 i` when it starts and `2 i + 1` when it ends.
/// @par Thread safety
/// open() may be called by any threads at once, each getting a pass of its own. reset() and resolve() only while no
/// list of the slot is being recorded.
class GpuPassLog
{
public:
    /// @brief The most passes timed in a frame; later ones aren't.
    static constexpr std::uint32_t c_maxPasses = 256;
    /// @brief The timestamps a slot needs room for.
    static constexpr std::uint32_t c_maxTimestamps = c_maxPasses * 2;
    /// @brief What open() returns for a pass that isn't timed.
    static constexpr std::uint32_t c_untimed = ~0U;

    /// @brief Forgets every pass.
    void reset()
    {
        m_opened = 0;
    }

    /// @brief Adds a pass.
    /// @param name  Its marker's name; copied.
    /// @param depth How many markers are open around it.
    /// @return Its number, or c_untimed when there's no room.
    [[nodiscard]] std::uint32_t open(const char* name, std::uint32_t depth);

    /// @brief How many timestamps were asked for.
    /// @return Twice the passes.
    [[nodiscard]] std::uint32_t timestamps() const;

    /// @brief Turns the timestamps into times.
    /// @param[in] ticks          timestamps() values, as the GPU wrote them.
    /// @param[in] millisPerTick  What a tick is worth.
    /// @param[out] timings       Its passes, in the order the GPU started them, and gpuMilliseconds; the wait is kept.
    void resolve(std::span<const std::uint64_t> ticks, double millisPerTick, FrameTimings& timings) const;

private:
    /// @brief One pass. Plain data.
    struct Pass
    {
        std::string name;        ///< Its marker's name.
        std::uint32_t depth = 0; ///< Markers open around it.
    };

    std::array<Pass, c_maxPasses> m_passes{};
    std::atomic<std::uint32_t> m_opened{0}; ///< Counts on past c_maxPasses.
};

/// @brief Adds how long a scope took to a total: around the calls where the CPU waits for the GPU or the display.
/// @par Thread safety
/// Not thread-safe.
class ScopedWait
{
public:
    /// @brief Starts the clock.
    /// @param milliseconds Where the time is added; must outlive this object.
    explicit ScopedWait(float& milliseconds)
        : m_milliseconds(milliseconds)
        , m_start(std::chrono::steady_clock::now())
    {
    }

    /// @brief Adds the time.
    ~ScopedWait()
    {
        m_milliseconds += std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - m_start).count();
    }

    ScopedWait(const ScopedWait&) = delete;            ///< Not copyable.
    ScopedWait& operator=(const ScopedWait&) = delete; ///< Not copyable.

private:
    float& m_milliseconds;
    std::chrono::steady_clock::time_point m_start;
};
} // namespace Meow2::Rhi
