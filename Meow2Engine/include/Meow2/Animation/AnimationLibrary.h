/// @file
/// @brief The animations, skins and node trees of the models in use.
/// @see docs/wiki/Animation.md

#pragma once

#include <Meow2/Assets/Gltf/GltfImporter.h>
#include <Meow2/Core/Id/Uuid.h>
#include <Meow2/Math/Transform.h>

#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

namespace Meow2::Animation
{
/// @brief One node of a model, as far as animation cares. Plain data.
struct RigNode
{
    std::string name{};       ///< The node's name; its entity has the same one.
    std::int32_t parent = -1; ///< Index into Rig::nodes, always lower than this node's; -1 for a root.
    Math::Transform rest{};   ///< Its local transform in the file.
};

/// @brief A model's node tree and skins, shared by its animations and meshes. Plain data.
struct Rig
{
    std::vector<RigNode> nodes{};              ///< Parents before children.
    std::vector<Assets::ImportedSkin> skins{}; ///< Joints are indices into `nodes`.
};

/// @brief One animation of a model. Plain data.
struct Clip
{
    std::string name{};                              ///< From the file; may be empty.
    float duration = 0.0F;                           ///< Seconds.
    std::vector<Assets::ImportedChannel> channels{}; ///< What it moves; nodes are indices into the rig's.
    std::shared_ptr<const Rig> rig{};                ///< Its model's nodes; never null.
};

/// @brief Keeps the parts of imported models that animation needs, by the IDs scenes use.
///
/// Clips and rigs are immutable and shared: adding a model again (its file changed) makes new ones, and whoever holds
/// an old one can keep reading it.
/// @par Thread safety
/// Not thread-safe: the main thread. The clips and rigs it returns may be read from any thread.
class AnimationLibrary
{
public:
    /// @brief Adds (or replaces) a model's animations, skins and nodes. A model with neither animations, skins nor
    ///        morph targets isn't kept.
    /// @param model        The imported model.
    /// @param meshIds      One ID per `model.meshes` (AssetManager::meshIds()).
    /// @param animationIds One ID per `model.animations` (AssetManager::animationIds()), or empty to leave its
    ///                     animations out.
    void addModel(const Assets::ImportedModel& model, std::span<const AssetId> meshIds,
                  std::span<const AssetId> animationIds);

    /// @brief An animation.
    /// @param id Its ID.
    /// @return The clip, or null if no added model has it.
    [[nodiscard]] std::shared_ptr<const Clip> clip(AssetId id) const;

    /// @brief The rig of the model a mesh belongs to.
    /// @param mesh The mesh's ID.
    /// @return The rig, or null if no added model has it.
    [[nodiscard]] std::shared_ptr<const Rig> rigOfMesh(AssetId mesh) const;

    /// @brief Forgets everything.
    void clear();

private:
    std::unordered_map<AssetId, std::shared_ptr<const Clip>> m_clips;
    std::unordered_map<AssetId, std::shared_ptr<const Rig>> m_rigs; ///< By mesh.
};
} // namespace Meow2::Animation
