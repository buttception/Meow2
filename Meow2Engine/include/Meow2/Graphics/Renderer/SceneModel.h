/// @file
/// @brief Imported models in the Scene and on the GPU: the MeshRenderer component, uploading a model's meshes,
///        materials and textures to a GpuScene, making its entities, and gathering what to draw.

#pragma once

#include <Meow2/Assets/AssetManager.h>
#include <Meow2/Assets/Gltf/GltfImporter.h>
#include <Meow2/Assets/Texture/TextureCache.h>
#include <Meow2/Core/Id/Uuid.h>
#include <Meow2/Core/Id/UuidGenerator.h>
#include <Meow2/Core/Jobs/JobSystem.h>
#include <Meow2/Core/Log/Logger.h>
#include <Meow2/Core/Result.h>
#include <Meow2/Graphics/Renderer/GpuScene.h>
#include <Meow2/Math/Bounds.h>
#include <Meow2/Scene/ComponentRegistry.h>
#include <Meow2/Scene/Scene.h>
#include <Meow2/Scene/TransformHierarchy.h>

#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <unordered_map>
#include <utility>
#include <vector>

namespace Meow2::Renderer
{
/// @brief Draws an entity with a mesh at its WorldTransform. Plain data.
///
/// Refers to the mesh by AssetId, never by a GPU index, so it means the same in every app and after a backend switch.
struct MeshRenderer
{
    AssetId mesh{}; ///< Which mesh; looked up in RenderMeshes. Whether it moves is LocalTransform::mobility.
    /// Material overrides by slot (Unreal's material slots): `materials[s]`, a material asset (`.m2material`), draws
    /// the mesh's parts from slot `s` (GpuSubmesh::slot) instead of their own material; an invalid ID or a slot past
    /// the end keeps the mesh's own.
    std::vector<AssetId> materials{};
};

/// @brief Finds the GPU material (GpuScene::addMaterial()) a material asset is drawn with; empty if it isn't loaded.
using MaterialLookup = std::function<std::optional<std::uint32_t>(AssetId)>;

/// @brief GpuSubmesh::slot of a part that isn't a model's (the floating mesh shown for a missing one): no override.
inline constexpr std::uint32_t c_noMaterialSlot = 0xFFFFFFFFU;

/// @brief The material slot of a primitive: its material's index, or for one that names none the slot after the model's
///        materials (slot 0 of a model without any), so its default material can be overridden too.
/// @param material      ImportedPrimitive::material: an index, or negative for none.
/// @param materialCount How many materials the model has.
/// @return The slot MeshRenderer::materials overrides it by.
[[nodiscard]] constexpr std::uint32_t materialSlotOf(std::int32_t material, std::size_t materialCount)
{
    const bool named = material >= 0 && static_cast<std::size_t>(material) < materialCount;
    return named ? static_cast<std::uint32_t>(material) : static_cast<std::uint32_t>(materialCount);
}

/// @brief One part of a mesh on the GPU: a GpuScene mesh and the material it's drawn with. Plain data.
struct GpuSubmesh
{
    std::uint32_t mesh = 0;                ///< From GpuScene::addMesh().
    std::uint32_t material = 0;            ///< From GpuScene::addMaterial().
    std::uint32_t slot = c_noMaterialSlot; ///< Its material slot (materialSlotOf()), for overrides.
    Math::Aabb bounds{};                   ///< Its box in model space.
};

/// @brief Which GPU meshes draw each mesh AssetId.
/// @par Thread safety
/// Not thread-safe while it changes; any thread may read it while it doesn't.
class RenderMeshes
{
public:
    /// @brief Adds (or replaces) a mesh's parts.
    /// @param mesh  The mesh.
    /// @param parts Its parts.
    void add(AssetId mesh, std::vector<GpuSubmesh> parts);

    /// @brief A mesh's parts.
    /// @param mesh The mesh.
    /// @return Its parts; empty if it isn't known.
    [[nodiscard]] std::span<const GpuSubmesh> find(AssetId mesh) const;

    /// @brief Whether a mesh is known, one without any parts (a model of lines only) included.
    /// @param mesh The mesh.
    /// @return True if add() was called for it.
    [[nodiscard]] bool contains(AssetId mesh) const
    {
        return m_meshes.contains(mesh);
    }

    /// @brief Sets what's drawn for meshes that aren't known (addMissingMesh()).
    /// @param sign Its parts.
    void setMissing(std::vector<GpuSubmesh> sign)
    {
        m_missing = std::move(sign);
    }

    /// @brief What's drawn for meshes that aren't known.
    /// @return The sign's parts, or none if nothing is.
    [[nodiscard]] std::span<const GpuSubmesh> missing() const
    {
        return m_missing;
    }

    /// @brief How many meshes it knows.
    /// @return The count.
    [[nodiscard]] std::size_t size() const
    {
        return m_meshes.size();
    }

private:
    std::unordered_map<AssetId, std::vector<GpuSubmesh>> m_meshes;
    std::vector<GpuSubmesh> m_missing; ///< setMissing().
};

/// @brief The word ERROR as a mesh of solid letters, 1.52 units wide and centred, readable from -Z and from +Z when a
///        plate stands between the two (addMissingMesh() adds one).
/// @return The mesh.
[[nodiscard]] MeshData makeErrorSign();

/// @brief Uploads the ERROR sign, in the glowing squares of missingTextureMaterial(), gatherInstances() draws where an
/// entity's model doesn't exist, if some
///        MeshRenderer of the scene needs it and it isn't there yet. Call it once the scene's models are uploaded.
/// @param scene  The scene. Not changed.
/// @param gpu    Where to upload.
/// @param meshes The meshes that are there; receives the sign.
/// @return An error if the GPU scene is full or the device refused.
[[nodiscard]] Result<void> addMissingMesh(Scene::Scene& scene, GpuScene& gpu, RenderMeshes& meshes);

/// @brief What to draw for an entity's mesh, and where. Plain data.
struct PlacedParts
{
    std::span<const GpuSubmesh> parts{}; ///< The mesh's parts, or the ERROR sign; valid as long as the RenderMeshes.
    Math::Mat4 world{};                  ///< Object to world.
    bool missing = false;                ///< Whether it's the sign.
};

/// @brief An entity's mesh parts at its place. A mesh that isn't there gives the ERROR sign: floating a little above
///        the entity's position, upright and always the same size, because models are often scaled a hundredfold.
/// @param meshes   The meshes.
/// @param renderer The entity's MeshRenderer.
/// @param world    Its world matrix.
/// @return The parts; none for a MeshRenderer that names no mesh.
[[nodiscard]] PlacedParts placedParts(const RenderMeshes& meshes, const MeshRenderer& renderer,
                                      const Math::Mat4& world);

/// @brief How uploadModel() cooks a model's textures. Plain data.
struct TextureCooking
{
    bool compress = false;                 ///< BC7 for colour and data, BC5 for normal maps; false keeps RGBA8.
    Assets::TextureCache* cache = nullptr; ///< Keeps cooked textures between runs; null cooks every time.
    Jobs::JobSystem* jobs = nullptr;       ///< Cooks the textures in parallel; null cooks them on the calling thread.
                                           ///< It prepares the meshes too.
    /// @brief Told how much is done, 0 to 1; returning false stops the upload, which then fails with Cancelled. Called
    ///        from the jobs' threads too, several at once.
    std::function<bool(double done)> progress{};
};

/// @brief Uploads a model's meshes, materials and the textures they use to a GpuScene.
///
/// Each mesh gets the ID given in `meshIds` (stable ones from AssetManager::meshIds(), so scenes can refer to them), or
/// a new AssetId when `meshIds` is empty. Textures the materials don't use aren't uploaded. A texture or material that
/// can't be added is logged and drawn without, so one bad image doesn't lose the model.
/// @param scene  Where to upload.
/// @param model  What to upload.
/// @param ids    Makes the mesh IDs.
/// @param meshes Receives each mesh's parts.
/// @param log    Receives what was skipped.
/// @param cooking How textures are cooked: each image once per kind it's used as (colour, data, normal map).
/// @param meshIds One ID per mesh of `model`, or empty to make new ones.
/// @return The AssetId of each of `model.meshes`, in order; an error if a mesh can't be uploaded (the GPU scene is
///         full, or the device refused).
[[nodiscard]] Result<std::vector<AssetId>> uploadModel(GpuScene& scene, const Assets::ImportedModel& model,
                                                       UuidGenerator& ids, RenderMeshes& meshes, Log::Logger& log,
                                                       const TextureCooking& cooking = {},
                                                       std::span<const AssetId> meshIds = {});

/// @brief Makes an entity per node of a model, with its local transform, parent and MeshRenderer.
/// @param scene     The scene.
/// @param hierarchy Its transform hierarchy.
/// @param model     The model.
/// @param meshIds   From uploadModel().
/// @param parent    The entity the model's roots hang under; entt::null for none.
/// @return The entities, one per `model.nodes`, in order.
/// @pre `meshIds` has one ID per mesh of `model` (asserted).
std::vector<entt::entity> instantiateModel(Scene::Scene& scene, Scene::TransformHierarchy& hierarchy,
                                           const Assets::ImportedModel& model, std::span<const AssetId> meshIds,
                                           entt::entity parent = entt::null);

/// @brief Every enabled Light with a WorldTransform, for GpuScene::setLights(). The transform's scale is ignored.
/// @param scene The scene, after TransformHierarchy::update(). Not changed (see gatherInstances()).
/// @param out   Cleared, then filled.
void gatherLights(Scene::Scene& scene, std::vector<LightDesc>& out);

/// @brief A mesh part bent for one entity: what to draw instead of the part. Plain data.
struct PosedPart
{
    std::uint32_t mesh = 0; ///< From GpuScene::acquireDeformedMesh().
    DeformedPose pose{};    ///< From GpuScene::setPose().
};

/// @brief Finds how an entity's mesh part (a GpuSubmesh::mesh) is posed; empty for one drawn as it is.
using PoseLookup = std::function<std::optional<PosedPart>(entt::entity, std::uint32_t)>;

/// @brief One InstanceDesc per part of every entity with a MeshRenderer and a WorldTransform, in a stable order (the
///        component storage's), so GpuScene::setInstances() keeps each part in the same slot from call to call.
/// @param scene  The scene, after TransformHierarchy::update(). Not changed (non-const: EnTT views of const
///               components need an allocator with a default constructor, which the scene's hasn't).
/// @param meshes The GPU parts of each mesh.
/// @param out    Cleared, then filled.
/// @param entities Cleared, then filled with each instance's entity, in the same order (several parts of one mesh give
///                 several entries); null to skip. The editor maps a picked instance back to its entity with it.
/// @param materialOf The GPU material of a material asset, for MeshRenderer::materials overrides (MaterialLibrary);
///                   empty, or a material it doesn't know, keeps each part's own material.
/// @param poseOf How a part that bends is posed (Game::MeshPoser); empty draws every mesh as it is. Posed parts are
///               always movable.
/// @return A box around everything gathered, in world space; empty when nothing was.
std::optional<Math::Aabb> gatherInstances(Scene::Scene& scene, const RenderMeshes& meshes,
                                          std::vector<InstanceDesc>& out, std::vector<entt::entity>* entities = nullptr,
                                          const MaterialLookup& materialOf = {}, const PoseLookup& poseOf = {});
/// @brief Registers the renderer's scene components for scene files and the Inspector: `MeshRenderer`, and the
///        sprites' (registerSpriteComponents()).
/// @param registry Where.
void registerRenderComponents(Scene::ComponentRegistry& registry);

/// @brief A model a scene uses, imported and ready to upload. Plain data.
struct SceneModelImport
{
    AssetId model;                       ///< The model asset.
    Assets::ImportedModel data;          ///< Its contents.
    std::vector<AssetId> meshIds;        ///< Its stable mesh IDs (AssetManager::meshIds()), one per `data.meshes`.
    std::vector<AssetId> animationIds{}; ///< Likewise its animations' (AssetManager::animationIds()); empty when they
                                         ///< can't be kept.
};

/// @brief The models a scene's MeshRenderers need that aren't on the GPU yet. Plain data.
struct SceneModels
{
    std::vector<SceneModelImport> models; ///< Each model once.
    std::vector<std::string> warnings;    ///< Meshes or models that couldn't be found or imported, one line each.
};

/// @brief The models a scene needs that a RenderMeshes doesn't have yet, found but not read. Plain data.
struct SceneModelPlan
{
    std::vector<AssetId> models;       ///< Each model once.
    std::vector<std::string> warnings; ///< Meshes and animations no model file has, one line each.
};

/// @brief Finds the models a scene needs: the first half of importSceneModels(), which touches the scene.
/// @param scene      The scene.
/// @param assets     Finds the models by their mesh and animation IDs.
/// @param meshes     What's loaded already; its meshes' models are left out.
/// @param animations Animations needed too (by AssetId).
/// @return The models to read.
[[nodiscard]] SceneModelPlan planSceneModels(Scene::Scene& scene, const Assets::AssetManager& assets,
                                             const RenderMeshes& meshes, std::span<const AssetId> animations = {});

/// @brief Reads the models planSceneModels() found: the second half of importSceneModels(), which touches no scene, so
///        it may run on another thread while a scene plays.
/// @param plan     The models.
/// @param assets   Reads them.
/// @param log      Receives the importer's warnings.
/// @param jobs     Decodes images in parallel (called from one of its threads); null: one after another.
/// @param progress Called before each model and once at the end with how much is done, 0 to 1; it returns whether to go
///                 on. Null: all are read.
/// @return The models read (fewer when `progress` stopped it), with the plan's warnings and new ones.
/// @note Thread-safe, as the AssetManager and its files are.
[[nodiscard]] SceneModels readSceneModels(const SceneModelPlan& plan, Assets::AssetManager& assets, Log::Logger& log,
                                          Jobs::JobSystem* jobs = nullptr,
                                          const std::function<bool(double done)>& progress = {});

/// @brief What loadSceneModels() did. Plain data.
struct SceneModelsReport
{
    std::size_t models = 0;            ///< Model files imported and uploaded.
    std::size_t meshes = 0;            ///< Meshes now known to RenderMeshes.
    std::vector<std::string> warnings; ///< Meshes or models that couldn't be found or loaded, one line each.
};

/// @brief An imported model's stable animation IDs (AssetManager::animationIds()).
/// @param assets  Keeps them.
/// @param modelId The model asset.
/// @param model   Its contents.
/// @return One per `model.animations`, or an error.
[[nodiscard]] Result<std::vector<AssetId>> animationIds(Assets::AssetManager& assets, AssetId modelId,
                                                        const Assets::ImportedModel& model);

/// @brief Imports every model a loaded scene's MeshRenderers refer to and that `meshes` doesn't hold yet.
///
/// Each mesh ID is looked up in the asset manager (a model's `.meta` lists its mesh IDs, AssetManager::meshIds()), and
/// its model imported once. A mesh whose model isn't found is reported and won't be drawn. No GPU work: count the
/// instances with sceneInstanceCount() to size a GpuScene, then call uploadSceneModels().
/// @param scene  The scene (its MeshRenderers).
/// @param assets Finds models by mesh ID; their `.meta` files must be registered (AssetManager::scan()).
/// @param meshes What's on the GPU already.
/// @param log    Receives import warnings.
/// @param jobs   Decodes each model's images in parallel (importGltf()); null decodes them on the calling thread.
/// @param animations Animations whose models are needed too, although the scene may draw none of their meshes.
/// @return The models.
[[nodiscard]] SceneModels importSceneModels(Scene::Scene& scene, Assets::AssetManager& assets,
                                            const RenderMeshes& meshes, Log::Logger& log,
                                            Jobs::JobSystem* jobs = nullptr, std::span<const AssetId> animations = {});

/// @brief How many GPU instances the scene's MeshRenderers make: the parts of each one's mesh, from `models` or from
///        `meshes` (what's uploaded already). For GpuSceneDesc::instanceCapacity.
/// @param scene  The scene.
/// @param models From importSceneModels().
/// @param meshes What's on the GPU already.
/// @return The count.
[[nodiscard]] std::uint32_t sceneInstanceCount(Scene::Scene& scene, const SceneModels& models,
                                               const RenderMeshes& meshes);

/// @brief Uploads imported models with their stable mesh IDs.
/// @param gpu     Where to upload.
/// @param models  From importSceneModels().
/// @param meshes  Receives the meshes.
/// @param ids     For uploadModel().
/// @param log     Receives what was skipped.
/// @param cooking How textures are cooked.
/// @return Nothing, or the first upload error (the GPU scene is full, or the device refused).
[[nodiscard]] Result<void> uploadSceneModels(GpuScene& gpu, const SceneModels& models, RenderMeshes& meshes,
                                             UuidGenerator& ids, Log::Logger& log, const TextureCooking& cooking = {});

/// @brief importSceneModels() then uploadSceneModels(), so a scene file opens with its meshes. Meshes already in
///        `meshes` are skipped, so calling it again after adding entities uploads only what's new.
/// @param gpu     Where to upload.
/// @param scene   The scene (its MeshRenderers).
/// @param assets  Finds models by mesh ID; their `.meta` files must be registered (AssetManager::scan()).
/// @param meshes  Receives the uploaded meshes.
/// @param ids     For uploadModel().
/// @param log     Receives import warnings.
/// @param cooking How textures are cooked.
/// @return What was loaded, or the first upload error (the GPU scene is full, or the device refused).
[[nodiscard]] Result<SceneModelsReport> loadSceneModels(GpuScene& gpu, Scene::Scene& scene,
                                                        Assets::AssetManager& assets, RenderMeshes& meshes,
                                                        UuidGenerator& ids, Log::Logger& log,
                                                        const TextureCooking& cooking = {});
} // namespace Meow2::Renderer
