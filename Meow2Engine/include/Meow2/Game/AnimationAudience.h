#pragma once

/// @file
/// @brief AnimationAudience: has characters far away or out of sight animated less often.

#include <Meow2/Animation/AnimationSystem.h>
#include <Meow2/Game/MeshPoser.h>
#include <Meow2/Math/Bounds.h>
#include <Meow2/Math/Camera.h>
#include <Meow2/Math/Transform.h>
#include <Meow2/Math/Types.h>
#include <Meow2/Scene/Scene.h>
#include <Meow2/Scene/TransformHierarchy.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <unordered_set>
#include <vector>

namespace Meow2::Game
{
/// @brief One picture of the scene drawn this frame, and where it's taken from. Plain data.
struct Viewer
{
    std::optional<Math::Transform> camera{}; ///< The camera; empty: the scene's main camera.
    Math::CameraLens lens{};                 ///< Its projection; the main camera's own when `camera` is empty.
    float width = 1.0F;                      ///< Pixels across.
    float height = 1.0F;                     ///< Pixels down.
};

/// @brief How the scene's characters are animated. Plain data.
struct AnimationStats
{
    std::uint32_t characters = 0; ///< Animators with a mesh that bends.
    std::uint32_t reduced = 0;    ///< Of those, seen but posed only every 2nd, 4th or 8th frame.
    std::uint32_t unseen = 0;     ///< Of those, neither in view nor casting a shadow into it.
};

/// @brief Decides from the frame's views how often each Animator with a bending mesh is posed.
///
/// One that fills less of the picture is posed every 2nd, 4th or 8th frame, and MeshPoser moves its mesh smoothly from
/// pose to pose. One that no view shows, and whose shadow falls into none, is posed only now and then, to know where
/// it is. Whoever comes into view is posed in that very frame. One that carries something (a mesh, a light or a sprite
/// parented to a joint) is posed every frame while in view: what it carries follows the joint, not the moving mesh.
/// @par Thread safety
/// Not thread-safe: the scene's owner thread.
class AnimationAudience
{
public:
    /// @brief Sets every Animator's rate, and lists those that can't wait for their turn.
    /// @param scene      The scene, its world transforms up to date.
    /// @param hierarchy  Its transforms.
    /// @param animations Its animation system.
    /// @param poser      Knows how far each character reaches.
    /// @param viewers    The views; none: nobody looks.
    /// @param toSun      The direction to the sun; empty: it casts no shadow.
    /// @param seconds    The length of a frame.
    /// @return Those to give AnimationSystem::catchUp(); valid until the next call.
    std::span<const entt::entity> decide(Scene::Scene& scene, const Scene::TransformHierarchy& hierarchy,
                                         Animation::AnimationSystem& animations, const MeshPoser& poser,
                                         std::span<const Viewer> viewers, const std::optional<Math::Vec3>& toSun,
                                         float seconds);

    /// @brief Has every Animator posed every frame again.
    /// @param scene      The scene.
    /// @param animations Its animation system.
    /// @return As decide().
    std::span<const entt::entity> showAll(Scene::Scene& scene, Animation::AnimationSystem& animations);

    /// @brief What the last decide() found.
    /// @return The counts.
    [[nodiscard]] const AnimationStats& stats() const
    {
        return m_stats;
    }

private:
    /// @brief A Viewer, ready to test spheres against. Plain data.
    struct View
    {
        Math::Frustum frustum{};
        Math::Vec3 position{};
        float pixels = 0.0F;     ///< How many a metre covers, at 1 m in perspective.
        bool perspective = true; ///< Things get smaller with distance.
    };

    /// @brief A light whose shadows may bring someone out of view into it. Plain data.
    struct Lamp
    {
        Math::Vec3 position{};
        float range = 0.0F;
    };

    /// @brief How large a sphere is in the view that shows it, or its shadow, largest.
    /// @return Its diameter in pixels; empty when none does.
    [[nodiscard]] std::optional<float> sizeOf(const Math::Sphere& sphere, const std::optional<Math::Vec3>& toSun) const;

    /// @brief Brings m_carriers up to date, if anything was attached or detached.
    void findCarriers(Scene::Scene& scene, const Scene::TransformHierarchy& hierarchy);

    std::unordered_set<entt::entity> m_carriers; ///< Animators with something attached below them.
    std::array<std::size_t, 4> m_carriersKey{};  ///< What m_carriers was made from.
    std::vector<View> m_views;                   ///< Reused.
    std::vector<Lamp> m_lamps;                   ///< Reused.
    std::vector<entt::entity> m_waiting;         ///< decide()'s result.
    AnimationStats m_stats;                      ///< stats().
};
} // namespace Meow2::Game
