/// @file
/// @brief Implementation of AnimationAudience.

#include "Meow2/Game/AnimationAudience.h"

#include "Meow2/Animation/AnimationComponents.h"
#include "Meow2/Core/Profiling/Profile.h"
#include "Meow2/Graphics/Renderer/Sprites.h"
#include "Meow2/Scene/Camera.h"
#include "Meow2/Scene/Light.h"
#include "Meow2/Scene/TransformHierarchy.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace Meow2::Game
{
namespace
{
using namespace DirectX;

/// @brief From this many pixels on, a character is posed every frame; below, every 2nd, and with every halving half as
///        often, down to c_longestInterval.
constexpr float c_fullRatePixels = 220.0F;
constexpr std::uint32_t c_longestInterval = 8; ///< The least often a visible character is posed, in frames.

/// @brief But at least this often, in seconds, however low the frame rate.
constexpr float c_longestGap = 0.15F;

/// @brief How far limbs swing in a second, as a part of the character's size: a walk's do about this.
constexpr float c_limbSpeed = 1.0F;

/// @brief How far they may be off before the mesh is bent anew, in pixels: as far as its levels of detail may.
constexpr float c_holdPixels = 1.0F;

/// @brief How often one nobody sees is posed: its animation may carry it into view.
constexpr std::uint32_t c_unseenInterval = 32;

/// @brief Its reach is from its last pose, so this much more is allowed for the next ones.
constexpr float c_reachMargin = 1.3F;

/// @brief How far the sun's shadow of a character is followed, in metres.
constexpr float c_sunShadowLength = 100.0F;

/// @brief Whether a sphere touches a frustum anywhere on its way along a line, growing from one radius to another.
///        May say yes a little too often, never no wrongly.
bool sweeps(const Math::Frustum& frustum, FXMVECTOR from, float fromRadius, FXMVECTOR to, float toRadius)
{
    return std::ranges::all_of(frustum.planes,
                               [&](const Math::Vec4& stored)
                               {
                                   const XMVECTOR plane = Math::load(stored);
                                   return XMVectorGetX(XMPlaneDotCoord(plane, from)) >= -fromRadius ||
                                          XMVectorGetX(XMPlaneDotCoord(plane, to)) >= -toRadius;
                               });
}
} // namespace

std::optional<float> AnimationAudience::sizeOf(const Math::Sphere& sphere, const std::optional<Math::Vec3>& toSun) const
{
    std::optional<float> largest;
    const XMVECTOR center = Math::load(sphere.center);
    for (const View& view : m_views)
    {
        bool seen = sweeps(view.frustum, center, sphere.radius, center, sphere.radius);
        if (!seen && toSun)
        {
            const XMVECTOR end = XMVectorSubtract(center, XMVectorScale(Math::load(*toSun), c_sunShadowLength));
            seen = sweeps(view.frustum, center, sphere.radius, end, sphere.radius);
        }
        for (std::size_t i = 0; i < m_lamps.size() && !seen; ++i)
        {
            const XMVECTOR away = XMVectorSubtract(center, Math::load(m_lamps[i].position));
            const float distance = XMVectorGetX(XMVector3Length(away));
            if (distance - sphere.radius > m_lamps[i].range)
            {
                continue;
            }
            // Its shadow widens with distance from the lamp; right at the lamp it may fall anywhere the light does.
            const bool around = distance <= sphere.radius * 1.5F;
            const XMVECTOR end =
                around ? center
                       : XMVectorAdd(center, XMVectorScale(away, std::max(m_lamps[i].range / distance - 1.0F, 0.0F)));
            const float radius =
                around ? m_lamps[i].range + sphere.radius : sphere.radius * std::max(m_lamps[i].range / distance, 1.0F);
            seen = sweeps(view.frustum, center, sphere.radius, end, radius);
        }
        if (seen)
        {
            const float distance =
                view.perspective
                    ? std::max(XMVectorGetX(XMVector3Length(XMVectorSubtract(center, Math::load(view.position)))) -
                                   sphere.radius,
                               1e-3F)
                    : 1.0F;
            largest = std::max(largest.value_or(0.0F), 2.0F * sphere.radius * view.pixels / distance);
        }
    }
    return largest;
}

std::span<const entt::entity> AnimationAudience::decide(Scene::Scene& scene, const Scene::TransformHierarchy& hierarchy,
                                                        Animation::AnimationSystem& animations, const MeshPoser& poser,
                                                        std::span<const Viewer> viewers,
                                                        const std::optional<Math::Vec3>& toSun, float seconds)
{
    MEOW2_PROFILE_ZONE_NAMED("Animation audience");
    const Scene::Scene::Registry& registry = scene.registry();
    findCarriers(scene, hierarchy);
    m_views.clear();
    for (const Viewer& viewer : viewers)
    {
        std::optional<Math::Transform> camera = viewer.camera;
        Math::CameraLens lens = viewer.lens;
        if (!camera)
        {
            const std::optional<entt::entity> main = Scene::findMainCamera(scene);
            camera = main ? Scene::cameraTransform(scene, *main) : std::nullopt;
            if (!camera)
            {
                continue;
            }
            lens = registry.get<Scene::Camera>(*main).lens;
        }
        const Math::CameraMatrices matrices =
            Math::cameraMatrices(*camera, lens, viewer.width / std::max(viewer.height, 1.0F));
        m_views.push_back({.frustum = Math::frustumFromCamera(matrices),
                           .position = camera->position,
                           .pixels = matrices.projection._22 * viewer.height * 0.5F,
                           .perspective = lens.type == Math::ProjectionType::Perspective});
    }
    m_lamps.clear();
    for (const auto [entity, light] : scene.registry().view<Scene::Light>().each())
    {
        const auto* world = registry.try_get<Scene::WorldTransform>(entity);
        if (light.enabled && light.castShadows && light.type != Scene::LightType::Global && world != nullptr)
        {
            m_lamps.push_back(
                {.position = {world->matrix._41, world->matrix._42, world->matrix._43}, .range = light.range});
        }
    }

    m_waiting.clear();
    m_stats = {};
    for (const auto [entity, animator] : scene.registry().view<Animation::Animator>().each())
    {
        const std::optional<Math::Sphere> reach = poser.reachOf(entity);
        const auto* world = registry.try_get<Scene::WorldTransform>(entity);
        Animation::PoseRate rate;
        if (reach && world != nullptr)
        {
            ++m_stats.characters;
            const XMMATRIX matrix = Math::load(world->matrix);
            const float scale = std::sqrt(
                std::max({XMVectorGetX(XMVector3LengthSq(matrix.r[0])), XMVectorGetX(XMVector3LengthSq(matrix.r[1])),
                          XMVectorGetX(XMVector3LengthSq(matrix.r[2]))}));
            const Math::Sphere sphere{.center =
                                          Math::storeVec3(XMVector3TransformCoord(Math::load(reach->center), matrix)),
                                      .radius = reach->radius * scale * c_reachMargin};
            const std::optional<float> pixels = sizeOf(sphere, toSun);
            if (!pixels)
            {
                ++m_stats.unseen;
                rate = {.interval = c_unseenInterval, .shown = false};
            }
            else if (!m_carriers.contains(entity))
            {
                const float size = *pixels / c_reachMargin;
                while (rate.interval < c_longestInterval &&
                       size * static_cast<float>(rate.interval) < c_fullRatePixels &&
                       static_cast<float>(rate.interval) * 2.0F * seconds <= c_longestGap)
                {
                    rate.interval *= 2;
                }
                while (rate.hold < rate.interval &&
                       size * c_limbSpeed * seconds * static_cast<float>(rate.hold) * 2.0F <= c_holdPixels)
                {
                    rate.hold *= 2;
                }
                m_stats.reduced += rate.interval > 1 ? 1U : 0U;
            }
        }
        if (animator.alwaysPosed)
        {
            rate = {};
        }
        const std::optional<Animation::PoseTurn> turn = animations.turnOf(entity);
        // Large, or seen for the first time in a while: now, not when its turn comes.
        if (turn && rate.shown && (rate.interval == 1 || !turn->rate.shown))
        {
            m_waiting.push_back(entity);
        }
        animations.setRate(entity, rate);
    }
    return m_waiting;
}

void AnimationAudience::findCarriers(Scene::Scene& scene, const Scene::TransformHierarchy& hierarchy)
{
    Scene::Scene::Registry& registry = scene.registry();
    const std::array<std::size_t, 4> key{
        static_cast<std::size_t>(hierarchy.structureVersion()), registry.view<Renderer::MeshRenderer>().size(),
        registry.view<Scene::Light>().size(), registry.view<Renderer::SpriteRenderer>().size()};
    if (key == m_carriersKey)
    {
        return;
    }
    m_carriersKey = key;
    m_carriers.clear();
    const auto noteCarrier = [&](entt::entity entity)
    {
        const auto* parent = registry.try_get<Scene::Parent>(entity);
        while (parent != nullptr && registry.valid(parent->entity))
        {
            if (registry.all_of<Animation::Animator>(parent->entity))
            {
                m_carriers.insert(parent->entity);
                return;
            }
            parent = registry.try_get<Scene::Parent>(parent->entity);
        }
    };
    for (const auto [entity, mesh] : registry.view<Renderer::MeshRenderer>().each())
    {
        if (!registry.all_of<Animation::SkinnedMesh>(entity))
        {
            noteCarrier(entity);
        }
    }
    for (const auto [entity, light] : registry.view<Scene::Light>().each())
    {
        noteCarrier(entity);
    }
    for (const auto [entity, sprite] : registry.view<Renderer::SpriteRenderer>().each())
    {
        noteCarrier(entity);
    }
}

std::span<const entt::entity> AnimationAudience::showAll(Scene::Scene& scene, Animation::AnimationSystem& animations)
{
    m_waiting.clear();
    m_stats = {};
    for (const auto [entity, animator] : scene.registry().view<Animation::Animator>().each())
    {
        if (animations.turnOf(entity))
        {
            m_waiting.push_back(entity);
        }
        animations.setRate(entity, {});
    }
    return m_waiting;
}
} // namespace Meow2::Game
