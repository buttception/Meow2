/// @file
/// @brief SceneView: opening a model or the cube grid.

#include "SceneView.h"

#include <Meow2/Assets/Gltf/GltfImporter.h>
#include <Meow2/Assets/SceneFile.h>
#include <Meow2/Core/Memory/GlobalTracking.h>
#include <Meow2/GameUi/UiWidgets.h>
#include <Meow2/Math/Transform.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <format>
#include <functional>
#include <optional>
#include <utility>

namespace Meow2::RendererApp
{
std::filesystem::path findSample(const std::filesystem::path& sampleRoot, const std::string& name)
{
    std::error_code error;
    const std::filesystem::path folder = sampleRoot / "Models" / name;
    for (const std::filesystem::path& file :
         {folder / "glTF" / (name + ".gltf"), folder / "glTF-Binary" / (name + ".glb")})
    {
        if (std::filesystem::exists(file, error))
        {
            return file;
        }
    }
    return {};
}

std::filesystem::path findSampleFile(const std::filesystem::path& sampleRoot, const std::string& name, bool binary)
{
    std::error_code error;
    const std::filesystem::path file = binary ? sampleRoot / "Models" / name / "glTF-Binary" / (name + ".glb")
                                              : sampleRoot / "Models" / name / "glTF" / (name + ".gltf");
    return std::filesystem::exists(file, error) ? file : std::filesystem::path{};
}

SceneView::SceneView(const SceneViewDeps& deps, std::string name)
    : m_deps(deps)
    , m_name(std::move(name))
    , m_prefabs(std::make_unique<Assets::PrefabLibrary>(Assets::PrefabLibraryDeps{
          .assets = deps.assets, .components = deps.components, .ids = deps.ids, .jobs = deps.jobs, .log = deps.log}))
    , m_world(std::make_unique<Scene::Scene>(deps.ids, Memory::globalTracker(), deps.jobs.threadCount()))
    , m_hierarchy(std::make_unique<Scene::TransformHierarchy>(*m_world, deps.jobs))
{
    deps.components.registerAll(*m_world); // every pool before anything touches it (techstack §25)
}

std::string folderMountName(const std::filesystem::path& folder)
{
    // A hash of the folder's path: the same folder always gets the same mount, so an asset's virtual path never
    // changes meaning (the asset manager keeps its records), and two folders never share one.
    const std::size_t hash = std::hash<std::string>{}(folder.lexically_normal().generic_string());
    return std::format("f{:016x}", static_cast<std::uint64_t>(hash));
}

std::filesystem::path scenePathFor(const std::filesystem::path& model)
{
    std::filesystem::path scene = model;
    scene.replace_extension(Assets::c_sceneExtension);
    return scene;
}

bool isSceneFile(const std::filesystem::path& file)
{
    return file.extension() == Assets::c_sceneExtension;
}

Result<std::string> SceneView::mountFolder(const SceneViewDeps& deps, const std::filesystem::path& folder)
{
    const std::string name = folderMountName(folder);
    if (!deps.files.isMounted(name))
    {
        if (Result<void> mounted = deps.files.mountDirectory(name, folder, FileSystem::MountAccess::ReadWrite);
            !mounted)
        {
            return Unexpected<Error>{mounted.error()};
        }
    }
    return name;
}

Result<std::unique_ptr<SceneView>> SceneView::open(const SceneViewDeps& deps, const std::filesystem::path& file)
{
    return isSceneFile(file) ? openScene(deps, file) : openModel(deps, file);
}

Result<std::unique_ptr<SceneView>> SceneView::openScene(const SceneViewDeps& deps, const std::filesystem::path& file)
{
    const auto start = std::chrono::steady_clock::now();
    Result<std::string> mount = mountFolder(deps, file.parent_path());
    if (!mount)
    {
        return Unexpected<Error>{mount.error()};
    }
    // The models' .meta files in the scene's folder and below say which model each mesh ID belongs to.
    if (Result<std::size_t> scanned = deps.assets.scan(*mount); !scanned)
    {
        return Unexpected<Error>{scanned.error()};
    }
    auto view = std::make_unique<SceneView>(deps, file.filename().string());
    const std::string path = *mount + "/" + file.filename().string();
    Result<Assets::SceneReadReport> read =
        Assets::loadScene(deps.files, path, *view->m_world, *view->m_hierarchy, deps.components, view->m_prefabs.get());
    if (!read)
    {
        return Unexpected<Error>{read.error()};
    }
    for (const std::string& warning : read->warnings)
    {
        MEOW2_LOG_WARN(deps.log, "{}", warning);
    }
    const Renderer::SceneModels models =
        Renderer::importSceneModels(*view->m_world, deps.assets, view->m_meshes, deps.log, &deps.jobs);
    for (const std::string& warning : models.warnings)
    {
        MEOW2_LOG_WARN(deps.log, "{}: {}", view->m_name, warning);
    }
    const std::uint32_t instances = Renderer::sceneInstanceCount(*view->m_world, models, view->m_meshes);
    Result<std::unique_ptr<Renderer::GpuScene>> gpu =
        Renderer::GpuScene::create(deps.device, deps.pipelines,
                                   {.shader = deps.shader,
                                    .deferredShader = deps.deferredShader,
                                    .shadowShader = deps.shadowShader,
                                    .rayShadowShader = deps.rayShadowShader,
                                    .probeShader = deps.probeShader,
                                    .occlusionShader = deps.occlusionShader,
                                    .screenSpaceShader = deps.screenSpaceShader,
                                    .fogShader = deps.fogShader,
                                    .instanceCapacity = std::max(instances, 1U),
                                    .colorFormat = deps.colorFormat});
    if (!gpu)
    {
        return Unexpected<Error>{gpu.error()};
    }
    view->m_gpu = std::move(*gpu);
    view->m_gpu->setSky(deps.sky);
    if (Result<void> uploaded =
            Renderer::uploadSceneModels(*view->m_gpu, models, view->m_meshes, deps.ids, deps.log, deps.textures);
        !uploaded)
    {
        return Unexpected<Error>{uploaded.error()};
    }
    if (Result<void> sign = Renderer::addMissingMesh(*view->m_world, *view->m_gpu, view->m_meshes); !sign)
    {
        return Unexpected<Error>{sign.error()};
    }
    for (const Renderer::SceneModelImport& model : models.models)
    {
        view->m_animationLibrary.addModel(model.data, model.meshIds, model.animationIds);
    }
    view->m_savePath = file;
    view->m_saveVirtualPath = path;
    view->finishLoading();
    view->m_importMilliseconds =
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    MEOW2_LOG_INFO(deps.log, "Opened {}: {} entities ({} migrated, {} unknown components kept), {} models in {:.0f} ms",
                   view->m_name, read->entities, read->migrated, read->unknown, models.models.size(),
                   view->m_importMilliseconds);
    return view;
}

std::optional<Math::Aabb> SceneView::gather(std::vector<Renderer::InstanceDesc>& out)
{
    if (m_materials == nullptr)
    {
        m_materials = std::make_unique<Renderer::MaterialLibrary>(Renderer::MaterialLibraryDeps{
            .gpu = *m_gpu, .assets = m_deps.assets, .jobs = &m_deps.jobs, .log = m_deps.log});
    }
    m_materials->prepare(*m_world);
    if (m_poser == nullptr)
    {
        m_poser = std::make_unique<Game::MeshPoser>(*m_gpu, m_deps.log);
        m_skeletons =
            std::make_unique<Animation::AnimationSystem>(*m_world, *m_hierarchy, m_animationLibrary, m_deps.jobs);
    }
    m_poser->update(*m_world, *m_skeletons, m_animationLibrary, m_meshes);
    return Renderer::gatherInstances(*m_world, m_meshes, out, nullptr, m_materials->lookup(), m_poser->lookup());
}

std::vector<Renderer::SpriteQuad> SceneView::gatherSprites(double seconds, const Math::Frustum& frustum,
                                                           const Math::Vec3& camera)
{
    std::vector<Renderer::SpriteQuad> sprites;
    if (m_materials == nullptr)
    {
        return sprites; // made by gather(), when the scene was loaded
    }
    const auto lookup = [this](AssetId texture) -> std::optional<Renderer::SpriteTexture>
    {
        if (m_failedSpriteTextures.contains(texture))
        {
            return std::nullopt;
        }
        Result<std::uint32_t> index = m_materials->requireTexture(texture);
        if (!index)
        {
            m_failedSpriteTextures.insert(texture);
            MEOW2_LOG_WARN(m_deps.log, "Sprite texture {} can't be loaded: {}", texture.uuid().toString(),
                           index.error());
            return std::nullopt;
        }
        const std::array<std::uint32_t, 2> size = m_gpu->textureSize(*index);
        return Renderer::SpriteTexture{
            .heapIndex = m_gpu->textureHeapIndex(*index), .width = size[0], .height = size[1]};
    };
    m_spriteGatherer.gather(*m_world, lookup, seconds, m_sprites);
    Renderer::cullSprites(m_sprites, frustum, sprites, camera);
    return sprites;
}

const Renderer::SpriteLighting* SceneView::gatherSpriteLighting()
{
    if (!Scene::is2D(*m_world))
    {
        return nullptr;
    }
    Game::gatherSpriteLighting(*m_world, m_lightOccluders, m_spriteLighting);
    return &m_spriteLighting;
}

Renderer::FontLibrary& SceneView::fonts()
{
    if (m_fonts == nullptr)
    {
        m_fonts = std::make_unique<Renderer::FontLibrary>(
            Renderer::FontLibraryDeps{.gpu = *m_gpu, .assets = m_deps.assets, .log = m_deps.log});
        if (!m_deps.uiFont.empty())
        {
            if (Result<void> set = m_fonts->setDefaultFont(m_deps.uiFont, "Barlow Semi Condensed"); !set)
            {
                MEOW2_LOG_WARN(m_deps.log, "UI default font: {}", set.error());
            }
        }
    }
    return *m_fonts;
}

std::optional<GameUi::UiFont> SceneView::defaultUiFont()
{
    return m_gpu != nullptr ? fonts().font({}) : std::nullopt;
}

std::vector<GameUi::UiQuad> SceneView::gatherUi(std::uint32_t width, std::uint32_t height)
{
    std::vector<GameUi::UiQuad> quads;
    if (m_materials == nullptr || width == 0 || height == 0)
    {
        return quads; // the material library is made by gather(), when the scene was loaded
    }
    GameUi::applyUiWidgets(*m_world); // fills, handles and checkmarks follow the saved values
    GameUi::layoutUi(*m_world, static_cast<float>(width), static_cast<float>(height), m_uiElements);
    if (m_uiElements.empty())
    {
        return quads;
    }
    Renderer::FontLibrary& uiFonts = fonts();
    const auto textures = [this](AssetId texture) -> std::optional<GameUi::UiTexture>
    {
        if (m_failedSpriteTextures.contains(texture))
        {
            return std::nullopt;
        }
        Result<std::uint32_t> index = m_materials->requireTexture(texture);
        if (!index)
        {
            m_failedSpriteTextures.insert(texture);
            MEOW2_LOG_WARN(m_deps.log, "UI texture {} can't be loaded: {}", texture.uuid().toString(), index.error());
            return std::nullopt;
        }
        const std::array<std::uint32_t, 2> size = m_gpu->textureSize(*index);
        return GameUi::UiTexture{.heapIndex = m_gpu->textureHeapIndex(*index), .width = size[0], .height = size[1]};
    };
    GameUi::buildUiQuads(*m_world, m_uiElements, textures, uiFonts.lookup(), quads);
    return quads;
}

void SceneView::finishLoading()
{
    m_hierarchy->update();
    std::vector<Renderer::InstanceDesc> instances;
    if (const std::optional<Math::Aabb> bounds = gather(instances))
    {
        m_center = bounds->center;
        const Math::Vec3& e = bounds->extents;
        // A floor only against an empty or flat-point model: some samples are millimetres across (MetalRoughSpheres-
        // NoTextures is 7 mm), and a larger floor would frame them from too far away.
        m_radius = std::max(std::sqrt(e.x * e.x + e.y * e.y + e.z * e.z), 1e-5F);
    }
    m_gpu->setInstances(instances);
    std::vector<Renderer::LightDesc> lights;
    Renderer::gatherLights(*m_world, lights);
    m_gpu->setLights(lights);
}

void SceneView::gatherStars(std::vector<Renderer::StarDesc>& out) const
{
    Renderer::gatherStars(*m_world, out);
}

std::optional<Scene::Environment> SceneView::environment() const
{
    if (!Scene::hasEnvironment(*m_world))
    {
        return std::nullopt;
    }
    return Scene::environment(*m_world);
}

Result<std::filesystem::path> SceneView::saveScene(const Scene::Environment& environment)
{
    if (m_savePath.empty())
    {
        return fail(ErrorCode::Unsupported,
                    m_saveProblem.empty() ? std::string{"this scene can't be saved"} : m_saveProblem);
    }
    Scene::setEnvironment(*m_world, environment); // saved as the file's [settings.Environment]
    if (Result<void> saved = Assets::saveScene(m_deps.files, m_saveVirtualPath, *m_world, m_deps.components,
                                               {.componentVersions = {}, .prefabs = m_prefabs.get()});
        !saved)
    {
        return Unexpected<Error>{saved.error()};
    }
    MEOW2_LOG_INFO(m_deps.log, "Saved {}", m_savePath.string());
    return m_savePath;
}

SceneView::~SceneView()
{
    // The GPU scene first: it's a device user, and its buffers go back to the device it was made on.
    m_gpu.reset();
    m_skeletons.reset(); // before what it refers to
    m_hierarchy.reset();
    m_world.reset();
}

Result<std::unique_ptr<SceneView>> SceneView::openModel(const SceneViewDeps& deps, const std::filesystem::path& file)
{
    const auto start = std::chrono::steady_clock::now();
    // The model's folder gets a read-write mount of its own, so its buffers and images are found next to it and its
    // .meta (stable mesh IDs) and scene file can be written there.
    Result<std::string> mount = mountFolder(deps, file.parent_path());
    if (!mount)
    {
        return Unexpected<Error>{mount.error()};
    }
    const std::string source = *mount + "/" + file.filename().string();
    Result<Assets::ImportedModel> model = Assets::importGltf(deps.files, source, deps.log, &deps.jobs);
    if (!model)
    {
        return Unexpected<Error>{model.error()};
    }

    auto view = std::make_unique<SceneView>(deps, file.filename().string());
    // Stable mesh IDs from the model's .meta, so a saved scene can name its meshes. A folder that can't be written
    // (a read-only share) still opens, with throw-away IDs; it just can't be saved as a scene.
    std::vector<AssetId> stableIds;
    Result<AssetId> modelId = deps.assets.importSource(source);
    if (modelId)
    {
        if (Result<std::vector<AssetId>> ids = deps.assets.meshIds(*modelId, model->meshes.size()))
        {
            stableIds = std::move(*ids);
        }
        else
        {
            view->m_saveProblem = std::format("can't keep the mesh IDs: {}", ids.error().message);
        }
    }
    else
    {
        view->m_saveProblem = std::format("can't write the model's .meta: {}", modelId.error().message);
    }
    if (view->m_saveProblem.empty())
    {
        view->m_savePath = scenePathFor(file);
        view->m_saveVirtualPath = *mount + "/" + view->m_savePath.filename().string();
    }
    else
    {
        MEOW2_LOG_WARN(deps.log, "{}: {}; it can't be saved as a scene", view->m_name, view->m_saveProblem);
    }
    std::uint32_t parts = 0;
    for (const Assets::ImportedNode& node : model->nodes)
    {
        parts += node.mesh >= 0
                     ? static_cast<std::uint32_t>(model->meshes[static_cast<std::size_t>(node.mesh)].primitives.size())
                     : 0;
    }
    Result<std::unique_ptr<Renderer::GpuScene>> gpu =
        Renderer::GpuScene::create(deps.device, deps.pipelines,
                                   {.shader = deps.shader,
                                    .deferredShader = deps.deferredShader,
                                    .shadowShader = deps.shadowShader,
                                    .rayShadowShader = deps.rayShadowShader,
                                    .probeShader = deps.probeShader,
                                    .occlusionShader = deps.occlusionShader,
                                    .screenSpaceShader = deps.screenSpaceShader,
                                    .fogShader = deps.fogShader,
                                    .instanceCapacity = std::max(parts, 1U),
                                    .colorFormat = deps.colorFormat});
    if (!gpu)
    {
        return Unexpected<Error>{gpu.error()};
    }
    view->m_gpu = std::move(*gpu);
    view->m_gpu->setSky(deps.sky);
    Result<std::vector<AssetId>> meshIds =
        Renderer::uploadModel(*view->m_gpu, *model, deps.ids, view->m_meshes, deps.log, deps.textures, stableIds);
    if (!meshIds)
    {
        return Unexpected<Error>{meshIds.error()};
    }
    view->m_nodeEntities = Renderer::instantiateModel(*view->m_world, *view->m_hierarchy, *model, *meshIds);
    view->m_animationLibrary.addModel(*model, *meshIds, {}); // the skins; pose() plays the animations itself
    Animation::addModelAnimation(*view->m_world, *model, view->m_nodeEntities, entt::null, {});
    for (std::size_t i = 0; i < model->nodes.size(); ++i)
    {
        const Assets::ImportedNode& node = model->nodes[i];
        view->m_restTransforms.push_back(node.local);
        view->m_restWeights.push_back(node.weights);
        if (node.camera >= 0)
        {
            const Assets::ImportedCamera& camera = model->cameras[static_cast<std::size_t>(node.camera)];
            std::string name = !camera.name.empty() ? camera.name : node.name;
            view->m_cameras.push_back({.name = name.empty() ? std::format("Camera {}", view->m_cameras.size()) : name,
                                       .node = static_cast<std::int32_t>(i),
                                       .lens = camera});
        }
    }
    // What the file's animations move casts into the sun's shadow every frame; the rest is cached. A node moves if a
    // channel drives it or any of its parents (parents come first, so one pass settles it). The editor will infer this
    // from components instead (M14).
    std::vector<bool> movable(model->nodes.size(), false);
    for (const Assets::ImportedAnimation& animation : model->animations)
    {
        for (const Assets::ImportedChannel& channel : animation.channels)
        {
            if (channel.node >= 0 && static_cast<std::size_t>(channel.node) < movable.size())
            {
                movable[static_cast<std::size_t>(channel.node)] = true;
            }
        }
    }
    for (std::size_t i = 0; i < model->nodes.size(); ++i)
    {
        const std::int32_t parent = model->nodes[i].parent;
        if (parent >= 0 && movable[static_cast<std::size_t>(parent)])
        {
            movable[i] = true;
        }
        if (movable[i])
        {
            // Animated: its transform's mobility says so, so the renderer draws it into the shadows every frame.
            if (auto* local = view->m_world->registry().try_get<Scene::LocalTransform>(view->m_nodeEntities[i]))
            {
                local->mobility = Scene::Mobility::Movable;
            }
        }
    }
    view->m_animations = std::move(model->animations);
    view->finishLoading();
    view->m_importMilliseconds =
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    MEOW2_LOG_INFO(deps.log, "Opened {}: {} nodes, {} meshes, {} materials, {} images in {:.0f} ms", view->m_name,
                   model->nodes.size(), model->meshes.size(), model->materials.size(), model->images.size(),
                   view->m_importMilliseconds);
    return view;
}

void SceneView::pose(int animation, float seconds)
{
    const bool animated = animation >= 0 && static_cast<std::size_t>(animation) < m_animations.size();
    for (std::size_t i = 0; i < m_nodeEntities.size(); ++i)
    {
        const Math::Transform local =
            animated ? Assets::animatedTransform(m_animations[static_cast<std::size_t>(animation)],
                                                 static_cast<std::int32_t>(i), m_restTransforms[i], seconds)
                     : m_restTransforms[i];
        m_hierarchy->setLocal(m_nodeEntities[i], local);
        if (auto* skinned = m_world->registry().try_get<Animation::SkinnedMesh>(m_nodeEntities[i]))
        {
            skinned->weights = m_restWeights[i];
        }
    }
    if (animated)
    {
        for (const Assets::ImportedChannel& channel : m_animations[static_cast<std::size_t>(animation)].channels)
        {
            const auto node = static_cast<std::size_t>(channel.node);
            if (channel.path != Assets::AnimationPath::Weights || channel.node < 0 || node >= m_nodeEntities.size())
            {
                continue;
            }
            if (auto* skinned = m_world->registry().try_get<Animation::SkinnedMesh>(m_nodeEntities[node]))
            {
                Assets::sampleWeights(channel, seconds, skinned->weights);
            }
        }
    }
    m_hierarchy->update();
    std::vector<Renderer::InstanceDesc> instances;
    static_cast<void>(gather(instances));
    m_gpu->setInstances(instances);
    std::vector<Renderer::LightDesc> lights;
    Renderer::gatherLights(*m_world, lights);
    m_gpu->setLights(lights);
}

Math::Mat4 SceneView::nodeWorld(std::int32_t node) const
{
    if (node < 0 || static_cast<std::size_t>(node) >= m_nodeEntities.size())
    {
        return Math::toMat4(Math::Transform{});
    }
    const auto* world =
        m_world->registry().try_get<Scene::WorldTransform>(m_nodeEntities[static_cast<std::size_t>(node)]);
    return world != nullptr ? world->matrix : Math::toMat4(Math::Transform{});
}

Result<std::unique_ptr<SceneView>> SceneView::cubeGrid(const SceneViewDeps& deps, std::uint32_t count)
{
    auto view = std::make_unique<SceneView>(deps, "Cube grid");
    Result<std::unique_ptr<Renderer::GpuScene>> gpu =
        Renderer::GpuScene::create(deps.device, deps.pipelines,
                                   {.shader = deps.shader,
                                    .deferredShader = deps.deferredShader,
                                    .shadowShader = deps.shadowShader,
                                    .rayShadowShader = deps.rayShadowShader,
                                    .probeShader = deps.probeShader,
                                    .occlusionShader = deps.occlusionShader,
                                    .screenSpaceShader = deps.screenSpaceShader,
                                    .fogShader = deps.fogShader,
                                    .instanceCapacity = count,
                                    .colorFormat = deps.colorFormat});
    if (!gpu)
    {
        return Unexpected<Error>{gpu.error()};
    }
    view->m_gpu = std::move(*gpu);
    view->m_gpu->setSky(deps.sky);
    if (Result<std::uint32_t> cube = view->m_gpu->addMesh(Renderer::makeCube()); !cube)
    {
        return Unexpected<Error>{cube.error()};
    }
    // A cube 47 on a side, 3 units apart; no materials, so each cube's colour comes from its index.
    constexpr std::uint32_t c_side = 47;
    std::vector<Renderer::InstanceDesc> instances(count);
    for (std::uint32_t i = 0; i < count; ++i)
    {
        Math::Transform transform;
        transform.position = Math::WorldPosition{(static_cast<float>(i % c_side) - 23.0F) * 3.0F,
                                                 (static_cast<float>((i / c_side) % c_side) - 23.0F) * 3.0F,
                                                 (static_cast<float>(i / (c_side * c_side)) - 23.0F) * 3.0F};
        instances[i].world = Math::toMat4(transform);
        instances[i].material = i + 1;
    }
    view->m_gpu->setInstances(instances);
    view->m_radius = 70.0F;
    return view;
}
} // namespace Meow2::RendererApp
