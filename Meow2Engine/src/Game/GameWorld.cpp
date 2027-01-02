/// @file
/// @brief GameWorld (GameWorld.h).

#include <Meow2/Assets/Gltf/GltfImporter.h>
#include <Meow2/Core/Memory/GlobalTracking.h>
#include <Meow2/Game/GameWorld.h>
#include <Meow2/GameUi/UiEffects.h>
#include <Meow2/GameUi/UiFollow.h>
#include <Meow2/Math/Camera.h>
#include <Meow2/Math/Quaternion.h>
#include <Meow2/Scene/Camera.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <format>
#include <string>
#include <unordered_set>
#include <utility>

namespace Meow2::Game
{
GameWorld::GameWorld(const GameWorldDeps& deps)
    : m_deps(deps)
    , m_prefabs(std::make_unique<Assets::PrefabLibrary>(Assets::PrefabLibraryDeps{
          .assets = deps.assets, .components = deps.components, .ids = deps.ids, .jobs = deps.jobs, .log = deps.log}))
    , m_nebulas(&deps.jobs)
    , m_compute([this](AssetId program) { return computeSource(program); })
{
    adopt(makeScene());
}

/// @brief A scene read but not shown: its entities, and the models it needs, found and then read.
struct GameWorld::LoadedScene
{
    std::string name;                    ///< Its path, for messages.
    Fresh fresh;                         ///< The scene.
    Assets::SceneReadReport report;      ///< What reading it said.
    std::vector<AssetId> animations;     ///< The animations it plays.
    Renderer::SceneModelPlan plan;       ///< The models to read.
    Renderer::SceneModels models;        ///< The models, after readModels().
    double readSeconds = 0.0;            ///< How long reading them took.
    const GameWorldDeps* deps = nullptr; ///< The world's.
    std::optional<std::string> text;     ///< Its text, when that isn't what the file holds.

    // What prepare() makes.
    std::unique_ptr<Renderer::GpuScene> gpu;              ///< From giveGpu().
    Renderer::RenderMeshes meshes;                        ///< The models' meshes in it.
    Physics::CollisionMeshes collisionMeshes;             ///< The models' meshes for Colliders.
    std::unordered_set<AssetId> failedTextures;           ///< Textures that can't be loaded.
    std::shared_ptr<const Assets::FontAsset> defaultFont; ///< The cooked default font, once there is one.
    std::unique_ptr<Renderer::MaterialLibrary> materials; ///< Its materials and textures; goes before the GPU scene.
    std::unique_ptr<Renderer::FontLibrary> fonts;         ///< Its fonts; likewise.
};

namespace
{
/// @brief Keeps a model's meshes as triangles for Colliders: all of a mesh's primitives as one list, since a Collider
///        uses the whole mesh, whatever its materials.
void addCollisionMeshes(Physics::CollisionMeshes& meshes, const Assets::ImportedModel& model,
                        std::span<const AssetId> meshIds)
{
    for (std::size_t i = 0; i < meshIds.size() && i < model.meshes.size(); ++i)
    {
        Physics::CollisionMesh mesh;
        for (const Assets::ImportedPrimitive& primitive : model.meshes[i].primitives)
        {
            const auto first = static_cast<std::uint32_t>(mesh.positions.size());
            mesh.positions.insert(mesh.positions.end(), primitive.positions.begin(), primitive.positions.end());
            for (const std::uint32_t index : primitive.indices)
            {
                mesh.indices.push_back(first + index);
            }
        }
        meshes.add(meshIds[i], std::move(mesh));
    }
}

/// @brief The assets of one kind a scene's components name, each once; an empty ID where a field is empty.
std::vector<AssetId> namedAssets(const Scene::Scene& scene, const Scene::ComponentRegistry& components,
                                 std::string_view kind)
{
    std::vector<AssetId> found;
    std::unordered_set<AssetId> seen;
    const auto& registry = scene.registry();
    for (const Scene::ComponentDesc& component : components.components())
    {
        // A Collider's texture holds heights, which the GPU never sees.
        if (component.setting || component.name.starts_with("Collider"))
        {
            continue;
        }
        for (const Scene::FieldDesc& field : component.fields)
        {
            if (field.type != Scene::FieldType::Asset || field.assetKind != kind)
            {
                continue;
            }
            for (const auto [entity, id] : registry.view<Scene::IdComponent>().each())
            {
                if (!component.has(registry, entity))
                {
                    continue;
                }
                const Scene::FieldValue value = field.get(component.get(registry, entity), scene);
                const auto* text = std::get_if<std::string>(&value); // an asset field is its ID as text, or ""
                const Result<Uuid> uuid = text != nullptr && !text->empty() ? Uuid::parse(*text) : Result<Uuid>{Uuid{}};
                const Result<AssetId> asset = uuid && uuid->isValid() ? AssetId::fromUuid(*uuid) : AssetId{};
                if (asset && seen.insert(*asset).second)
                {
                    found.push_back(*asset);
                }
            }
        }
    }
    return found;
}
} // namespace

void GameWorld::LoadedSceneDeleter::operator()(LoadedScene* scene) const
{
    // Straight back into the unique_ptr it was made with.
    const std::unique_ptr<LoadedScene> owned{scene};
}

GameWorld::Fresh GameWorld::makeScene() const
{
    Fresh fresh;
    fresh.scene = std::make_unique<Scene::Scene>(m_deps.ids, Memory::globalTracker(), m_deps.jobs.threadCount());
    fresh.hierarchy = std::make_unique<Scene::TransformHierarchy>(*fresh.scene, m_deps.jobs);
    fresh.animations =
        std::make_unique<Animation::AnimationSystem>(*fresh.scene, *fresh.hierarchy, m_animationLibrary, m_deps.jobs);
    m_deps.components.registerAll(*fresh.scene); // every pool before any job touches the scene (techstack.md §25)
    return fresh;
}

std::optional<ViewportCamera> GameWorld::gameCamera()
{
    const std::optional<entt::entity> main = Scene::findMainCamera(*m_scene);
    const std::optional<Math::Transform> transform = main ? Scene::cameraTransform(*m_scene, *main) : std::nullopt;
    if (!transform)
    {
        return std::nullopt;
    }
    const Math::CameraLens lens = m_scene->registry().get<Scene::Camera>(*main).lens;
    return ViewportCamera{.transform = m_cameraShake.apply(*transform, lens), .lens = lens};
}

void GameWorld::adopt(Fresh fresh)
{
    // The old hierarchy goes before its scene (it's connected to the scene's signals).
    m_animations = std::move(fresh.animations);
    m_animationLibrary.clear();
    m_effects.clear(); // its entities: the new scene's may have the same handles
    m_nebulas.clear();
    m_compute.clear();
    m_cameraShake.clear();
    m_poser.reset();
    m_hierarchy = std::move(fresh.hierarchy);
    m_scene = std::move(fresh.scene);
    m_meshes = {};
    m_meshNames.clear();
    m_materialSlots.clear();
    m_collisionMeshes.clear();
    m_materialLibrary.reset(); // the new scene's GPU scene starts empty: its materials are made again
    m_materialGpu = nullptr;
    m_models.clear();
    m_triedMeshes.clear();
    m_preparedPrefabs.clear();
    m_waitingUploads.clear();
    m_checkMissing = true;
    m_uiInteraction = {}; // its entities: the new scene's may have the same handles
    m_uiElements.clear();
    m_worldCanvases.clear();
    m_uiHeld.reset();
    m_uiEvents.clear();
    m_instances.clear();
    m_bounds = {.center = {0.0F, 0.0F, 0.0F}, .radius = 5.0F};
    ++m_revision;
    ++m_sceneCount;
}

Result<void> GameWorld::buildDefaultScene(Renderer::GpuScene* gpu)
{
    // One cube mesh; each colour is its own mesh asset (the same GPU mesh with another material).
    const auto makeMeshAsset = [&](const Math::Color& color, float roughness, std::string name) -> Result<AssetId>
    {
        const AssetId id = m_deps.ids.next<IdKind::Asset>();
        m_meshNames[id] = std::move(name);
        m_triedMeshes.insert(id); // made here: no model file has it
        if (gpu == nullptr)
        {
            return id;
        }
        Result<std::uint32_t> mesh = gpu->addMesh(Renderer::makeCube());
        if (!mesh)
        {
            return Unexpected<Error>{mesh.error()};
        }
        Result<std::uint32_t> material =
            gpu->addMaterial({.baseColorFactor = color, .metallic = 0.0F, .roughness = roughness});
        if (!material)
        {
            return Unexpected<Error>{material.error()};
        }
        m_meshes.add(id, {Renderer::GpuSubmesh{.mesh = *mesh,
                                               .material = *material,
                                               .bounds = {.center = {}, .extents = {0.5F, 0.5F, 0.5F}}}});
        return id;
    };
    const auto spawn = [&](const char* name, const Math::Transform& transform, AssetId mesh)
    {
        const entt::entity entity = m_scene->create(name);
        m_hierarchy->add(entity, transform);
        m_scene->registry().emplace<Renderer::MeshRenderer>(entity, Renderer::MeshRenderer{.mesh = mesh});
        return entity;
    };

    Result<AssetId> ground = makeMeshAsset({0.35F, 0.35F, 0.38F, 1.0F}, 0.9F, "Test scene: ground");
    if (!ground)
    {
        return Unexpected<Error>{ground.error()};
    }
    static_cast<void>(
        spawn("Ground", {.position = {0.0F, -0.55F, 0.0F}, .rotation = {}, .scale = {12.0F, 0.1F, 12.0F}}, *ground));
    constexpr std::array<Math::Color, 5> c_colors{Math::Color{0.9F, 0.15F, 0.2F, 1.0F},
                                                  {0.95F, 0.6F, 0.1F, 1.0F},
                                                  {0.2F, 0.75F, 0.3F, 1.0F},
                                                  {0.15F, 0.45F, 0.9F, 1.0F},
                                                  {0.6F, 0.25F, 0.85F, 1.0F}};
    for (std::size_t i = 0; i < c_colors.size(); ++i)
    {
        Result<AssetId> cube = makeMeshAsset(c_colors[i], 0.4F, std::format("Test scene: cube {}", i + 1));
        if (!cube)
        {
            return Unexpected<Error>{cube.error()};
        }
        const float x = (static_cast<float>(i) - 2.0F) * 2.0F;
        static_cast<void>(
            spawn("Cube", {.position = {x, 0.0F, 0.0F}, .rotation = {}, .scale = {1.0F, 1.0F, 1.0F}}, *cube));
    }

    // The game's main camera: 8 m back on -Z, a little up, looking at the cubes.
    const entt::entity camera = m_scene->create("Main camera");
    const Math::Vec3 eye{0.0F, 2.5F, -8.0F};
    const Math::Vec3 toCubes{-eye.x, -eye.y, -eye.z};
    m_hierarchy->add(camera, {.position = eye, .rotation = Math::lookRotation(toCubes)});
    m_scene->registry().emplace<Scene::Camera>(camera, Scene::Camera{.main = true});

    m_bounds = {.center = {0.0F, 0.0F, 0.0F}, .radius = std::sqrt(6.0F * 6.0F * 2.0F)}; // the slab's corners
    return {};
}

namespace
{
/// @brief A sprite quad's four corners in world space.
std::array<Math::Vec3, 4> quadCorners(const Renderer::SpriteQuad& quad)
{
    const Math::Vec3& o = quad.origin;
    const Math::Vec3& x = quad.axisX;
    const Math::Vec3& y = quad.axisY;
    return {Math::Vec3{o.x, o.y, o.z}, Math::Vec3{o.x + x.x, o.y + x.y, o.z + x.z},
            Math::Vec3{o.x + y.x, o.y + y.y, o.z + y.z}, Math::Vec3{o.x + x.x + y.x, o.y + x.y + y.y, o.z + x.z + y.z}};
}

/// @brief `box` grown to hold `other`, or `other` when there's no box yet.
Math::MinMax grow(const std::optional<Math::MinMax>& box, const Math::MinMax& other)
{
    if (!box)
    {
        return other;
    }
    return {.min = {std::min(box->min.x, other.min.x), std::min(box->min.y, other.min.y),
                    std::min(box->min.z, other.min.z)},
            .max = {std::max(box->max.x, other.max.x), std::max(box->max.y, other.max.y),
                    std::max(box->max.z, other.max.z)}};
}

/// @brief The sphere around a box.
Math::Sphere sphereAround(const Math::MinMax& box)
{
    const Math::Vec3 half{(box.max.x - box.min.x) * 0.5F, (box.max.y - box.min.y) * 0.5F,
                          (box.max.z - box.min.z) * 0.5F};
    return Math::Sphere{.center = {box.min.x + half.x, box.min.y + half.y, box.min.z + half.z},
                        .radius = std::max(std::sqrt(half.x * half.x + half.y * half.y + half.z * half.z), 0.01F)};
}
} // namespace

std::optional<Math::MinMax> spriteBounds(const Scene::Scene& scene, std::span<const Renderer::SpriteQuad> quads,
                                         entt::entity under)
{
    const std::array<entt::entity, 1> root{under};
    std::optional<Math::MinMax> box;
    for (const Renderer::SpriteQuad& quad : quads)
    {
        if (under != entt::null && !underSelection(scene, static_cast<entt::entity>(quad.entity), root))
        {
            continue;
        }
        for (const Math::Vec3& corner : quadCorners(quad))
        {
            box = grow(box, Math::MinMax{.min = corner, .max = corner});
        }
    }
    return box;
}

bool underSelection(const Scene::Scene& scene, entt::entity entity, std::span<const entt::entity> roots)
{
    const auto& registry = scene.registry();
    for (entt::entity at = entity; at != entt::null && registry.valid(at);)
    {
        if (std::ranges::find(roots, at) != roots.end())
        {
            return true;
        }
        const auto* parent = registry.try_get<Scene::Parent>(at);
        at = parent != nullptr ? parent->entity : entt::null;
    }
    return false;
}

std::vector<std::uint32_t> selectedSpriteEntities(const Scene::Scene& scene,
                                                  std::span<const Renderer::SpriteQuad> quads,
                                                  std::span<const EntityId> selected)
{
    std::vector<entt::entity> roots;
    for (const EntityId id : selected)
    {
        if (const std::optional<entt::entity> entity = scene.find(id))
        {
            roots.push_back(*entity);
        }
    }
    std::vector<std::uint32_t> found;
    if (roots.empty())
    {
        return found;
    }
    // A Tilemap's tiles and a 9-slice's cells share their entity: each entity is asked once (a set, not a list, so
    // thousands of separate sprites don't make it quadratic).
    std::unordered_set<std::uint32_t> asked;
    for (const Renderer::SpriteQuad& quad : quads)
    {
        if (asked.insert(quad.entity).second && underSelection(scene, static_cast<entt::entity>(quad.entity), roots))
        {
            found.push_back(quad.entity);
        }
    }
    return found;
}

std::vector<std::uint32_t> selectedSpriteEntities(const Scene::Scene& scene, const Renderer::SpriteList& sprites,
                                                  std::span<const EntityId> selected)
{
    std::vector<std::uint32_t> found = selectedSpriteEntities(scene, sprites.sprites, selected);
    for (const Renderer::SpriteLayer& layer : sprites.layers)
    {
        const std::vector<std::uint32_t> inLayer = selectedSpriteEntities(scene, layer.sprites, selected);
        found.insert(found.end(), inLayer.begin(), inLayer.end());
    }
    if (selected.empty())
    {
        return found;
    }
    // A map once, by its entity: walking its tiles would cost a big level every frame.
    std::vector<entt::entity> roots;
    for (const EntityId id : selected)
    {
        if (const std::optional<entt::entity> entity = scene.find(id))
        {
            roots.push_back(*entity);
        }
    }
    const auto addMaps = [&](std::span<const std::shared_ptr<const Renderer::SpriteTilemap>> maps)
    {
        for (const std::shared_ptr<const Renderer::SpriteTilemap>& map : maps)
        {
            if (underSelection(scene, static_cast<entt::entity>(map->entity), roots))
            {
                found.push_back(map->entity);
            }
        }
    };
    addMaps(sprites.tilemaps);
    for (const Renderer::SpriteLayer& layer : sprites.layers)
    {
        addMaps(layer.tilemaps);
    }
    return found;
}

std::optional<Math::MinMax> spriteBounds(const Scene::Scene& scene, const Renderer::SpriteList& sprites,
                                         entt::entity under)
{
    // Layers count where they were placed: what the editor view shows and frames.
    std::optional<Math::MinMax> box = spriteBounds(scene, sprites.sprites, under);
    const std::array<entt::entity, 1> root{under};
    const auto addMaps = [&](std::span<const std::shared_ptr<const Renderer::SpriteTilemap>> maps)
    {
        for (const std::shared_ptr<const Renderer::SpriteTilemap>& map : maps)
        {
            if (under == entt::null || underSelection(scene, static_cast<entt::entity>(map->entity), root))
            {
                box = grow(box, map->bounds); // gathered maps always have tiles, so their box is real
            }
        }
    };
    addMaps(sprites.tilemaps);
    for (const Renderer::SpriteLayer& layer : sprites.layers)
    {
        if (const std::optional<Math::MinMax> inLayer = spriteBounds(scene, layer.sprites, under))
        {
            box = grow(box, *inLayer);
        }
        addMaps(layer.tilemaps);
    }
    return box;
}

void GameWorld::loadMissingModels(Renderer::GpuScene* gpu)
{
    if (gpu != nullptr)
    {
        for (const Renderer::SceneModels& models : std::exchange(m_waitingUploads, {}))
        {
            uploadModels(models, *gpu, "A prefab");
        }
    }
    const bool missing = takeMissingMeshes(*m_scene);
    std::vector<AssetId> animations = missingAnimations(*m_scene);
    std::erase_if(animations, [this](AssetId id) { return !m_triedMeshes.insert(id).second; });
    if (!missing && animations.empty())
    {
        return;
    }
    const Renderer::SceneModels models =
        Renderer::importSceneModels(*m_scene, m_deps.assets, m_meshes, m_deps.log, &m_deps.jobs, animations);
    takeModels(models, gpu, "The scene");
    m_checkMissing = true;
    ++m_revision; // the Inspector shows the meshes' names and material slots
}

bool GameWorld::takeMissingMeshes(Scene::Scene& scene)
{
    bool missing = false;
    for (const auto [entity, renderer] : scene.registry().view<Renderer::MeshRenderer>().each())
    {
        if (renderer.mesh.isValid() && m_meshes.find(renderer.mesh).empty() &&
            m_triedMeshes.insert(renderer.mesh).second)
        {
            missing = true;
        }
    }
    return missing;
}

Result<void> GameWorld::preparePrefab(AssetId prefab)
{
    if (m_preparedPrefabs.contains(prefab))
    {
        return {};
    }
    const Result<std::shared_ptr<const Assets::Prefab>> loaded = m_prefabs->load(prefab);
    if (!loaded)
    {
        return Unexpected<Error>{loaded.error()};
    }
    m_preparedPrefabs.insert(prefab);
    // In a scene of its own: the importer finds models by what a scene's components name.
    const Fresh fresh = makeScene();
    std::vector<std::string> ignored; // said when a copy is made
    if (const Result<std::vector<entt::entity>> made =
            Scene::createEntities(*fresh.scene, *fresh.hierarchy, m_deps.components, (*loaded)->entities, ignored);
        !made)
    {
        return Unexpected<Error>{made.error()};
    }
    const bool missing = takeMissingMeshes(*fresh.scene);
    std::vector<AssetId> animations = missingAnimations(*fresh.scene);
    std::erase_if(animations, [this](AssetId id) { return !m_triedMeshes.insert(id).second; });
    if (missing || !animations.empty())
    {
        Renderer::SceneModels models =
            Renderer::importSceneModels(*fresh.scene, m_deps.assets, m_meshes, m_deps.log, &m_deps.jobs, animations);
        takeModels(models, nullptr, "A prefab");
        m_waitingUploads.push_back(std::move(models));
        ++m_revision; // the Inspector shows the meshes' names and material slots
    }
    return {};
}

Result<std::vector<entt::entity>> GameWorld::spawnPrefab(AssetId prefab, const std::optional<Math::Vec3>& position,
                                                         const std::optional<Math::Quat>& rotation, entt::entity parent)
{
    auto& registry = m_scene->registry();
    if (parent != entt::null && (!registry.valid(parent) || !registry.all_of<Scene::LocalTransform>(parent)))
    {
        return fail(ErrorCode::NotFound, "the parent is gone or has no transform");
    }
    if (const Result<void> ready = preparePrefab(prefab); !ready)
    {
        return Unexpected<Error>{ready.error()};
    }
    const Result<std::shared_ptr<const Assets::Prefab>> loaded = m_prefabs->load(prefab);
    if (!loaded)
    {
        return Unexpected<Error>{loaded.error()};
    }
    std::vector<std::string> warnings;
    Result<std::vector<entt::entity>> made =
        Scene::createEntities(*m_scene, *m_hierarchy, m_deps.components,
                              Assets::copyPrefab(**loaded, newEntityId(), m_deps.components), warnings);
    if (!made)
    {
        return made;
    }
    for (const std::string& warning : warnings)
    {
        MEOW2_LOG_WARN(m_deps.log, "A copy of {}: {}", (*loaded)->entities.front().name, warning);
    }
    const entt::entity root = made->front();
    if (auto* local = registry.try_get<Scene::LocalTransform>(root))
    {
        local->value.position = position.value_or(Math::Vec3{});
        if (rotation)
        {
            local->value.rotation = *rotation;
        }
        if (parent != entt::null)
        {
            m_hierarchy->setParent(root, parent);
        }
        m_hierarchy->markDirty(root);
        m_hierarchy->placeNew(*made);
    }
    return made;
}

std::vector<AssetId> GameWorld::usedAnimations(Scene::Scene& scene)
{
    std::vector<AssetId> used;
    const auto need = [&used](AssetId animation)
    {
        if (animation.isValid() && std::ranges::find(used, animation) == used.end())
        {
            used.push_back(animation);
        }
    };
    for (const auto [entity, animator] : scene.registry().view<Animation::Animator>().each())
    {
        need(animator.animation);
    }
    for (const auto [entity, blend] : scene.registry().view<Animation::AnimationBlend>().each())
    {
        std::ranges::for_each(blend.animations, need);
    }
    return used;
}

std::vector<AssetId> GameWorld::missingAnimations(Scene::Scene& scene) const
{
    std::vector<AssetId> missing = usedAnimations(scene);
    std::erase_if(missing, [this](AssetId id) { return m_animationLibrary.clip(id) != nullptr; });
    return missing;
}

void GameWorld::takeAnimations(const Assets::ImportedModel& model, std::span<const AssetId> meshIds,
                               std::span<const AssetId> animationIds)
{
    m_animationLibrary.addModel(model, meshIds, animationIds);
    std::ranges::for_each(animationIds, [this](AssetId id) { refreshAnimationEvents(id); });
}

void GameWorld::refreshAnimationEvents(AssetId animation)
{
    m_animationLibrary.setEvents(animation, m_deps.assets.animationEvents(animation));
}

void GameWorld::takeModels(const Renderer::SceneModels& models, Renderer::GpuScene* gpu, std::string_view what,
                           bool keepCollision)
{
    for (const Renderer::SceneModelImport& model : models.models)
    {
        const std::optional<Assets::AssetRecord> record = m_deps.assets.find(model.model);
        nameMeshes(record ? record->sourcePath : std::string{}, model.data, model.meshIds);
        if (keepCollision)
        {
            keepCollisionMeshes(model.data, model.meshIds);
        }
        takeAnimations(model.data, model.meshIds, model.animationIds);
        if (record)
        {
            watchModel(record->sourcePath, model.meshIds);
        }
        m_triedMeshes.insert(model.meshIds.begin(), model.meshIds.end());
    }
    for (const std::string& warning : models.warnings)
    {
        MEOW2_LOG_WARN(m_deps.log, "{}: {}", what, warning);
    }
    if (gpu != nullptr)
    {
        uploadModels(models, *gpu, what);
    }
}

void GameWorld::uploadModels(const Renderer::SceneModels& models, Renderer::GpuScene& gpu, std::string_view what)
{
    if (Result<void> uploaded =
            Renderer::uploadSceneModels(gpu, models, m_meshes, m_deps.ids, m_deps.log, {.jobs = &m_deps.jobs});
        !uploaded)
    {
        MEOW2_LOG_ERROR(m_deps.log, "{}: its models can't all be drawn: {}", what, uploaded.error());
    }
}

void GameWorld::update(Renderer::GpuScene* gpu, std::span<const EntityId> selected)
{
    m_hierarchy->update();
    m_stars.clear();
    if (!Scene::is2D(*m_scene))
    {
        Renderer::gatherStars(*m_scene, m_stars);
    }
    loadMissingModels(gpu);
    m_animations->applyPreview();
    updateEffects(selected);
    if (gpu == nullptr)
    {
        return;
    }
    if (std::exchange(m_checkMissing, false))
    {
        if (Result<void> sign = Renderer::addMissingMesh(*m_scene, *gpu, m_meshes); !sign)
        {
            MEOW2_LOG_WARN(m_deps.log, "The sign for missing models can't be drawn: {}", sign.error());
        }
    }
    // Material overrides: the library loads the material assets the scene uses into this GPU scene.
    if (m_materialLibrary == nullptr || m_materialGpu != gpu)
    {
        m_materialLibrary = std::make_unique<Renderer::MaterialLibrary>(Renderer::MaterialLibraryDeps{
            .gpu = *gpu, .assets = m_deps.assets, .jobs = &m_deps.jobs, .log = m_deps.log});
        m_materialGpu = gpu;
        m_poser = std::make_unique<MeshPoser>(*gpu, m_deps.log);
        m_fonts.reset();                // its atlases were in the old GPU scene
        m_failedSpriteTextures.clear(); // a new library tries them again
    }
    m_materialLibrary->prepare(*m_scene);
    // Sprites: their textures through the same library (each uploaded once, with its own import settings, and
    // reloaded when it changes), on this GPU scene's current device.
    const auto spriteTexture = [this, gpu](AssetId texture) -> std::optional<Renderer::SpriteTexture>
    {
        if (m_failedSpriteTextures.contains(texture))
        {
            return std::nullopt;
        }
        Result<std::uint32_t> index = m_materialLibrary->requireTexture(texture);
        if (!index)
        {
            m_failedSpriteTextures.insert(texture);
            MEOW2_LOG_WARN(m_deps.log, "Sprite texture {} can't be loaded: {}", texture.uuid().toString(),
                           index.error());
            return std::nullopt;
        }
        const std::array<std::uint32_t, 2> size = gpu->textureSize(*index);
        return Renderer::SpriteTexture{.heapIndex = gpu->textureHeapIndex(*index), .width = size[0], .height = size[1]};
    };
    // The effects' textures likewise. One that can't be loaded leaves 0: a soft dot or band instead.
    const auto effectTexture = [&spriteTexture](AssetId texture)
    {
        const std::optional<Renderer::SpriteTexture> found = texture.isValid() ? spriteTexture(texture) : std::nullopt;
        return found ? found->heapIndex : 0U;
    };
    for (Effects::ParticleBatch& batch : m_effects.frame().emitters)
    {
        batch.texture = effectTexture(batch.settings.texture);
    }
    for (Effects::Ribbon& ribbon : m_effects.frame().ribbons)
    {
        ribbon.texture = effectTexture(ribbon.textureId);
    }
    const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - m_spriteClock).count();
    m_spriteGatherer.gather(*m_scene, spriteTexture, seconds, m_sprites);
    // The scene's bounds: its meshes' box and its sprites' quads (a 2D scene may have no mesh at all).
    std::optional<Math::MinMax> box;
    // The cameras are where this frame draws from only now, after the transforms.
    const std::optional<Scene::Environment> sky = environment();
    const std::span<const entt::entity> waiting =
        m_viewers ? m_audience.decide(*m_scene, *m_hierarchy, *m_animations, *m_poser, *m_viewers,
                                      sky ? std::optional{mainLightDirection(*sky)} : std::nullopt, m_animationSeconds)
                  : m_audience.showAll(*m_scene, *m_animations);
    if (m_animations->catchUp(waiting) > 0)
    {
        m_hierarchy->update();
        m_animations->applyPreview();
    }
    m_poser->update(*m_scene, *m_animations, m_animationLibrary, m_meshes);
    if (const std::optional<Math::Aabb> meshes = Renderer::gatherInstances(
            *m_scene, m_meshes, m_instances, &m_instanceEntities, m_materialLibrary->lookup(), m_poser->lookup()))
    {
        box = Math::toMinMax(*meshes);
    }
    if (const std::optional<Math::MinMax> sprites = spriteBounds(*m_scene, m_sprites))
    {
        box = grow(box, *sprites);
    }
    if (box)
    {
        m_bounds = sphereAround(*box);
    }
    else
    {
        m_bounds = {.center = {0.0F, 0.0F, 0.0F}, .radius = 5.0F}; // nothing drawn: not the last scene's bounds
    }
    // Selecting a model's root outlines all of it: an instance is selected if its entity or an ancestor is.
    std::vector<entt::entity> roots;
    for (const EntityId id : selected)
    {
        if (const std::optional<entt::entity> entity = m_scene->find(id))
        {
            roots.push_back(*entity);
        }
    }
    m_anySelected = false;
    if (!roots.empty())
    {
        for (std::size_t i = 0; i < m_instances.size(); ++i)
        {
            if (underSelection(*m_scene, m_instanceEntities[i], roots))
            {
                m_instances[i].selected = true;
                m_anySelected = true;
            }
        }
    }
    m_selectedSprites = selectedSpriteEntities(*m_scene, m_sprites, selected); // the same rule
    gatherSwarms();
    gpu->setSwarms(m_swarms);
    gpu->setInstances(m_instances); // only what moved (or changed selection) goes to the GPU
    Renderer::gatherLights(*m_scene, m_lights);
    for (const Effects::NebulaFlash& flash : m_nebulas.flashes())
    {
        m_lights.push_back({.position = flash.position,
                            .color = flash.color,
                            .intensity = flash.intensity,
                            .range = flash.range,
                            .key = flash.key});
    }
    gpu->setLights(m_lights);
    gatherSpriteLighting(*m_scene, m_lightOccluders, m_spriteLighting);
}

Math::Vec3 GameWorld::mainLightDirection(const Scene::Environment& environment) const
{
    const Scene::KeyLight key = Scene::keyLight(environment);
    if (m_stars.empty() || !m_viewers || m_viewers->empty())
    {
        return key.direction;
    }
    std::optional<Math::Transform> camera = m_viewers->front().camera;
    if (!camera)
    {
        const std::optional<entt::entity> main = Scene::findMainCamera(*m_scene);
        camera = main ? Scene::cameraTransform(*m_scene, *main) : std::nullopt;
    }
    Renderer::ViewSuns suns;
    Renderer::chooseSuns({.direction = key.direction, .color = key.color, .intensity = key.intensity}, m_stars,
                         camera ? camera->position : Math::Vec3{}, suns);
    return suns.main.direction;
}

void GameWorld::updateEffects(std::span<const EntityId> selected)
{
    std::vector<entt::entity> chosen;
    if (!m_playing) // a game has no selection to preview
    {
        for (const EntityId id : selected)
        {
            if (const std::optional<entt::entity> entity = m_scene->find(id))
            {
                chosen.push_back(*entity);
            }
        }
    }
    const Effects::EffectUpdate update{
        .seconds = std::exchange(m_effectSeconds, 0.0F), .playing = m_playing, .selected = chosen};
    m_effects.update(*m_scene, update);
    m_nebulas.update(*m_scene, update);
    m_nebulas.addStreaks(m_effects.frame());
    m_compute.update(*m_scene, {.seconds = update.seconds, .playing = m_playing});
}

Effects::ComputeSource GameWorld::computeSource(AssetId program)
{
    const auto now = std::chrono::steady_clock::now();
    const auto [found, added] = m_computePrograms.try_emplace(program);
    ComputeEntry& entry = found->second;
    if (!entry.loaded && (added || now - entry.tried > std::chrono::seconds{1}))
    {
        entry.tried = now;
        Result<Assets::AssetHandle<Assets::ShaderAsset>> loaded = m_deps.assets.load<Assets::ShaderAsset>(program);
        if (loaded)
        {
            entry.shader = std::move(*loaded);
            entry.loaded = true;
        }
        else if (added)
        {
            const std::optional<Assets::AssetRecord> record = m_deps.assets.find(program);
            MEOW2_LOG_ERROR(m_deps.log, "The compute shader {} can't be used: {}",
                            record ? record->sourcePath : program.uuid().toString(), loaded.error());
        }
    }
    if (!entry.loaded)
    {
        return {};
    }
    std::shared_ptr<const Assets::ShaderAsset> shader = entry.shader.get(); // the newest, after an edit
    if (shader == nullptr || !shader->program())
    {
        return {};
    }
    // Both pointers keep the same asset alive.
    return {.program = std::shared_ptr<const Assets::ComputeProgram>(shader, &*shader->program()), .shader = shader};
}

void GameWorld::gatherSwarms()
{
    m_swarms.clear();
    m_swarmEntities.clear();
    std::unordered_map<entt::entity, const Effects::ComputeRun*> drawing;
    for (const Effects::ComputeRun& run : m_compute.runs())
    {
        if (run.source.program->draw)
        {
            drawing.emplace(run.entity, &run);
        }
    }
    if (drawing.empty())
    {
        return;
    }
    std::size_t kept = 0;
    for (std::size_t i = 0; i < m_instances.size(); ++i)
    {
        const auto found = drawing.find(m_instanceEntities[i]);
        if (found == drawing.end())
        {
            m_instances[kept] = m_instances[i];
            m_instanceEntities[kept] = m_instanceEntities[i];
            ++kept;
            continue;
        }
        if (m_instances[i].pose != 0)
        {
            continue; // bent for one entity, in a place of its own: nothing to draw many times
        }
        const Effects::ComputeRun& run = *found->second;
        m_swarms.push_back({.key = run.key,
                            .count = run.source.program->buffers[*run.source.program->draw].count,
                            .mesh = m_instances[i].mesh,
                            .material = m_instances[i].material,
                            .local = m_instances[i].world,
                            .bounds = {.center = run.origin, .radius = run.boundsRadius},
                            .selected = m_instances[i].selected});
        m_swarmEntities.push_back(run.entity);
    }
    m_instances.resize(kept);
    m_instanceEntities.resize(kept);
}

namespace
{
/// @brief Cooks the UI's default font; null (and a warning) if it can't be.
std::shared_ptr<const Assets::FontAsset> cookDefaultFont(const GameWorldDeps& deps)
{
    Result<Assets::FontData> cooked = Assets::cookFont(deps.uiFont, Assets::FontSettings{}, "Barlow Semi Condensed");
    if (!cooked)
    {
        MEOW2_LOG_WARN(deps.log, "UI default font: {}", cooked.error());
        return nullptr;
    }
    return std::make_shared<const Assets::FontAsset>(Assets::FontAsset{.data = std::move(*cooked)});
}
} // namespace

Renderer::FontLibrary& GameWorld::fonts()
{
    if (m_fonts == nullptr)
    {
        m_fonts = std::make_unique<Renderer::FontLibrary>(
            Renderer::FontLibraryDeps{.gpu = *m_materialGpu, .assets = m_deps.assets, .log = m_deps.log});
        if (!m_deps.uiFont.empty())
        {
            if (m_defaultFont == nullptr)
            {
                m_defaultFont = cookDefaultFont(m_deps);
            }
            m_fonts->setDefaultFont(m_defaultFont);
        }
    }
    return *m_fonts;
}

std::optional<GameUi::UiFont> GameWorld::defaultUiFont()
{
    // As in buildUi(): there's nowhere to put a font before update() had a GPU scene.
    return m_materialLibrary != nullptr && m_materialGpu != nullptr ? fonts().font({}) : std::nullopt;
}

std::optional<GameUi::UiTexture> GameWorld::uiTexture(AssetId texture)
{
    // Images through the same library as sprites: each texture uploaded once, with its import settings.
    if (m_failedSpriteTextures.contains(texture))
    {
        return std::nullopt;
    }
    Result<std::uint32_t> index = m_materialLibrary->requireTexture(texture);
    if (!index)
    {
        m_failedSpriteTextures.insert(texture);
        MEOW2_LOG_WARN(m_deps.log, "UI texture {} can't be loaded: {}", texture.uuid().toString(), index.error());
        return std::nullopt;
    }
    const std::array<std::uint32_t, 2> size = m_materialGpu->textureSize(*index);
    return GameUi::UiTexture{.heapIndex = m_materialGpu->textureHeapIndex(*index), .width = size[0], .height = size[1]};
}

std::vector<GameUi::UiQuad> GameWorld::uiQuads(std::span<const GameUi::UiElement> elements, float width, float height,
                                               std::span<const EntityId> selected)
{
    std::vector<GameUi::UiQuad> quads;
    if (m_materialLibrary == nullptr || m_materialGpu == nullptr || elements.empty())
    {
        return quads; // the library is made by update() with a GPU scene
    }
    GameUi::buildUiQuads(
        *m_scene, elements, [this](AssetId texture) { return uiTexture(texture); }, fonts().lookup(), quads,
        &m_uiInteraction.states());

    // The selection: an orange frame around each selected element's rectangle, over everything, so an element with
    // nothing to draw (a layout group) can still be found. Drawn as four thin solid quads by the same pass.
    constexpr float c_frame = 2.0F;
    constexpr Math::Color c_orange{.r = 1.0F, .g = 0.45F, .b = 0.05F, .a = 1.0F};
    const GameUi::UiBox page{.x = 0.0F, .y = 0.0F, .width = width, .height = height};
    for (const EntityId id : selected)
    {
        const std::optional<entt::entity> entity = m_scene->find(id);
        if (!entity)
        {
            continue;
        }
        const auto found = std::ranges::find_if(elements, [&entity](const GameUi::UiElement& candidate)
                                                { return candidate.entity == *entity; });
        if (found == elements.end())
        {
            continue;
        }
        const GameUi::UiBox& box = found->box;
        for (const GameUi::UiBox edge :
             {GameUi::UiBox{.x = box.x, .y = box.y, .width = box.width, .height = c_frame},
              GameUi::UiBox{.x = box.x, .y = box.y + box.height - c_frame, .width = box.width, .height = c_frame},
              GameUi::UiBox{.x = box.x, .y = box.y, .width = c_frame, .height = box.height},
              GameUi::UiBox{.x = box.x + box.width - c_frame, .y = box.y, .width = c_frame, .height = box.height}})
        {
            quads.push_back(GameUi::UiQuad{.box = edge,
                                           .color = c_orange,
                                           .kind = GameUi::UiQuadKind::Solid,
                                           .clip = page,
                                           .entity = static_cast<std::uint32_t>(*entity)});
        }
    }
    return quads;
}

GameUi::UiPlacements GameWorld::placeFollowers(float width, float height)
{
    const Scene::Scene::Registry& registry = m_scene->registry();
    const auto followers = registry.view<const GameUi::UiFollow>();
    if (followers.begin() == followers.end())
    {
        return {};
    }
    // Without the camera's shake: a HUD that jumps with every hit can't be read.
    const std::optional<entt::entity> main = Scene::findMainCamera(*m_scene);
    const std::optional<Math::Transform> camera = main ? Scene::cameraTransform(*m_scene, *main) : std::nullopt;
    if (!camera)
    {
        return {};
    }
    std::vector<entt::entity> targets;
    for (const auto [entity, follow] : followers.each())
    {
        if (follow.fit && registry.valid(follow.target))
        {
            targets.push_back(follow.target);
        }
    }
    const std::unordered_map<entt::entity, Math::Sphere> bounds = turningBounds(targets);
    return GameUi::placeFollowers(*m_scene,
                                  {.camera = *camera,
                                   .lens = registry.get<Scene::Camera>(*main).lens,
                                   .width = width,
                                   .height = height,
                                   .playing = m_playing},
                                  [&bounds](entt::entity target) -> std::optional<Math::Sphere>
                                  {
                                      const auto found = bounds.find(target);
                                      return found != bounds.end() ? std::optional{found->second} : std::nullopt;
                                  });
}

std::unordered_map<entt::entity, Math::Sphere> GameWorld::turningBounds(std::span<const entt::entity> targets) const
{
    std::unordered_map<entt::entity, Math::Sphere> result;
    if (targets.empty())
    {
        return result;
    }
    const std::unordered_set<entt::entity> wanted{targets.begin(), targets.end()};
    const Scene::Scene::Registry& registry = m_scene->registry();
    // The spheres of the parts each target has; one entity can be under several targets.
    std::unordered_map<entt::entity, std::vector<Math::Sphere>> parts;
    // One component in the view: EnTT's view of two on a const registry needs an allocator with a default constructor.
    for (const auto [entity, renderer] : registry.view<const Renderer::MeshRenderer>().each())
    {
        const auto* place = registry.try_get<Scene::WorldTransform>(entity);
        if (place == nullptr)
        {
            continue;
        }
        std::vector<Math::Sphere> own;
        for (entt::entity at = entity; at != entt::null && registry.valid(at);)
        {
            if (wanted.contains(at))
            {
                if (own.empty())
                {
                    const Renderer::PlacedParts placed = Renderer::placedParts(m_meshes, renderer, place->matrix);
                    const Math::Mat4& m = placed.world;
                    const float scale = std::max({std::hypot(m._11, m._12, m._13), std::hypot(m._21, m._22, m._23),
                                                  std::hypot(m._31, m._32, m._33)});
                    for (const Renderer::GpuSubmesh& part : placed.parts)
                    {
                        // A sphere around the part's own box, so turning it changes nothing.
                        const Math::Vec3& c = part.bounds.center;
                        const Math::Vec3& e = part.bounds.extents;
                        own.push_back({.center = {c.x * m._11 + c.y * m._21 + c.z * m._31 + m._41,
                                                  c.x * m._12 + c.y * m._22 + c.z * m._32 + m._42,
                                                  c.x * m._13 + c.y * m._23 + c.z * m._33 + m._43},
                                       .radius = std::hypot(e.x, e.y, e.z) * scale});
                    }
                }
                std::vector<Math::Sphere>& list = parts[at];
                list.insert(list.end(), own.begin(), own.end());
            }
            const auto* parent = registry.try_get<Scene::Parent>(at);
            at = parent != nullptr ? parent->entity : entt::entity{entt::null};
        }
    }
    for (const auto& [target, spheres] : parts)
    {
        if (spheres.empty())
        {
            continue;
        }
        Math::Sphere around{.center = {}, .radius = 0.0F};
        for (const Math::Sphere& sphere : spheres)
        {
            around.center.x += sphere.center.x / static_cast<float>(spheres.size());
            around.center.y += sphere.center.y / static_cast<float>(spheres.size());
            around.center.z += sphere.center.z / static_cast<float>(spheres.size());
        }
        for (const Math::Sphere& sphere : spheres)
        {
            around.radius =
                std::max(around.radius, std::hypot(sphere.center.x - around.center.x, sphere.center.y - around.center.y,
                                                   sphere.center.z - around.center.z) +
                                            sphere.radius);
        }
        result.emplace(target, around);
    }
    // A target of sprites alone (2D games): around them as they are now.
    for (const entt::entity target : wanted)
    {
        if (!result.contains(target))
        {
            if (const std::optional<Math::MinMax> box = spriteBounds(*m_scene, m_sprites, target))
            {
                result.emplace(target, sphereAround(*box));
            }
        }
    }
    return result;
}

std::vector<GameUi::UiQuad> GameWorld::buildUi(std::uint32_t width, std::uint32_t height,
                                               std::span<const EntityId> selected)
{
    if (width == 0 || height == 0)
    {
        return {};
    }
    // Laid out even without a GPU (headless tests), so the UI's input has rectangles to work on.
    m_uiScreen = {static_cast<float>(width), static_cast<float>(height)};
    GameUi::applyUiWidgets(*m_scene); // fills, handles and checkmarks follow the values, in editing as in Play
    const GameUi::UiPlacements placements = placeFollowers(m_uiScreen.x, m_uiScreen.y);
    GameUi::layoutUi(*m_scene, m_uiScreen.x, m_uiScreen.y, m_uiElements, &placements);
    std::vector<GameUi::UiQuad> quads = uiQuads(m_uiElements, m_uiScreen.x, m_uiScreen.y, selected);
    GameUi::applyUiEffects(*m_scene, m_uiElements, m_uiSeconds, quads);
    return quads;
}

std::vector<GameUi::UiPanelPicture> GameWorld::buildWorldUi(std::span<const EntityId> selected)
{
    std::vector<GameUi::UiPanelPicture> pictures;
    m_worldCanvases.clear();
    const std::vector<GameUi::UiPanel> panels = GameUi::worldPanels(*m_scene);
    if (panels.empty())
    {
        return pictures;
    }
    GameUi::applyUiWidgets(*m_scene); // also when no viewport has a screen's UI built
    for (const GameUi::UiPanel& panel : panels)
    {
        WorldCanvas canvas{.panel = panel};
        const Math::Vec2 page = GameUi::panelPage(panel);
        GameUi::layoutCanvas(*m_scene, panel.canvas, page.x, page.y, 1.0F, canvas.elements);
        pictures.push_back({.panel = panel, .quads = uiQuads(canvas.elements, page.x, page.y, selected)});
        GameUi::applyUiEffects(*m_scene, canvas.elements, m_uiSeconds, pictures.back().quads);
        m_worldCanvases.push_back(std::move(canvas));
    }
    return pictures;
}

std::vector<GameUi::UiQuad> GameWorld::buildUiPage(entt::entity canvas, float width, float height,
                                                   std::span<const EntityId> selected,
                                                   std::vector<GameUi::UiElement>& elements)
{
    elements.clear();
    if (width <= 0.0F || height <= 0.0F)
    {
        return {};
    }
    GameUi::applyUiWidgets(*m_scene);
    if (canvas == entt::null)
    {
        GameUi::layoutUi(*m_scene, width, height, elements);
    }
    else
    {
        GameUi::layoutCanvas(*m_scene, canvas, width, height, 1.0F, elements);
    }
    return uiQuads(elements, width, height, selected);
}

void GameWorld::interactUi(const GameUi::UiPointerInput& pointer, const GameUi::UiNavigationInput& navigation,
                           float deltaSeconds)
{
    // The fonts place an input field's caret where it's clicked; before the first buildUi() there are none.
    const GameUi::UiFontLookup fonts = m_fonts != nullptr ? m_fonts->lookup() : GameUi::UiFontLookup{};
    const GameUi::UiFontLookup* const fontLookup = m_fonts != nullptr ? &fonts : nullptr;
    m_uiSeconds += deltaSeconds;
    const std::optional<ViewportCamera> camera = m_worldCanvases.empty() ? std::nullopt : gameCamera();
    /// A canvas on the screen that bulges or is pinched: the pointer is moved to what shows there. Plain data.
    struct LensCanvas
    {
        entt::entity canvas = entt::null; ///< The canvas.
        float lens = 0.0F;                ///< GameUi::canvasLens().
        float left = 0.0F;                ///< Where its page is beside the screen.
    };
    std::vector<LensCanvas> lenses;
    for (const GameUi::UiElement& element : m_uiElements)
    {
        const float lens = element.entity == element.canvas ? GameUi::canvasLens(*m_scene, element.canvas) : 0.0F;
        if (lens != 0.0F)
        {
            lenses.push_back({.canvas = element.canvas, .lens = lens});
        }
    }
    if ((!camera && lenses.empty()) || m_uiScreen.x <= 0.0F || m_uiScreen.y <= 0.0F)
    {
        m_uiHeld.reset();
        m_uiInteraction.update(*m_scene, m_uiElements, pointer, navigation, m_uiEvents, deltaSeconds, fontLookup);
        return;
    }
    // One UI for the interaction: the pages of panels and of bulging canvases lie beside the screen, far enough apart
    // that nothing overlaps, and the pointer is moved to the page it's on. So hovering, dragging and the focus work the
    // same everywhere.
    constexpr float c_gap = 4096.0F;
    m_uiSpaces = m_uiElements;
    float left = m_uiScreen.x + c_gap;
    for (LensCanvas& lens : lenses)
    {
        lens.left = left;
        for (GameUi::UiElement& element : m_uiSpaces)
        {
            if (element.canvas == lens.canvas)
            {
                element.box.x += left;
                element.clip.x += left;
            }
        }
        left += m_uiScreen.x + c_gap;
    }
    const std::size_t screenElements = m_uiSpaces.size();
    for (WorldCanvas& canvas : m_worldCanvases)
    {
        if (!camera)
        {
            break; // nobody sees them
        }
        canvas.left = left;
        for (GameUi::UiElement element : canvas.elements)
        {
            element.box.x += left;
            element.clip.x += left;
            m_uiSpaces.push_back(element);
        }
        left += GameUi::panelPage(canvas.panel).x + c_gap;
    }
    const Math::CameraMatrices matrices =
        camera ? Math::cameraMatrices(camera->transform, camera->lens, m_uiScreen.x / m_uiScreen.y)
               : Math::CameraMatrices{};
    const Math::Viewport viewport{.width = m_uiScreen.x, .height = m_uiScreen.y};
    const auto lensed = [&](const LensCanvas& lens, float x, float y) -> Math::Vec2
    {
        const Math::Vec2 at = GameUi::lensSource(lens.lens, m_uiScreen, {x, y});
        return {at.x + lens.left, at.y};
    };
    const auto hit = [&](const WorldCanvas& canvas, float x, float y) -> std::optional<GameUi::UiPanelHit>
    {
        if (!camera)
        {
            return std::nullopt;
        }
        return GameUi::hitPanel(canvas.panel, GameUi::panelMatrix(canvas.panel, camera->transform),
                                Math::rayFromScreen(x, y, matrices, viewport));
    };
    // Which page a place on the screen is on (null: the screen's own), and where there.
    const auto choose = [&](float x, float y) -> std::pair<entt::entity, Math::Vec2>
    {
        std::pair<entt::entity, Math::Vec2> chosen{entt::null, {x, y}};
        // Canvases over the screen first, the one drawn last on top, each with its own idea of where the pointer is.
        const std::span<const GameUi::UiElement> screen{m_uiSpaces.data(), screenElements};
        std::ptrdiff_t top = -1;
        const auto offer = [&](entt::entity canvas, const Math::Vec2& at)
        {
            const entt::entity element = GameUi::elementAt(screen, at.x, at.y);
            if (GameUi::takesPointer(*m_scene, element))
            {
                const std::ptrdiff_t index =
                    std::ranges::find(screen, element, &GameUi::UiElement::entity) - screen.begin();
                if (index > top)
                {
                    top = index;
                    chosen = {canvas, at};
                }
            }
        };
        offer(entt::null, {x, y});
        for (const LensCanvas& lens : lenses)
        {
            offer(lens.canvas, lensed(lens, x, y));
        }
        if (top >= 0)
        {
            return chosen;
        }
        float nearest = 0.0F;
        bool nearestOnTop = false;
        for (const WorldCanvas& canvas : m_worldCanvases)
        {
            const std::optional<GameUi::UiPanelHit> at = hit(canvas, x, y);
            // As they're drawn: those on top cover the others, then the nearer one does.
            if (at && (chosen.first == entt::null || (canvas.panel.onTop && !nearestOnTop) ||
                       (canvas.panel.onTop == nearestOnTop && at->distance < nearest)))
            {
                chosen = {canvas.panel.canvas, {at->x + canvas.left, at->y}};
                nearest = at->distance;
                nearestOnTop = canvas.panel.onTop;
            }
        }
        return chosen;
    };
    const auto place = [&](float x, float y) -> Math::Vec2
    {
        if (!m_uiHeld)
        {
            return choose(x, y).second;
        }
        if (*m_uiHeld == entt::null)
        {
            return {x, y};
        }
        for (const LensCanvas& lens : lenses)
        {
            if (lens.canvas == *m_uiHeld)
            {
                return lensed(lens, x, y);
            }
        }
        // Dragged off the panel, a slider stays where it was last.
        for (const WorldCanvas& canvas : m_worldCanvases)
        {
            if (canvas.panel.canvas == *m_uiHeld)
            {
                if (const std::optional<GameUi::UiPanelHit> at = hit(canvas, x, y))
                {
                    m_uiHeldAt = {at->x + canvas.left, at->y};
                }
            }
        }
        return m_uiHeldAt;
    };
    const auto press = [&](float x, float y)
    {
        const auto [canvas, at] = choose(x, y);
        m_uiHeld = canvas;
        m_uiHeldAt = at;
        return at;
    };
    GameUi::UiPointerInput moved = pointer;
    std::vector<GameUi::UiPointerEdge> edges{pointer.edges.begin(), pointer.edges.end()};
    if (edges.empty())
    {
        if (pointer.pressed)
        {
            edges.push_back({.x = pointer.x, .y = pointer.y, .down = true});
        }
        if (pointer.released)
        {
            edges.push_back({.x = pointer.x, .y = pointer.y, .down = false});
        }
    }
    for (GameUi::UiPointerEdge& edge : edges)
    {
        const Math::Vec2 at = edge.down ? press(edge.x, edge.y) : place(edge.x, edge.y);
        edge.x = at.x;
        edge.y = at.y;
        if (!edge.down)
        {
            m_uiHeld.reset();
        }
    }
    if (!pointer.down && !pointer.pressed)
    {
        m_uiHeld.reset(); // a release outside the window is never reported
    }
    const Math::Vec2 at = pointer.inside || m_uiHeld ? place(pointer.x, pointer.y) : Math::Vec2{pointer.x, pointer.y};
    moved.x = at.x;
    moved.y = at.y;
    moved.edges = edges;
    m_uiInteraction.update(*m_scene, m_uiSpaces, moved, navigation, m_uiEvents, deltaSeconds, fontLookup);
}

entt::entity GameWorld::instanceEntity(std::uint32_t slot) const
{
    if (slot < m_instanceEntities.size())
    {
        return m_instanceEntities[slot];
    }
    const std::optional<std::size_t> swarm = m_materialGpu != nullptr ? m_materialGpu->swarmAt(slot) : std::nullopt;
    return swarm && *swarm < m_swarmEntities.size() ? m_swarmEntities[*swarm] : entt::entity{entt::null};
}

void GameWorld::newScene(const FreshGpu& freshGpu, Scene::SceneMode mode)
{
    if (freshGpu)
    {
        static_cast<void>(freshGpu()); // the old scene's meshes go
    }
    Fresh fresh = makeScene();
    if (mode == Scene::SceneMode::TwoD)
    {
        // Looking at the XY plane from the front: orthographic, so sprites keep their size wherever they are.
        const entt::entity camera = fresh.scene->create("Main camera");
        fresh.hierarchy->add(camera, {.position = {0.0F, 0.0F, -10.0F}, .rotation = {}, .scale = {1.0F, 1.0F, 1.0F}});
        Math::CameraLens lens{};
        lens.type = Math::ProjectionType::Orthographic;
        lens.orthographicHeight = 10.0F;
        lens.nearZ = 0.1F;
        lens.farZ = 1000.0F;
        fresh.scene->registry().emplace<Scene::Camera>(camera, Scene::Camera{.lens = lens, .main = true});
        Scene::Environment environment = c_newSceneEnvironment;
        environment.mode = Scene::SceneMode::TwoD;
        environment.exposure = 1.0F; // a 2D scene's colours are its sprites' and its background's
        Scene::setEnvironment(*fresh.scene, environment);
        adopt(std::move(fresh));
        return;
    }
    // A camera to see the game through, 8 m back on -Z and a little up, looking at the origin; and the sun.
    const entt::entity camera = fresh.scene->create("Main camera");
    const Math::Vec3 eye{0.0F, 2.5F, -8.0F};
    fresh.hierarchy->add(camera, {.position = eye,
                                  .rotation = Math::lookRotation(Math::Vec3{-eye.x, -eye.y, -eye.z}),
                                  .scale = {1.0F, 1.0F, 1.0F}});
    fresh.scene->registry().emplace<Scene::Camera>(camera, Scene::Camera{.lens = {}, .main = true});
    Scene::setEnvironment(*fresh.scene, c_newSceneEnvironment); // the sun and exposure: a scene setting
    adopt(std::move(fresh));
}

Result<Assets::SceneReadReport> GameWorld::openScene(std::string_view path, const FreshGpu& freshGpu)
{
    Result<LoadedScenePtr> loaded = loadScene(path);
    if (!loaded)
    {
        return Unexpected<Error>{loaded.error()};
    }
    readModels(**loaded, m_deps.assets, m_deps.log, &m_deps.jobs);
    return showScene(std::move(*loaded), freshGpu);
}

Result<GameWorld::LoadedScenePtr> GameWorld::loadScene(std::string_view path)
{
    Fresh fresh = makeScene();
    m_prefabs->clear(); // their files may have changed since the last scene
    Result<Assets::SceneReadReport> read = Assets::loadScene(m_deps.assets.files(), path, *fresh.scene,
                                                             *fresh.hierarchy, m_deps.components, m_prefabs.get());
    if (!read)
    {
        return Unexpected<Error>{read.error()};
    }
    LoadedScenePtr loaded{std::make_unique<LoadedScene>().release()};
    loaded->name = path;
    loaded->deps = &m_deps;
    loaded->fresh = std::move(fresh);
    finishLoading(*loaded, std::move(*read));
    return loaded;
}

Result<GameWorld::LoadedScenePtr> GameWorld::loadSceneText(std::string_view text, std::string_view name)
{
    Fresh fresh = makeScene();
    Result<Assets::SceneReadReport> read =
        Assets::readScene(text, *fresh.scene, *fresh.hierarchy, m_deps.components, name, m_prefabs.get());
    if (!read)
    {
        return Unexpected<Error>{read.error()};
    }
    LoadedScenePtr loaded{std::make_unique<LoadedScene>().release()};
    loaded->name = name;
    loaded->deps = &m_deps;
    loaded->fresh = std::move(fresh);
    finishLoading(*loaded, std::move(*read));
    return loaded;
}

void GameWorld::finishLoading(LoadedScene& loaded, Assets::SceneReadReport report)
{
    for (const std::string& warning : report.warnings)
    {
        MEOW2_LOG_WARN(loaded.deps->log, "{}", warning);
    }
    loaded.report = std::move(report);
    // The models its MeshRenderers name, found by their stable mesh IDs in the models' .meta files. All of them: the
    // current scene's meshes go when this one is shown.
    loaded.animations = usedAnimations(*loaded.fresh.scene);
    loaded.plan = Renderer::planSceneModels(*loaded.fresh.scene, loaded.deps->assets, {}, loaded.animations);
}

GameWorld::LoadedScenePtr GameWorld::beginLoading(std::string_view path, std::optional<std::string> text) const
{
    LoadedScenePtr loaded{std::make_unique<LoadedScene>().release()};
    loaded->name = path;
    loaded->deps = &m_deps;
    loaded->text = std::move(text);
    loaded->fresh = makeScene();
    loaded->defaultFont = m_defaultFont;
    return loaded;
}

Result<void> GameWorld::readFile(LoadedScene& loaded, Jobs::JobSystem& jobs)
{
    const GameWorldDeps& deps = *loaded.deps;
    // Its own prefabs: the world's belong to the main thread.
    Assets::PrefabLibrary prefabs{Assets::PrefabLibraryDeps{
        .assets = deps.assets, .components = deps.components, .ids = deps.ids, .jobs = jobs, .log = deps.log}};
    Scene::Scene& scene = *loaded.fresh.scene;
    Scene::TransformHierarchy& hierarchy = *loaded.fresh.hierarchy;
    scene.takeOver();
    Result<Assets::SceneReadReport> read =
        loaded.text ? Assets::readScene(*loaded.text, scene, hierarchy, deps.components, loaded.name, &prefabs)
                    : Assets::loadScene(deps.assets.files(), loaded.name, scene, hierarchy, deps.components, &prefabs);
    if (!read)
    {
        return Unexpected<Error>{read.error()};
    }
    finishLoading(loaded, std::move(*read));
    return {};
}

void GameWorld::giveGpu(LoadedScene& loaded, std::unique_ptr<Renderer::GpuScene> gpu)
{
    loaded.gpu = std::move(gpu);
}

Renderer::GpuScene* GameWorld::gpuOf(const LoadedScene& loaded)
{
    return loaded.gpu.get();
}

void GameWorld::prepare(LoadedScene& loaded, Jobs::JobSystem& jobs, const std::function<bool(double done)>& progress)
{
    const GameWorldDeps& deps = *loaded.deps;
    // Shares of the whole, roughly as long as each takes.
    constexpr double c_read = 0.4;
    constexpr double c_uploaded = 0.9;
    bool going = true;
    loaded.fresh.scene->takeOver();
    readModels(loaded, deps.assets, deps.log, &jobs,
               [&](double done)
               {
                   going = progress(done * c_read);
                   return going;
               });
    for (const Renderer::SceneModelImport& model : loaded.models.models)
    {
        addCollisionMeshes(loaded.collisionMeshes, model.data, model.meshIds);
    }
    if (loaded.gpu == nullptr || !going)
    {
        return;
    }
    Renderer::GpuScene& gpu = *loaded.gpu;
    const Result<void> uploaded =
        Renderer::uploadSceneModels(gpu, loaded.models, loaded.meshes, deps.ids, deps.log,
                                    {.jobs = &jobs,
                                     .progress = [&](double done)
                                     {
                                         return progress(c_read + done * (c_uploaded - c_read));
                                     }});
    if (!uploaded)
    {
        if (uploaded.error().code == ErrorCode::Cancelled)
        {
            return;
        }
        MEOW2_LOG_ERROR(deps.log, "{}: its models can't all be drawn: {}", loaded.name, uploaded.error());
    }
    for (Renderer::SceneModelImport& model : loaded.models.models)
    {
        model.data.images.clear(); // on the GPU now; freed here rather than where the scene is shown
    }
    // What the scene would otherwise ask for in its first frame.
    loaded.materials = std::make_unique<Renderer::MaterialLibrary>(
        Renderer::MaterialLibraryDeps{.gpu = gpu, .assets = deps.assets, .jobs = &jobs, .log = deps.log});
    loaded.materials->prepare(*loaded.fresh.scene);
    for (const AssetId texture : namedAssets(*loaded.fresh.scene, deps.components, "texture"))
    {
        if (!progress(c_uploaded))
        {
            return;
        }
        if (!texture.isValid())
        {
            continue;
        }
        if (const Result<std::uint32_t> added = loaded.materials->requireTexture(texture); !added)
        {
            loaded.failedTextures.insert(texture);
            const std::optional<Assets::AssetRecord> record = deps.assets.find(texture);
            MEOW2_LOG_WARN(deps.log, "{}: texture {} can't be loaded: {}", loaded.name,
                           record ? record->sourcePath : texture.uuid().toString(), added.error());
        }
    }
    loaded.fonts = std::make_unique<Renderer::FontLibrary>(
        Renderer::FontLibraryDeps{.gpu = gpu, .assets = deps.assets, .log = deps.log});
    if (loaded.defaultFont == nullptr && !deps.uiFont.empty())
    {
        loaded.defaultFont = cookDefaultFont(deps);
    }
    loaded.fonts->setDefaultFont(loaded.defaultFont);
    for (const AssetId font : namedAssets(*loaded.fresh.scene, deps.components, "font"))
    {
        static_cast<void>(loaded.fonts->font(font)); // a missing one is reported where it's drawn
    }
    static_cast<void>(progress(1.0));
}

void GameWorld::readModels(LoadedScene& loaded, Assets::AssetManager& assets, Log::Logger& log, Jobs::JobSystem* jobs,
                           const std::function<bool(double done)>& progress)
{
    const auto start = std::chrono::steady_clock::now();
    loaded.models = Renderer::readSceneModels(loaded.plan, assets, log, jobs, progress);
    loaded.readSeconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
}

Assets::SceneReadReport GameWorld::showScene(LoadedScenePtr loaded, const FreshGpu& freshGpu, const ShowGpu& showGpu)
{
    loaded->fresh.scene->takeOver(); // a loading thread may have filled it
    adopt(std::move(loaded->fresh));
    if (loaded->gpu != nullptr)
    {
        MEOW2_ASSERT(showGpu != nullptr, "a scene with a GPU scene of its own needs somebody to draw it");
        m_materialGpu = &showGpu(std::move(loaded->gpu));
        m_meshes = std::move(loaded->meshes);
        m_materialLibrary = std::move(loaded->materials);
        m_materialLibrary->setJobs(&m_deps.jobs); // the loading thread's are gone
        m_poser = std::make_unique<MeshPoser>(*m_materialGpu, m_deps.log);
        m_fonts = std::move(loaded->fonts);
        m_defaultFont = loaded->defaultFont;
        m_failedSpriteTextures = std::move(loaded->failedTextures);
        m_triedMeshes.insert(loaded->animations.begin(), loaded->animations.end());
        takeModels(loaded->models, nullptr, loaded->name, false);
        m_collisionMeshes = std::move(loaded->collisionMeshes);
        for (const auto [entity, renderer] : m_scene->registry().view<Renderer::MeshRenderer>().each())
        {
            m_triedMeshes.insert(renderer.mesh); // the ones that aren't there have been reported
        }
        MEOW2_LOG_INFO(m_deps.log, "{}: models read in {:.2f} s", loaded->name, loaded->readSeconds);
        return std::move(loaded->report);
    }
    Renderer::GpuScene* gpu = freshGpu ? freshGpu() : nullptr; // only now: a file that can't be read keeps the old
    const auto start = std::chrono::steady_clock::now();
    m_triedMeshes.insert(loaded->animations.begin(), loaded->animations.end());
    takeModels(loaded->models, gpu, loaded->name);
    for (const auto [entity, renderer] : m_scene->registry().view<Renderer::MeshRenderer>().each())
    {
        m_triedMeshes.insert(renderer.mesh); // the ones that aren't there have been reported
    }
    // Where opening a scene's time goes: reading and decoding its models, then preparing and uploading them.
    MEOW2_LOG_INFO(m_deps.log, "{}: models read in {:.2f} s, uploaded in {:.2f} s", loaded->name, loaded->readSeconds,
                   std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count());
    return std::move(loaded->report);
}

Result<void> GameWorld::saveScene(std::string_view path) const
{
    return Assets::saveScene(m_deps.assets.files(), path, *m_scene, m_deps.components, {.prefabs = m_prefabs.get()});
}

Result<void> GameWorld::savePrefab(std::string_view path) const
{
    if (Result<entt::entity> root = Assets::prefabRoot(*m_scene); !root)
    {
        return Unexpected<Error>{root.error()};
    }
    Result<void> saved = Assets::saveScene(m_deps.assets.files(), path, *m_scene, m_deps.components,
                                           {.componentVersions = {}, .settings = false, .prefabs = m_prefabs.get()});
    m_prefabs->clear();
    return saved;
}

Result<std::string> GameWorld::writePrefab(const std::vector<Scene::EntityRecord>& records) const
{
    return Assets::writePrefab(records, m_deps.components, *m_prefabs, m_deps.ids, m_deps.jobs);
}

Result<Assets::AppliedPrefab> GameWorld::applyToPrefab(entt::entity root) const
{
    return Assets::applyToPrefab(*m_scene, root, m_deps.components, *m_prefabs, m_deps.assets, m_deps.ids, m_deps.jobs);
}

Result<std::vector<entt::entity>> GameWorld::importModel(std::string_view source, Renderer::GpuScene* gpu)
{
    Result<Assets::ImportedModel> model = Assets::importGltf(m_deps.assets.files(), source, m_deps.log, &m_deps.jobs);
    if (!model)
    {
        return Unexpected<Error>{model.error()};
    }
    // Stable mesh IDs: the model's .meta keeps one per mesh, so a saved scene finds its meshes again.
    Result<AssetId> modelId = m_deps.assets.importSource(source);
    if (!modelId)
    {
        return Unexpected<Error>{modelId.error()};
    }
    Result<std::vector<AssetId>> meshIds = m_deps.assets.meshIds(*modelId, model->meshes.size());
    if (!meshIds)
    {
        return Unexpected<Error>{meshIds.error()};
    }
    Result<std::vector<AssetId>> animationIds = Renderer::animationIds(m_deps.assets, *modelId, *model);
    if (!animationIds)
    {
        return Unexpected<Error>{animationIds.error()};
    }
    // Uploaded once per model: a second import of the same model reuses its meshes.
    const bool uploaded = !meshIds->empty() && !m_meshes.find(meshIds->front()).empty();
    if (gpu != nullptr && !uploaded)
    {
        Result<std::vector<AssetId>> added =
            Renderer::uploadModel(*gpu, *model, m_deps.ids, m_meshes, m_deps.log, {.jobs = &m_deps.jobs}, *meshIds);
        if (!added)
        {
            return Unexpected<Error>{added.error()};
        }
    }
    nameMeshes(source, *model, *meshIds);
    keepCollisionMeshes(*model, *meshIds);
    takeAnimations(*model, *meshIds, *animationIds);
    watchModel(source, *meshIds);
    std::string name{source.substr(source.find_last_of('/') + 1)};
    name = name.substr(0, name.find_last_of('.'));
    const entt::entity root = m_scene->create(name);
    m_hierarchy->add(root);
    std::vector<entt::entity> entities{root};
    const std::vector<entt::entity> nodes = Renderer::instantiateModel(*m_scene, *m_hierarchy, *model, *meshIds, root);
    Animation::addModelAnimation(*m_scene, *model, nodes, root, *animationIds);
    entities.insert(entities.end(), nodes.begin(), nodes.end());
    m_triedMeshes.clear(); // a mesh that was missing may have come with it
    ++m_revision;
    return entities;
}

void GameWorld::destroyEntities(std::span<const entt::entity> entities)
{
    ++m_revision;
    // Last first: nodes come after their parents, so children go before the entities they hang under.
    for (auto entity = entities.rbegin(); entity != entities.rend(); ++entity)
    {
        if (m_scene->contains(*entity))
        {
            m_scene->destroy(*entity);
        }
    }
}

std::optional<Scene::Environment> GameWorld::environment() const
{
    if (!Scene::hasEnvironment(*m_scene))
    {
        return std::nullopt;
    }
    return Scene::environment(*m_scene);
}

void GameWorld::nameMeshes(std::string_view source, const Assets::ImportedModel& model,
                           std::span<const AssetId> meshIds)
{
    // "Sponza: mesh_12": the model's file name without its folder and extension, then the mesh's own name.
    std::string stem{source.substr(source.find_last_of('/') + 1)};
    stem = stem.substr(0, stem.find_last_of('.'));
    for (std::size_t i = 0; i < meshIds.size() && i < model.meshes.size(); ++i)
    {
        const std::string& mesh = model.meshes[i].name;
        const std::string part = mesh.empty() ? std::format("mesh {}", i + 1) : mesh;
        m_meshNames[meshIds[i]] = stem.empty() ? part : stem + ": " + part;
        // Its material slots, each once: the materials of its primitives, and the default one of those without (#375).
        std::vector<MaterialSlot> slots;
        for (const Assets::ImportedPrimitive& primitive : model.meshes[i].primitives)
        {
            const std::uint32_t slot = Renderer::materialSlotOf(primitive.material, model.materials.size());
            if (std::ranges::find(slots, slot, &MaterialSlot::slot) != slots.end())
            {
                continue; // another part of the mesh has this slot already
            }
            if (slot >= model.materials.size())
            {
                slots.push_back({.slot = slot, .name = "Default material"});
                continue;
            }
            const std::string& name = model.materials[slot].name;
            slots.push_back({.slot = slot, .name = name.empty() ? std::format("Material {}", slot) : name});
        }
        std::ranges::sort(slots, {}, &MaterialSlot::slot);
        m_materialSlots[meshIds[i]] = std::move(slots);
    }
}

std::vector<GameWorld::MaterialSlot> GameWorld::materialSlots(AssetId mesh) const
{
    const auto found = m_materialSlots.find(mesh);
    return found != m_materialSlots.end() ? found->second : std::vector<MaterialSlot>{};
}

void GameWorld::keepCollisionMeshes(const Assets::ImportedModel& model, std::span<const AssetId> meshIds)
{
    addCollisionMeshes(m_collisionMeshes, model, meshIds);
}

Result<std::string> GameWorld::snapshot() const
{
    return Assets::writeScene(*m_scene, m_deps.components, {.prefabs = m_prefabs.get()});
}

Result<void> GameWorld::restore(std::string_view text)
{
    Fresh fresh = makeScene();
    Result<Assets::SceneReadReport> read = Assets::readScene(text, *fresh.scene, *fresh.hierarchy, m_deps.components,
                                                             "the scene's snapshot", m_prefabs.get());
    if (!read)
    {
        return Unexpected<Error>{read.error()};
    }
    // Like adopt(), but the meshes, their names and the watched models stay: it's the same scene, from before Play.
    // The GPU scene keeps its meshes too; the instances are gathered again at the next update().
    if (m_poser != nullptr)
    {
        m_poser->clear(); // the entities are others now
    }
    m_effects.clear();
    m_nebulas.clear();
    m_compute.clear();
    m_animations = std::move(fresh.animations);
    m_hierarchy = std::move(fresh.hierarchy); // the old hierarchy goes before its scene
    m_scene = std::move(fresh.scene);
    m_instances.clear();
    m_preparedPrefabs.clear(); // a prefab may have changed since
    ++m_sceneCount;            // whatever points into the old scene must go
    ++m_revision;
    return {};
}

std::optional<Math::Sphere> GameWorld::boundsOf(entt::entity entity) const
{
    const auto& registry = m_scene->registry();
    if (!registry.valid(entity))
    {
        return std::nullopt;
    }
    // Every mesh part of the entity and the entities under it, in world space: a model root frames all of it.
    const auto isUnder = [&registry, entity](entt::entity at)
    {
        for (; at != entt::null && registry.valid(at);)
        {
            if (at == entity)
            {
                return true;
            }
            const auto* parent = registry.try_get<Scene::Parent>(at);
            at = parent != nullptr ? parent->entity : entt::null;
        }
        return false;
    };
    bool any = false;
    Math::Vec3 low{};
    Math::Vec3 high{};
    for (const auto [at, renderer] : registry.storage<Renderer::MeshRenderer>()->each())
    {
        const auto* world = registry.try_get<Scene::WorldTransform>(at);
        if (world == nullptr || !isUnder(at))
        {
            continue;
        }
        const Renderer::PlacedParts placed = Renderer::placedParts(m_meshes, renderer, world->matrix);
        for (const Renderer::GpuSubmesh& part : placed.parts)
        {
            const std::optional<Renderer::PosedPart> posed =
                m_poser != nullptr && !placed.missing ? m_poser->find(at, part.mesh) : std::nullopt;
            const Math::MinMax box =
                Math::toMinMax(posed ? Math::transformAabb({.center = {}, .extents = {1.0F, 1.0F, 1.0F}},
                                                           Math::load(posed->pose.world))
                                     : Math::transformAabb(part.bounds, Math::load(placed.world)));
            low = any ? Math::Vec3{std::min(low.x, box.min.x), std::min(low.y, box.min.y), std::min(low.z, box.min.z)}
                      : box.min;
            high =
                any ? Math::Vec3{std::max(high.x, box.max.x), std::max(high.y, box.max.y), std::max(high.z, box.max.z)}
                    : box.max;
            any = true;
        }
    }
    // A canvas in the world: its corners and, bent, its middle.
    if (const std::optional<GameUi::UiPanel> panel = GameUi::worldPanel(*m_scene, entity))
    {
        const Math::Vec2 page = GameUi::panelPage(*panel);
        for (const float across : {0.0F, 0.25F, 0.5F, 0.75F, 1.0F})
        {
            for (const float down : {0.0F, 1.0F})
            {
                const Math::Vec3 p = Math::storeVec3(DirectX::XMVector3TransformCoord(
                    Math::load(GameUi::panelPoint(*panel, page.x * across, page.y * down)), Math::load(panel->world)));
                low = any ? Math::Vec3{std::min(low.x, p.x), std::min(low.y, p.y), std::min(low.z, p.z)} : p;
                high = any ? Math::Vec3{std::max(high.x, p.x), std::max(high.y, p.y), std::max(high.z, p.z)} : p;
                any = true;
            }
        }
    }
    // The sprites and Tilemaps there too (a Tilemap's tiles all name the map).
    std::optional<Math::MinMax> box;
    if (any)
    {
        box = Math::MinMax{.min = low, .max = high};
    }
    if (const std::optional<Math::MinMax> sprites = spriteBounds(*m_scene, m_sprites, entity))
    {
        box = grow(box, *sprites);
    }
    if (!box)
    {
        // Nothing drawn (an empty, a camera, no GPU): a metre around where it is.
        const auto* world = registry.try_get<Scene::WorldTransform>(entity);
        if (world == nullptr)
        {
            return std::nullopt;
        }
        return Math::Sphere{.center = {world->matrix._41, world->matrix._42, world->matrix._43}, .radius = 1.0F};
    }
    return sphereAround(*box);
}

std::string GameWorld::meshName(AssetId mesh) const
{
    const auto found = m_meshNames.find(mesh);
    return found != m_meshNames.end() ? found->second : std::string{};
}

std::vector<std::pair<AssetId, std::string>> GameWorld::meshNames() const
{
    std::vector<std::pair<AssetId, std::string>> out(m_meshNames.begin(), m_meshNames.end());
    std::ranges::sort(out, [](const auto& a, const auto& b) { return a.second < b.second; });
    return out;
}

std::vector<std::pair<AssetId, std::string>> GameWorld::animationNames() const
{
    std::vector<std::pair<AssetId, std::string>> out;
    for (const auto& [id, animation] : m_deps.assets.subAssets(Assets::SubAssetKind::Animation))
    {
        const std::optional<Assets::AssetRecord> model = m_deps.assets.find(animation.owner);
        std::string stem = model ? model->sourcePath.substr(model->sourcePath.find_last_of('/') + 1) : std::string{};
        stem = stem.substr(0, stem.find_last_of('.'));
        const std::string name =
            animation.name.empty() ? std::format("animation {}", animation.index + 1) : animation.name;
        out.emplace_back(id, stem.empty() ? name : stem + ": " + name);
    }
    std::ranges::sort(out, [](const auto& a, const auto& b)
                      { return a.second != b.second ? a.second < b.second : a.first < b.first; });
    return out;
}

namespace
{
/// @brief The newest write time of the files in a model's folder (its .gltf, .bin and textures), .meta sidecars aside.
std::filesystem::file_time_type newestIn(const std::filesystem::path& folder)
{
    // min(), not {}: libstdc++'s file clock counts from 2174, so today's file times are negative there and a
    // zero start would always win (hot reload never saw a change on Linux).
    std::filesystem::file_time_type newest = std::filesystem::file_time_type::min();
    std::error_code error;
    for (auto it = std::filesystem::recursive_directory_iterator(folder, error);
         !error && it != std::filesystem::recursive_directory_iterator(); it.increment(error))
    {
        if (it->is_regular_file(error) && it->path().extension() != ".meta")
        {
            newest = std::max(newest, it->last_write_time(error));
        }
    }
    return newest;
}
} // namespace

void GameWorld::watchModel(std::string_view source, std::span<const AssetId> meshIds)
{
    const Result<std::filesystem::path> native = m_deps.assets.files().nativePath(source);
    if (!native)
    {
        return; // not on disk (a test's memory mount): nothing to watch
    }
    if (std::ranges::any_of(m_models, [source](const WatchedModel& model) { return model.source == source; }))
    {
        return;
    }
    const std::filesystem::path folder = native->parent_path();
    m_models.push_back({.source = std::string{source},
                        .folder = folder,
                        .meshIds = {meshIds.begin(), meshIds.end()},
                        .newest = newestIn(folder)});
}

std::size_t GameWorld::reloadChangedModels(Renderer::GpuScene* gpu, bool now)
{
    // Twice a second: a look at a model folder's file times costs little, but not at every frame.
    const auto clock = std::chrono::steady_clock::now();
    if (!now && clock - m_lastReloadCheck < std::chrono::milliseconds(500))
    {
        return 0;
    }
    m_lastReloadCheck = clock;
    std::size_t reloaded = 0;
    for (WatchedModel& model : m_models)
    {
        const std::filesystem::file_time_type newest = newestIn(model.folder);
        if (newest <= model.newest)
        {
            continue;
        }
        // A file written moments ago may still be being written (an image editor saving): wait for it to settle.
        if (!now && std::filesystem::file_time_type::clock::now() - newest < std::chrono::milliseconds(300))
        {
            continue;
        }
        model.newest = newest;
        Result<Assets::ImportedModel> imported =
            Assets::importGltf(m_deps.assets.files(), model.source, m_deps.log, &m_deps.jobs);
        if (!imported)
        {
            MEOW2_LOG_WARN(m_deps.log, "{} changed but can't be read: {}; the old one stays", model.source,
                           imported.error());
            continue;
        }
        if (gpu != nullptr)
        {
            // The same mesh IDs: the scene's MeshRenderers point at them, so they draw the new meshes, materials and
            // textures from the next update on.
            Result<std::vector<AssetId>> uploaded = Renderer::uploadModel(
                *gpu, *imported, m_deps.ids, m_meshes, m_deps.log, {.jobs = &m_deps.jobs}, model.meshIds);
            if (!uploaded)
            {
                MEOW2_LOG_WARN(m_deps.log, "{} changed but can't be uploaded: {}", model.source, uploaded.error());
                continue;
            }
        }
        nameMeshes(model.source, *imported, model.meshIds);
        keepCollisionMeshes(*imported, model.meshIds);
        // Its animations may be others now; without IDs only its skins are taken.
        const Result<AssetId> modelId = m_deps.assets.importSource(model.source); // registered long ago
        const Result<std::vector<AssetId>> animationIds =
            modelId ? Renderer::animationIds(m_deps.assets, *modelId, *imported)
                    : Result<std::vector<AssetId>>{std::vector<AssetId>{}};
        takeAnimations(*imported, model.meshIds,
                       animationIds ? std::span<const AssetId>{*animationIds} : std::span<const AssetId>{});
        MEOW2_LOG_INFO(m_deps.log, "Reloaded {} (its file or a texture changed)", model.source);
        ++m_revision;
        ++reloaded;
    }
    return reloaded;
}
} // namespace Meow2::Game
