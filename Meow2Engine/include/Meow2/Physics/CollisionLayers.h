/// @file
/// @brief Named collision layers: which things collide with each other and what a query may hit ("Ships", "Shots"),
///        kept in the project file and used by the 3D and the 2D physics alike.
/// @see docs/wiki/Physics.md

#pragma once

#include "Meow2/Core/Result.h"
#include "Meow2/Physics/PhysicsTypes.h"
#include "Meow2/Scene/Scene.h"

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace Meow2::Physics
{
/// @brief The layer of everything that isn't in another one: always there, always layer 0.
inline constexpr std::string_view c_defaultLayer = "Default";

/// @brief A named collision layer of a project. Plain data.
struct CollisionLayerDesc
{
    std::string name{}; ///< What entities and scripts call it; not "Default", which every project has.
    /// @brief The layers it passes through (itself and "Default" are allowed). Naming a pair in one of the two is
    ///        enough.
    std::vector<std::string> ignores{};

    friend bool operator==(const CollisionLayerDesc&, const CollisionLayerDesc&) = default; ///< Field by field.
};

/// @brief Puts its entity, and everything under it, in a collision layer. Plain data (a component).
///
/// The nearest one at or above an entity counts, so one on a ship's root covers its turrets; without any it's in
/// "Default". A body made of several Colliders is in its RigidBody's layer. Read when bodies are made.
struct PhysicsLayer
{
    std::string layer{}; ///< A layer of the project; empty: "Default".
};

/// @brief A project's collision layers, checked and turned into what the physics worlds take.
/// @par Thread safety
/// Immutable after construction.
class CollisionLayers
{
public:
    /// @brief Only "Default", which collides with itself.
    CollisionLayers() = default;

    /// @brief Checks a project's layers.
    /// @param layers The layers besides "Default", in order.
    /// @return The layers; InvalidArgument for an empty or repeated name, "Default", more than c_maxCollisionLayers
    ///         with "Default", or an ignored layer that isn't there.
    [[nodiscard]] static Result<CollisionLayers> create(const std::vector<CollisionLayerDesc>& layers);

    /// @brief A layer's number in the physics worlds.
    /// @param name Its name; empty means "Default".
    /// @return The number, or nothing when the project has no such layer.
    [[nodiscard]] std::optional<CollisionLayer> find(std::string_view name) const;

    /// @brief Every layer's name, by number.
    /// @return The names, "Default" first.
    [[nodiscard]] const std::vector<std::string>& names() const
    {
        return m_names;
    }

    /// @brief How many layers there are.
    /// @return The number, "Default" included.
    [[nodiscard]] std::uint32_t count() const
    {
        return static_cast<std::uint32_t>(m_names.size());
    }

    /// @brief Which layers each one collides with.
    /// @return A mask per layer, as PhysicsWorldDesc::layerMasks wants it (2D the same).
    [[nodiscard]] const std::array<std::uint32_t, c_maxCollisionLayers>& masks() const
    {
        return m_masks;
    }

private:
    std::vector<std::string> m_names{std::string{c_defaultLayer}};
    std::array<std::uint32_t, c_maxCollisionLayers> m_masks = PhysicsWorldDesc{}.layerMasks;
};

/// @brief The name of an entity's layer: the nearest PhysicsLayer's at or above it.
/// @param scene  The scene.
/// @param entity A live entity.
/// @return The name as the component has it; empty without one. Valid until the component changes.
[[nodiscard]] std::string_view layerNameOf(const Scene::Scene& scene, entt::entity entity);

/// @brief The layer a body or character of an entity is made in.
/// @param layers   The project's layers; null: only "Default".
/// @param scene    The scene.
/// @param entity   The body's entity.
/// @param warnings Gains a line when the entity names a layer the project doesn't have (it's then in "Default").
/// @return The layer.
[[nodiscard]] CollisionLayer layerOf(const CollisionLayers* layers, const Scene::Scene& scene, entt::entity entity,
                                     std::vector<std::string>& warnings);
} // namespace Meow2::Physics
