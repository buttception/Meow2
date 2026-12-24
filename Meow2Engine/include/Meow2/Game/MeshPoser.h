#pragma once

/// @file
/// @brief MeshPoser: bends the scene's skinned and morphing meshes on the GPU to where their joints are.

#include <Meow2/Animation/AnimationLibrary.h>
#include <Meow2/Animation/AnimationSystem.h>
#include <Meow2/Core/Log/Logger.h>
#include <Meow2/Graphics/Renderer/GpuScene.h>
#include <Meow2/Graphics/Renderer/SceneModel.h>
#include <Meow2/Scene/Scene.h>

#include <cstdint>
#include <optional>
#include <unordered_map>
#include <vector>

namespace Meow2::Game
{
/// @brief Gives every entity with a SkinnedMesh its own copies of its mesh's bending parts, and poses them.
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
        std::uint32_t source = 0;  ///< The mesh.
        Renderer::PosedPart posed; ///< Its copy, as last posed.
        std::uint64_t seen = 0;    ///< The update() that last posed it.
    };

    Renderer::GpuScene& m_gpu;
    Log::Logger& m_log;
    std::unordered_map<entt::entity, std::vector<Copy>> m_copies;
    std::vector<Math::Mat4> m_joints; ///< Reused.
    std::uint64_t m_update = 0;       ///< Counts update() calls.
    bool m_warned = false;            ///< The log was told that copies ran out.
};
} // namespace Meow2::Game
