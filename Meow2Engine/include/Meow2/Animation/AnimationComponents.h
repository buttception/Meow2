/// @file
/// @brief The components that play animations and deform meshes: Animator and SkinnedMesh.
/// @see docs/wiki/Animation.md

#pragma once

#include <Meow2/Core/Id/Uuid.h>
#include <Meow2/Scene/Scene.h>

#include <cstdint>
#include <vector>

namespace Meow2::Scene
{
class ComponentRegistry;
} // namespace Meow2::Scene

namespace Meow2::Animation
{
/// @brief Plays an animation on the entities below it while the game runs. Plain data.
///
/// The animation's nodes are found by name: its root nodes are this entity's children, theirs are their children, and
/// so on. So a clip plays on every model whose nodes have the same names, also one from another file.
struct Animator
{
    AssetId animation{}; ///< A model's animation (Assets::AssetManager::animationIds()); invalid: nothing plays.
    bool playing = true; ///< Whether time passes; at the end of an animation that doesn't loop it becomes false.
    bool loop = true;    ///< Start again at the end.
    float speed = 1.0F;  ///< Seconds of animation per second; 0.5 is half speed, a negative one plays backwards.
    float time = 0.0F;   ///< Where it is, in seconds from the animation's start.
};

/// @brief Beside a MeshRenderer: its mesh bends with its joints and changes shape with its morph targets. Plain data.
///
/// The joints are the entities made from the model's nodes, found below `root` by name like an Animator's, whether an
/// animation, a script, physics or the editor moves them. As in glTF, the entity's own transform doesn't move a mesh
/// that has a skin; its joints do.
struct SkinnedMesh
{
    entt::entity root = entt::null; ///< The entity the model's root nodes are children of; null: they have no parent.
    std::int32_t skin = -1;         ///< Which of the model's skins; -1: none, only morph targets.
    std::vector<float> weights{};   ///< Each morph target's weight, usually 0..1; missing ones are 0.
};

/// @brief Registers Animator and SkinnedMesh for scene files, the Inspector, scripts and MCP.
/// @param registry Where.
void registerAnimationComponents(Scene::ComponentRegistry& registry);
} // namespace Meow2::Animation
