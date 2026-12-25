#pragma once

/// @file
/// @brief MeshPoser: bends the scene's skinned and morphing meshes on the GPU to where their joints are.

#include <Meow2/Animation/AnimationLibrary.h>
#include <Meow2/Animation/AnimationSystem.h>
#include <Meow2/Core/Log/Logger.h>
#include <Meow2/Graphics/Renderer/GpuScene.h>
#include <Meow2/Graphics/Renderer/SceneModel.h>
#include <Meow2/Math/Bounds.h>
#include <Meow2/Math/Types.h>
#include <Meow2/Scene/Scene.h>

#include <cstdint>
#include <memory>
#include <optional>
#include <unordered_map>
#include <vector>

namespace Meow2::Game
{
/// @brief Gives every entity with a SkinnedMesh its own copies of its mesh's bending parts, and poses them.
///
/// An Animator that's posed only every few updates (Animation::PoseRate) has its meshes glide from pose to pose, and
/// keep the last one while nobody sees them.
///
/// Call update() each frame once the transforms are up to date, then pass lookup() to Renderer::gatherInstances().
/// @par Lifetime
/// The GPU scene must outlive its use; destroying the poser touches nothing (the copies belong to the GPU scene). Call
/// clear() to go on with another scene and the same GPU scene.
/// @par Thread safety
/// Not thread-safe: use it on the main thread, like the scene.
class MeshPoser
{
public:
    /// @brief Makes one for a GPU scene.
    /// @param gpu Where the meshes are.
    /// @param log Told once when a mesh can't bend.
    MeshPoser(Renderer::GpuScene& gpu, Log::Logger& log);

    /// @brief Poses every skinned mesh as its joints and weights are now, and gives back the copies of those gone.
    /// @param scene      The scene, after TransformHierarchy::update().
    /// @param animations Its animation system: finds the joints.
    /// @param library    The models' skins.
    /// @param meshes     The GPU parts of each mesh.
    void update(Scene::Scene& scene, Animation::AnimationSystem& animations, const Animation::AnimationLibrary& library,
                const Renderer::RenderMeshes& meshes);

    /// @brief Where a model's bending meshes are, all together.
    /// @param root Their SkinnedMesh::root.
    /// @return A sphere around them in the root's space, as of their last pose; empty when nothing was posed.
    [[nodiscard]] std::optional<Math::Sphere> reachOf(entt::entity root) const;

    /// @brief How a part is posed.
    /// @param entity The entity.
    /// @param mesh   Its part (GpuSubmesh::mesh).
    /// @return Its copy and pose; empty when it isn't bent.
    [[nodiscard]] std::optional<Renderer::PosedPart> find(entt::entity entity, std::uint32_t mesh) const;

    /// @brief find() as gatherInstances() takes it. Valid as long as the poser.
    /// @return The function.
    [[nodiscard]] Renderer::PoseLookup lookup() const;

    /// @brief Gives back every copy: the scene has been replaced.
    void clear();

private:
    /// @brief One part's copy. Plain data.
    struct Copy
    {
        Math::Mat4 toRoot{};       ///< Of a held shape: DeformedPose::world relative to the root it was posed under.
        std::uint32_t source = 0;  ///< The mesh.
        Renderer::PosedPart posed; ///< Its copy, as last posed.
        std::uint64_t seen = 0;    ///< The update() that last posed it.
    };

    /// @brief A mesh between two poses of its joints. Plain data.
    struct Glide
    {
        std::vector<Math::Mat4> from;  ///< Joint matrices relative to the root, where it started.
        std::vector<Math::Mat4> to;    ///< And the last pose.
        std::vector<Math::Mat4> shown; ///< In between, as last drawn.
        std::uint64_t posedAt = 0;     ///< Animation::PoseTurn::posedAt of `to`.
        std::uint64_t seen = 0;        ///< The update() that last used it.
        bool unseen = false;           ///< Nobody saw `shown`, so the next one shown needn't start from it.
    };

    /// @brief reachOf() one root. Plain data.
    struct Reach
    {
        Math::Sphere sphere;    ///< Relative to the root.
        std::uint64_t seen = 0; ///< The update() that last changed it.
    };

    /// @brief Works out m_joints of a mesh whose Animator isn't posed every update.
    /// @return Whether they changed; false: the last ones will do. Empty: such a pose can't glide.
    std::optional<bool> glide(entt::entity entity, const Animation::SkinnedMesh& skinned,
                              const Animation::PoseTurn& turn, const Math::Mat4& root,
                              Animation::AnimationSystem& animations, const std::shared_ptr<const Animation::Rig>& rig);

    /// @brief Puts the joints a glide last showed into the world, in m_joints.
    /// @param glide The glide.
    /// @param root  The root's matrix now.
    void placeJoints(const Glide& glide, const Math::Mat4& root);
    /// @brief Adds a pose to its root's reach.
    void extendReach(entt::entity root, const Math::Mat4& rootWorld, const Math::Mat4& pose);

    Renderer::GpuScene& m_gpu;
    Log::Logger& m_log;
    std::unordered_map<entt::entity, std::vector<Copy>> m_copies;
    std::unordered_map<entt::entity, Glide> m_glides;  ///< By the mesh's entity.
    std::unordered_map<entt::entity, Reach> m_reaches; ///< By SkinnedMesh::root.
    std::vector<Math::Mat4> m_joints;                  ///< Reused.
    std::uint64_t m_update = 0;                        ///< Counts update() calls.
    bool m_warned = false;                             ///< The log was told that copies ran out.
};
} // namespace Meow2::Game
