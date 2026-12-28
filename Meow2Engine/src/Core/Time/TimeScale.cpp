#include <Meow2/Core/Time/TimeScale.h>

#include <algorithm>

namespace Meow2::Time
{
namespace
{
/// @brief From one speed to another along an S-curve, so the change has no visible start or end.
float eased(float from, float to, float passed, float duration)
{
    if (passed >= duration)
    {
        return to;
    }
    const float t = passed / duration;
    return from + ((to - from) * t * t * (3.0F - (2.0F * t)));
}
} // namespace

void TimeScale::slow(float scale, float seconds, float fadeSeconds)
{
    const Dip added{.scale = std::clamp(scale, 0.0F, 1.0F),
                    .hold = std::max(seconds, 0.0F),
                    .fade = std::max(fadeSeconds, 0.0F),
                    .faded = 0.0F};
    // Those it hides from now on go, so a script that calls this every frame doesn't pile them up.
    std::erase_if(m_dips,
                  [&added](const Dip& dip)
                  {
                      return added.scale <= scaleOf(dip) && added.hold >= dip.hold &&
                             added.hold + added.fade >= dip.hold + dip.fade - dip.faded;
                  });
    m_dips.push_back(added);
}

void TimeScale::setScale(float scale, float fadeSeconds)
{
    m_from = eased(m_from, m_to, m_fadedSeconds, m_fadeSeconds);
    m_to = std::clamp(scale, 0.0F, 1.0F);
    m_fadeSeconds = std::max(fadeSeconds, 0.0F);
    m_fadedSeconds = 0.0F;
}

void TimeScale::advance(float realSeconds)
{
    const float passed = std::max(realSeconds, 0.0F);
    m_fadedSeconds = std::min(m_fadedSeconds + passed, m_fadeSeconds);
    for (Dip& dip : m_dips)
    {
        const float held = std::min(passed, dip.hold);
        dip.hold -= held;
        dip.faded += passed - held;
    }
    std::erase_if(m_dips, [](const Dip& dip) { return dip.hold <= 0.0F && dip.faded >= dip.fade; });
}

float TimeScale::scale() const
{
    float slowest = eased(m_from, m_to, m_fadedSeconds, m_fadeSeconds);
    for (const Dip& dip : m_dips)
    {
        slowest = std::min(slowest, scaleOf(dip));
    }
    return slowest;
}

float TimeScale::scaled(float realSeconds)
{
    m_realSeconds = realSeconds;
    const float now = scale();
    return now < c_frozenBelow ? 0.0F : realSeconds * now;
}

float TimeScale::scaleOf(const Dip& dip)
{
    return dip.hold > 0.0F ? dip.scale : eased(dip.scale, 1.0F, dip.faded, dip.fade);
}
} // namespace Meow2::Time
