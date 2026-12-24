/// @file
/// @brief Plays a scene's Animators and finds where the joints of its skinned meshes are.
/// @see docs/wiki/Animation.md

#pragma once

#include <Meow2/Animation/AnimationComponents.h>
#include <Meow2/Animation/AnimationLibrary.h>
#include <Meow2/Math/Types.h>
#include <Meow2/Scene/Scene.h>
#include <Meow2/Scene/TransformHierarchy.h>

#include <cstddef>
#include <memory>
#include <span>
#include <unordered_map>
#include <vector>

namespace Meow2::Animation
{
/// @brief Moves the entities of one scene by its Animators, and turns joints into matrices for its SkinnedMeshes.
///
/// - **update()** (each frame of a running game) advances every Animator and writes the animated parts of its nodes'
///   local transforms and morph weights. Parts an animation doesn't move are left alone.
/// - **jointMatrices()** (after TransformHierarchy::update(), also while editing) reads the joints' world transforms,
///   whoever moved them.
/// - **Names:** both find entities by walking the model's node tree and the scene's side by side (see Animator). The
///   result is kept until an entity in it is destroyed or gets another parent. A node without an entity stays at rest
///   relative to its parent.
/// @par Thread safety
/// Not thread-safe: the scene's owner thread.
/// @par Lifetime
/// The scene, the hierarchy and the library must outlive it.
class AnimationSystem
{
public:
    /// @brief Makes one for a scene.
    /// @param scene     The scene.
    /// @param hierarchy Its transforms.
    /// @param library   The animations and rigs.
    AnimationSystem(Scene::Scene& scene, Scene::TransformHierarchy& hierarchy, const AnimationLibrary& library);

    /// @brief Advances the Animators and poses their entities.
    /// @param seconds Since the last call.
    void update(float seconds);

    /// @brief The matrices that take a skinned mesh's vertices from the file's space to the world.
    /// @param skinned The entity's component.
    /// @param rig     Its mesh's rig (AnimationLibrary::rigOfMesh()).
    /// @param out     Gets one matrix per joint of the skin; cleared when `skinned.skin` isn't one of the rig's.
    void jointMatrices(const SkinnedMesh& skinned, const std::shared_ptr<const Rig>& rig, std::vector<Math::Mat4>& out);

private:
    /// @brief Which entity each node of a rig is, below one root. Plain data.
    struct Binding
    {
        std::shared_ptr<const Rig> rig;
        entt::entity root = entt::null;
        std::vector<entt::entity> entities; ///< One per node; null where there's none.
        std::vector<entt::entity> parents;  ///< Each one's parent when it was found.
        bool complete = false;              ///< Every node has an entity.
        std::size_t entityCount = 0;        ///< The scene's when nodes were last looked for.
    };

    /// @brief What update() last posed, so an Animator standing still doesn't overwrite what else moves its entities.
    ///        Plain data.
    struct Posed
    {
        std::shared_ptr<const Clip> clip;
        float time = 0.0F;
    };

    /// @brief The binding of a rig below a root, made or refreshed if needed.
    const Binding& bind(const std::shared_ptr<const Rig>& rig, entt::entity root);
    [[nodiscard]] bool isCurrent(const Binding& binding) const;
    void findEntities(Binding& binding) const;
    void pose(const Clip& clip, float time, const Binding& binding);
    /// @brief Drops what belongs to entities that are gone.
    void forgetGone();

    Scene::Scene& m_scene;
    Scene::TransformHierarchy& m_hierarchy;
    const AnimationLibrary& m_library;
    std::unordered_map<entt::entity, std::vector<Binding>> m_bindings; ///< By root; usually one rig each.
    std::unordered_map<entt::entity, Posed> m_posed;                   ///< By Animator.
    std::vector<Math::Mat4> m_nodeWorlds;                              ///< Reused by jointMatrices().
};

/// @brief Gives the entities made from a model what it takes to bend and play it: a SkinnedMesh on each one whose mesh
///        has a skin or morph targets, and an Animator with the first animation on the root, when there is one.
/// @param scene        The scene.
/// @param model        The model.
/// @param entities     One entity per `model.nodes`, in order (Renderer::instantiateModel()).
/// @param root         The entity the model's root nodes are children of; null: none, so no Animator is made.
/// @param animationIds One ID per `model.animations`; may be empty.
void addModelAnimation(Scene::Scene& scene, const Assets::ImportedModel& model, std::span<const entt::entity> entities,
                       entt::entity root, std::span<const AssetId> animationIds);
} // namespace Meow2::Animation
