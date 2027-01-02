/// @file
/// @brief MaterialLibrary: material assets (`.m2material`) and the textures they use, loaded into a GpuScene.

#pragma once

#include <Meow2/Assets/Material/MaterialFile.h>
#include <Meow2/Core/Id/Uuid.h>
#include <Meow2/Core/Log/Logger.h>
#include <Meow2/Core/Result.h>
#include <Meow2/Graphics/Renderer/GpuScene.h>
#include <Meow2/Graphics/Renderer/SceneModel.h>

#include <cstdint>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace Meow2::Assets
{
class AssetManager;
} // namespace Meow2::Assets

namespace Meow2::Jobs
{
class JobSystem;
} // namespace Meow2::Jobs

namespace Meow2::Renderer
{
/// @brief What a MaterialLibrary works with. Plain data.
struct MaterialLibraryDeps
{
    GpuScene& gpu;                      ///< Where materials and textures go. Must outlive the library.
    const Assets::AssetManager& assets; ///< Finds material and texture files by ID. Must outlive the library.
    Jobs::JobSystem* jobs = nullptr;    ///< Cooks textures in parallel; null cooks on the calling thread.
    Log::Logger& log;                   ///< Receives materials that can't be loaded (once each).
};

/// @brief Material assets on the GPU: each material (or material instance) the scene uses becomes one GPU material,
///        made from its resolved values (Assets::resolveMaterial()) and its textures (Assets::loadTexture(), with each
///        texture's own import settings), each texture uploaded once however many materials use it.
///
/// - **Overrides:** MeshRenderer::materials name material assets by slot; prepare() loads the ones a scene uses, and
///   lookup() is what gatherInstances() asks for their GPU materials.
/// - **Edits:** materialChanged() rebuilds a material in place (GpuScene::setMaterial()), and every loaded instance
///   whose parent chain includes it, so editing a parent shows on its instances at once. textureChanged() uploads a
///   texture again (its file or its settings changed) and rebuilds the materials that use it; the old GPU copy stays
///   until the scene is cleared, as model hot reload does.
/// - **Failures** (a missing file, a parent loop, a broken texture) are logged once per material and the parts keep
///   their own material; a later materialChanged() tries again.
/// @par Thread safety
/// Not thread-safe; the thread that draws (it uses the GpuScene).
class MaterialLibrary
{
public:
    /// @brief An empty library.
    /// @param deps What it works with.
    explicit MaterialLibrary(const MaterialLibraryDeps& deps);

    /// @brief A material asset's GPU material, loading it (and its textures) the first time.
    /// @param material The material's asset ID.
    /// @return Its index for InstanceDesc::material, or why it can't be loaded.
    [[nodiscard]] Result<std::uint32_t> require(AssetId material);

    /// @brief A loaded material's GPU material.
    /// @param material The material's asset ID.
    /// @return Its index, or empty if it isn't loaded (or failed to).
    [[nodiscard]] std::optional<std::uint32_t> find(AssetId material) const;

    /// @brief Loads every material the scene's MeshRenderers override with that isn't loaded yet. Cheap when
    ///        nothing's new, so it can run every frame before gatherInstances().
    /// @param scene The scene.
    void prepare(Scene::Scene& scene);

    /// @brief A material file changed (edited, saved, reverted): rebuilds it and every loaded material that has it in
    ///        its parent chain. A material that failed before is tried again.
    /// @param material The material's asset ID.
    void materialChanged(AssetId material);

    /// @brief A texture's file or import settings changed: uploads it again and rebuilds the materials that use it.
    /// @param texture The texture's asset ID.
    void textureChanged(AssetId texture);

    /// @brief Cooks textures on other jobs from now on: a library filled on a loading thread, with that thread's jobs,
    ///        goes on with the app's.
    /// @param jobs The job system; null cooks on the calling thread.
    void setJobs(Jobs::JobSystem* jobs)
    {
        m_deps.jobs = jobs;
    }

    /// @brief The lookup gatherInstances() takes: find() on this library.
    /// @return The lookup; valid while the library lives.
    [[nodiscard]] MaterialLookup lookup() const;

    /// @brief How many materials are loaded.
    /// @return The count.
    [[nodiscard]] std::size_t size() const
    {
        return m_materials.size();
    }

    /// @brief A texture asset's GPU texture, uploading it the first time.
    /// @param texture The texture's asset ID.
    /// @return Its index for MaterialTexture::texture, or why it can't be loaded.
    [[nodiscard]] Result<std::uint32_t> requireTexture(AssetId texture);

private:
    /// @brief One loaded material.
    struct Entry
    {
        std::uint32_t gpu = 0;           ///< Its GPU material.
        std::vector<AssetId> chain{};    ///< It and its parents, itself first.
        std::vector<AssetId> textures{}; ///< The textures it uses.
    };

    /// @brief Resolves a material and builds its GPU parameters, recording its chain and textures.
    [[nodiscard]] Result<MaterialDesc> build(AssetId material, Entry& entry);

    MaterialLibraryDeps m_deps;
    std::unordered_map<AssetId, Entry> m_materials;        ///< Loaded materials.
    std::unordered_map<AssetId, std::uint32_t> m_textures; ///< Uploaded textures.
    std::unordered_set<AssetId> m_failed;                  ///< Materials that couldn't be loaded (reported once).
};
} // namespace Meow2::Renderer
