/// @file
/// @brief Sampling imported glTF animations (animatedTransform(), GltfImporter.h).

#include "Meow2/Assets/Gltf/GltfImporter.h"
#include "Meow2/Math/Quaternion.h"

#include <algorithm>
#include <array>
#include <cstddef>

namespace Meow2::Assets
{
namespace
{
/// @brief A value at a keyframe: for cubic splines, the middle of its three entries.
Math::Vec4 keyValue(const ImportedChannel& channel, std::size_t key, std::size_t entry = 1)
{
    return channel.interpolation == AnimationInterpolation::CubicSpline ? channel.values[key * 3 + entry]
                                                                        : channel.values[key];
}

Math::Vec4 lerp(const Math::Vec4& a, const Math::Vec4& b, float t)
{
    return {a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t, a.w + (b.w - a.w) * t};
}

/// @brief How `seconds` lies between keyframes `key` and `key + 1`. Plain data.
struct KeySpan
{
    std::size_t key = 0;
    float delta = 0.0F; ///< Seconds between the two keyframes; 0 when `key` alone counts.
    float t = 0.0F;     ///< 0 at `key`, 1 at the next.
};

KeySpan spanAt(const std::vector<float>& times, float seconds)
{
    if (times.size() == 1 || !(seconds > times.front()))
    {
        return {};
    }
    if (seconds >= times.back())
    {
        return {.key = times.size() - 1};
    }
    // The keyframe interval [times[k], times[k + 1]) that holds `seconds`.
    const auto next = std::ranges::upper_bound(times, seconds);
    const auto k = static_cast<std::size_t>(next - times.begin()) - 1;
    const float delta = times[k + 1] - times[k];
    return {.key = k, .delta = delta, .t = delta > 0.0F ? (seconds - times[k]) / delta : 0.0F};
}

/// @brief The four factors of a Hermite curve at `t`: for the first value, its out-tangent, the second value and its
///        in-tangent. Tangents are per second, so theirs are scaled by the interval's length.
std::array<float, 4> hermite(float t, float delta)
{
    const float t2 = t * t;
    const float t3 = t2 * t;
    return {2.0F * t3 - 3.0F * t2 + 1.0F, (t3 - 2.0F * t2 + t) * delta, -2.0F * t3 + 3.0F * t2, (t3 - t2) * delta};
}

/// @brief The channel's value at `seconds`, per the glTF spec's interpolation rules (Appendix C).
Math::Vec4 sample(const ImportedChannel& channel, float seconds)
{
    const auto [k, delta, t] = spanAt(channel.times, seconds);
    if (delta <= 0.0F)
    {
        return keyValue(channel, k);
    }
    switch (channel.interpolation)
    {
        case AnimationInterpolation::Step:
            return keyValue(channel, k);
        case AnimationInterpolation::CubicSpline:
        {
            // p0, its out-tangent b0, p1, its in-tangent a1.
            const Math::Vec4 p0 = keyValue(channel, k);
            const Math::Vec4 b0 = keyValue(channel, k, 2);
            const Math::Vec4 a1 = keyValue(channel, k + 1, 0);
            const Math::Vec4 p1 = keyValue(channel, k + 1);
            const auto [h00, h10, h01, h11] = hermite(t, delta);
            return {
                h00 * p0.x + h10 * b0.x + h01 * p1.x + h11 * a1.x, h00 * p0.y + h10 * b0.y + h01 * p1.y + h11 * a1.y,
                h00 * p0.z + h10 * b0.z + h01 * p1.z + h11 * a1.z, h00 * p0.w + h10 * b0.w + h01 * p1.w + h11 * a1.w};
        }
        case AnimationInterpolation::Linear:
            break;
    }
    if (channel.path == AnimationPath::Rotation)
    {
        const Math::Vec4 a = keyValue(channel, k);
        const Math::Vec4 b = keyValue(channel, k + 1);
        const Math::Quat q = Math::slerp(Math::Quat{a.x, a.y, a.z, a.w}, Math::Quat{b.x, b.y, b.z, b.w}, t);
        return {q.x, q.y, q.z, q.w};
    }
    return lerp(keyValue(channel, k), keyValue(channel, k + 1), t);
}
} // namespace

void applyChannel(const ImportedChannel& channel, float seconds, Math::Transform& transform)
{
    if (channel.path == AnimationPath::Weights)
    {
        return;
    }
    const Math::Vec4 value = sample(channel, seconds);
    switch (channel.path)
    {
        case AnimationPath::Translation:
            transform.position = {value.x, value.y, value.z};
            break;
        case AnimationPath::Rotation:
            // Cubic splines don't keep a quaternion's length; the spec asks for it to be normalised.
            transform.rotation = Math::normalize(Math::Quat{value.x, value.y, value.z, value.w});
            break;
        case AnimationPath::Scale:
            transform.scale = {value.x, value.y, value.z};
            break;
        case AnimationPath::Weights:
            break;
    }
}

void sampleWeights(const ImportedChannel& channel, float seconds, std::vector<float>& out)
{
    out.clear();
    if (channel.path != AnimationPath::Weights || channel.times.empty())
    {
        return;
    }
    const bool cubic = channel.interpolation == AnimationInterpolation::CubicSpline;
    const std::size_t targets = channel.weights.size() / channel.times.size() / (cubic ? 3 : 1);
    // entry: 0 the in-tangent, 1 the value, 2 the out-tangent; other modes only have values.
    const auto at = [&](std::size_t key, std::size_t entry, std::size_t target)
    {
        return channel.weights[(cubic ? key * 3 + entry : key) * targets + target];
    };
    const auto [k, delta, t] = spanAt(channel.times, seconds);
    const std::array<float, 4> h = hermite(t, delta);
    for (std::size_t target = 0; target < targets; ++target)
    {
        const float from = at(k, 1, target);
        if (delta <= 0.0F || channel.interpolation == AnimationInterpolation::Step)
        {
            out.push_back(from);
        }
        else if (cubic)
        {
            out.push_back(h[0] * from + h[1] * at(k, 2, target) + h[2] * at(k + 1, 1, target) +
                          h[3] * at(k + 1, 0, target));
        }
        else
        {
            out.push_back(from + (at(k + 1, 1, target) - from) * t);
        }
    }
}

Math::Transform animatedTransform(const ImportedAnimation& animation, std::int32_t node, const Math::Transform& rest,
                                  float seconds)
{
    Math::Transform transform = rest;
    for (const ImportedChannel& channel : animation.channels)
    {
        if (channel.node == node)
        {
            applyChannel(channel, seconds, transform);
        }
    }
    return transform;
}
} // namespace Meow2::Assets
