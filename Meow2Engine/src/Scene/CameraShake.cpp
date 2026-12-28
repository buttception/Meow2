#include <Meow2/Math/Quaternion.h>
#include <Meow2/Math/Scalar.h>
#include <Meow2/Scene/CameraShake.h>

#include <algorithm>
#include <array>
#include <cmath>

namespace Meow2::Scene
{
namespace
{
/// @brief A number in -1..1 for a point on the noise's grid: always the same for the same input.
float gridValue(std::uint32_t seed, std::uint32_t channel, std::uint32_t point)
{
    // Mixes the three so neighbours have nothing in common (the finaliser of MurmurHash3).
    std::uint32_t hash = (seed * 0x9E3779B1U) ^ (channel * 0x85EBCA77U) ^ (point * 0xC2B2AE3DU);
    hash ^= hash >> 16U;
    hash *= 0x85EBCA6BU;
    hash ^= hash >> 13U;
    hash *= 0xC2B2AE35U;
    hash ^= hash >> 16U;
    return (static_cast<float>(hash >> 8U) / static_cast<float>(0xFFFFFFU) * 2.0F) - 1.0F;
}

/// @brief Smooth noise in -1..1: a value per whole `t`, eased between them.
float noise(std::uint32_t seed, std::uint32_t channel, float t)
{
    const float whole = std::floor(t);
    const auto point = static_cast<std::uint32_t>(whole);
    return Math::lerp(gridValue(seed, channel, point), gridValue(seed, channel, point + 1U),
                      Math::smoothstep(0.0F, 1.0F, t - whole));
}
} // namespace

void CameraShake::add(const ShakeDesc& shake)
{
    if (!(shake.strength > 0.0F) || !(shake.seconds > 0.0F) || (shake.position && !(shake.radius > 0.0F)))
    {
        return;
    }
    const auto left = [](const Running& running)
    {
        return running.desc.strength * (1.0F - (running.age / running.desc.seconds));
    };
    if (m_shakes.size() >= c_maxShakes)
    {
        m_shakes.erase(std::ranges::min_element(m_shakes, {}, left));
    }
    Running added{.desc = shake, .age = 0.0F, .seed = m_nextSeed++};
    added.desc.strength = std::min(shake.strength, 1.0F);
    m_shakes.push_back(added);
}

void CameraShake::advance(float seconds)
{
    for (Running& shake : m_shakes)
    {
        shake.age += std::max(seconds, 0.0F);
    }
    std::erase_if(m_shakes, [](const Running& shake) { return shake.age >= shake.desc.seconds; });
}

void CameraShake::clear()
{
    m_shakes.clear();
    m_nextSeed = 0; // the next game shakes as this one did
}

float CameraShake::strengthOf(const Running& shake, const Math::Transform& camera, const Math::CameraLens& lens)
{
    float closeness = 1.0F;
    if (shake.desc.position)
    {
        DirectX::XMVECTOR away =
            DirectX::XMVectorSubtract(Math::load(*shake.desc.position), Math::load(camera.position));
        if (lens.type == Math::ProjectionType::Orthographic)
        {
            // A 2D camera stands back from the world it shows: how far back says nothing about how close it looks.
            const DirectX::XMVECTOR forward =
                DirectX::XMVector3Rotate(Math::load(Math::c_forward), Math::load(camera.rotation));
            away = DirectX::XMVectorSubtract(away,
                                             DirectX::XMVectorMultiply(forward, DirectX::XMVector3Dot(away, forward)));
        }
        closeness = Math::saturate(1.0F - (DirectX::XMVectorGetX(DirectX::XMVector3Length(away)) / shake.desc.radius));
    }
    return shake.desc.strength * closeness * Math::saturate(1.0F - (shake.age / shake.desc.seconds));
}

float CameraShake::strengthAt(const Math::Transform& camera, const Math::CameraLens& lens) const
{
    float sum = 0.0F;
    for (const Running& shake : m_shakes)
    {
        sum += strengthOf(shake, camera, lens);
    }
    return std::min(sum, 1.0F);
}

Math::Transform CameraShake::apply(const Math::Transform& camera, const Math::CameraLens& lens) const
{
    // Each channel is the shakes' noise averaged by their strength, so it stays within -1..1 however many there are.
    std::array<float, 3> moved{};
    float sum = 0.0F;
    for (const Running& shake : m_shakes)
    {
        const float strength = strengthOf(shake, camera, lens);
        sum += strength;
        for (std::uint32_t channel = 0; channel < moved.size(); ++channel)
        {
            moved.at(channel) += strength * noise(shake.seed, channel, shake.age * shake.desc.frequency);
        }
    }
    if (sum <= 0.0F)
    {
        return camera;
    }
    const float total = std::min(sum, 1.0F);
    const float amount = total * total / sum;
    Math::Transform shaken = camera;
    const DirectX::XMVECTOR rotation = Math::load(camera.rotation);
    Math::Vec3 turn{0.0F, 0.0F, 0.0F};
    if (lens.type == Math::ProjectionType::Orthographic)
    {
        const float slide = amount * c_maxSlide * lens.orthographicHeight;
        const DirectX::XMVECTOR aside = DirectX::XMVectorSet(moved[0] * slide, moved[1] * slide, 0.0F, 0.0F);
        shaken.position = Math::storeVec3(
            DirectX::XMVectorAdd(Math::load(camera.position), DirectX::XMVector3Rotate(aside, rotation)));
        turn.z = moved[2] * amount * c_maxFlatRoll;
    }
    else
    {
        turn = {moved[0] * amount * c_maxTurn, moved[1] * amount * c_maxTurn, moved[2] * amount * c_maxRoll};
    }
    // The shake first, then the camera's own rotation: it turns about the camera's axes, wherever it looks.
    shaken.rotation = Math::storeQuat(
        DirectX::XMQuaternionNormalize(DirectX::XMQuaternionMultiply(Math::load(Math::fromEuler(turn)), rotation)));
    return shaken;
}
} // namespace Meow2::Scene
