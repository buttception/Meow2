#pragma once

/// @file
/// @brief TimeScale: slow motion and freeze frames, by giving the game less time than really passed.
///
/// @code
/// Meow2::Time::TimeScale time;
/// time.slow(0.2F, 0.5F, 0.3F);              // a fifth of the speed for half a second, then 0.3 s back to normal
/// time.advance(frameSeconds);               // once a frame, in real time
/// game.update(time.scaled(frameSeconds));   // the game gets the shorter time
/// @endcode
/// @see docs/wiki/GameFeel.md

#include <vector>

namespace Meow2::Time
{
/// @brief How fast the game runs: 1 is normal, 0 stands still. Slowed for a moment by slow(), or until told otherwise
///        by setScale().
///
/// It only does the arithmetic: whoever runs the game hands scaled() seconds to it, and real seconds to what must not
/// slow down (menus, camera shake). Fixed steps keep their number and get shorter, rather than becoming fewer, so slow
/// motion is as smooth as normal speed.
///
/// The slowest wins: a short freeze inside a long slow motion doesn't end it. Never faster than normal, because longer
/// physics steps are less stable.
/// @par Thread safety
/// Not thread-safe; owned by the running game on the main thread.
class TimeScale
{
public:
    /// @brief Below this speed the game counts as frozen (frozen()): physics can't make steps that short.
    static constexpr float c_frozenBelow = 0.01F;

    /// @brief Slows the game for a moment.
    /// @param scale       The speed, clamped to 0..1; 0 freezes the picture.
    /// @param seconds     How long it stays that slow, in real seconds; negative counts as 0.
    /// @param fadeSeconds How long the way back to normal takes after that, in real seconds; 0 jumps back.
    void slow(float scale, float seconds, float fadeSeconds);

    /// @brief Changes the speed until it's changed again.
    /// @param scale       The speed, clamped to 0..1.
    /// @param fadeSeconds How long the change takes, in real seconds; 0 jumps.
    void setScale(float scale, float fadeSeconds);

    /// @brief Lets real time pass: slow-downs run out, fades go on.
    /// @param realSeconds Since the last call; negative counts as 0.
    void advance(float realSeconds);

    /// @brief How fast the game runs now.
    /// @return 0 (still) to 1 (normal).
    [[nodiscard]] float scale() const;

    /// @brief Whether it's so slow that the fixed steps are left out.
    /// @return True below c_frozenBelow.
    [[nodiscard]] bool frozen() const
    {
        return scale() < c_frozenBelow;
    }

    /// @brief The game's share of a step or frame, remembering the real one for realSeconds().
    /// @param realSeconds The step's or frame's real seconds.
    /// @return Them times scale(); 0 while frozen().
    float scaled(float realSeconds);

    /// @brief The real seconds of the step or frame last given to scaled().
    /// @return Seconds.
    [[nodiscard]] float realSeconds() const
    {
        return m_realSeconds;
    }

private:
    /// @brief One slow(). Plain data.
    struct Dip
    {
        float scale = 1.0F; ///< Its speed.
        float hold = 0.0F;  ///< Real seconds left at that speed.
        float fade = 0.0F;  ///< Real seconds the way back takes.
        float faded = 0.0F; ///< Of which this many have passed.
    };

    /// @brief A slow-down's speed now.
    [[nodiscard]] static float scaleOf(const Dip& dip);

    std::vector<Dip> m_dips;     ///< The slow()s that aren't over.
    float m_from = 1.0F;         ///< setScale(): the speed its fade began at.
    float m_to = 1.0F;           ///< setScale()'s speed.
    float m_fadeSeconds = 0.0F;  ///< How long that change takes.
    float m_fadedSeconds = 0.0F; ///< Of which this much has passed.
    float m_realSeconds = 0.0F;  ///< realSeconds().
};
} // namespace Meow2::Time
