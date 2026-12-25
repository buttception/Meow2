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
/// Changing `animation` fades from the pose shown to the new animation. Without one, an AnimationBlend beside it plays.
///
/// The animation's nodes are found by name: its root nodes are this entity's children, theirs are their children, and
/// so on. So a clip plays on every model whose nodes have the same names, also one from another file.
struct Animator
{
    AssetId animation{};       ///< A model's animation (Assets::AssetManager::animationIds()); invalid: nothing plays.
    bool playing = true;       ///< Whether time passes; at the end of an animation that doesn't loop it becomes false.
    bool loop = true;          ///< Start again at the end.
    float speed = 1.0F;        ///< Seconds of animation per second; 0.5 is half speed, a negative one plays backwards.
    float time = 0.0F;         ///< Where it is, in seconds from the animation's start.
    float fade = 0.2F;         ///< Seconds it takes to fade to another animation; 0 switches at once.
    bool returnToBlend = true; ///< With an AnimationBlend: go back to it at the end of an animation that doesn't loop.
                               ///< Off: hold the last pose.
    bool alwaysPosed = false;  ///< Pose it every frame, however small or out of sight. For one whose joints matter
                               ///< beyond its looks: a script aims from its hand, or a sound follows its feet.
};

/// @brief Beside an Animator: mixes animations by a number, such as idle, walk and run by speed. Plain data.
///
/// Each animation has a position on a line, and `value` is a point on it: at an animation's position only that one
/// plays, and between two both do, mixed. Their steps stay together: all are at the same fraction of their length, and
/// the length is mixed too. It plays while the Animator's `animation` is empty, so an animation set there (a jump)
/// plays over it.
struct AnimationBlend
{
    std::vector<AssetId> animations{}; ///< What it mixes.
    std::vector<float> positions{};    ///< Each one's place on the line, in any order; missing ones count as 0.
    float value = 0.0F;                ///< The point; before the first or after the last position, that one plays.
    float smoothing = 0.1F;            ///< About how many seconds the mix takes to follow `value`; 0: at once.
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

/// @brief Registers Animator, AnimationBlend and SkinnedMesh for scene files, the Inspector, scripts and MCP.
/// @param registry Where.
void registerAnimationComponents(Scene::ComponentRegistry& registry);
} // namespace Meow2::Animation
