#pragma once

/// @file
/// @brief GameWorld: the scene the editor shows and the Player plays: its entities and transforms, the GPU meshes they
/// draw, and opening,
///        saving and starting scenes.

#include <Meow2/Animation/AnimationLibrary.h>
#include <Meow2/Animation/AnimationSystem.h>
#include <Meow2/Assets/AssetManager.h>
#include <Meow2/Assets/PrefabLibrary.h>
#include <Meow2/Assets/SceneFile.h>
#include <Meow2/Core/Id/UuidGenerator.h>
#include <Meow2/Core/Jobs/JobSystem.h>
#include <Meow2/Core/Log/Logger.h>
#include <Meow2/Core/Result.h>
#include <Meow2/Effects/ComputeScene.h>
#include <Meow2/Effects/EffectScene.h>
#include <Meow2/Effects/NebulaScene.h>
#include <Meow2/Game/AnimationAudience.h>
#include <Meow2/Game/LightOccluders2D.h>
#include <Meow2/Game/MeshPoser.h>
#include <Meow2/Game/ViewportCamera.h>
#include <Meow2/GameUi/UiDraw.h>
#include <Meow2/GameUi/UiLayout.h>
#include <Meow2/GameUi/UiWidgets.h>
#include <Meow2/GameUi/UiWorld.h>
#include <Meow2/Graphics/Renderer/FontLibrary.h>
#include <Meow2/Graphics/Renderer/GpuScene.h>
#include <Meow2/Graphics/Renderer/MaterialLibrary.h>
#include <Meow2/Graphics/Renderer/SceneModel.h>
#include <Meow2/Graphics/Renderer/Sprites.h>
#include <Meow2/Math/Bounds.h>
#include <Meow2/Physics/CollisionMeshes.h>
#include <Meow2/Scene/CameraShake.h>
#include <Meow2/Scene/ComponentRegistry.h>
#include <Meow2/Scene/Environment.h>
#include <Meow2/Scene/Scene.h>
#include <Meow2/Scene/TransformHierarchy.h>

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace Meow2::Game
{
/// @brief The light a new scene starts with (`scene.new`): a sun 55° high, behind the default main camera (which
///        stands on −Z looking +Z, so the sun's azimuth is about 180°), and an exposure for daylight. The engine's
///        own Environment defaults (35° high, in front of that camera, exposure 1) read as dusk in the editor. The sun
///        has its real size, so shadows soften with distance. Stars and a moon wait for it to be lowered.
///        Changing these doesn't touch saved scenes: each file keeps its own Environment.
inline constexpr Scene::Environment c_newSceneEnvironment{.sunElevation = 55.0F,
                                                          .sunAzimuth = 200.0F,
                                                          .sunColor = {1.0F, 1.0F, 1.0F, 1.0F},
                                                          .sunIntensity = 3.0F,
                                                          .exposure = 2.5F,
                                                          .sunSize = 0.53F,
                                                          .stars = 1.0F,
                                                          .milkyWay = 1.0F,
                                                          .moon = 0.15F};

/// @brief What a GameWorld uses. Plain data; everything must outlive the world.
struct GameWorldDeps
{
    UuidGenerator& ids;                         ///< Entity and asset IDs.
    Jobs::JobSystem& jobs;                      ///< Runs the transform hierarchy's update.
    const Scene::ComponentRegistry& components; ///< What scene files save and load.
    Assets::AssetManager& assets;               ///< Models' stable mesh IDs; a scene's models by mesh ID.
    Log::Logger& log;                           ///< Import and scene-file warnings.
    /// @brief The game UI's default font file (Barlow Semi Condensed), for texts that name none; empty: those texts
    ///        aren't drawn.
    std::span<const std::byte> uiFont{};
};

/// @brief Whether an entity is one of `roots` or under one (an ancestor through Parent is): the selection outline's
///        rule, so selecting a model's root or a level's parent outlines all of it.
/// @param scene  The scene.
/// @param entity The entity; null or gone is never under anything.
/// @param roots  The selected entities.
/// @return True if it or an ancestor is in `roots`.
[[nodiscard]] bool underSelection(const Scene::Scene& scene, entt::entity entity, std::span<const entt::entity> roots);

/// @brief The entities of the sprites (and Tilemaps) that are selected or under a selected entity (underSelection()).
/// @param scene    The scene.
/// @param quads    The gathered sprite quads (each names its entity; a Tilemap's tiles all name the map).
/// @param selected The selection; IDs not in the scene are ignored.
/// @return Each such entity once (entt::entity's value), in the order first met.
[[nodiscard]] std::vector<std::uint32_t> selectedSpriteEntities(const Scene::Scene& scene,
                                                                std::span<const Renderer::SpriteQuad> quads,
                                                                std::span<const EntityId> selected);

/// @brief The box around sprite quads in world space: every quad, or only those of `under` and the entities under it
///        (a parent with sprite children, a Tilemap's tiles). What F frames and a scene's bounds include.
/// @param scene The scene (for parents).
/// @param quads The gathered quads.
/// @param under The entity whose quads count, with those under it; entt::null for all.
/// @return The box, or nothing when no quad counts.
[[nodiscard]] std::optional<Math::MinMax>
spriteBounds(const Scene::Scene& scene, std::span<const Renderer::SpriteQuad> quads, entt::entity under = entt::null);

/// @brief selectedSpriteEntities() for a gathered list (its parallax layers included): its sprites' quads, and each
///        tilemap once by its entity (not tile by tile).
/// @param scene    The scene.
/// @param sprites  The gathered sprites and tilemaps.
/// @param selected The selection.
/// @return Each such entity once, sprites first.
[[nodiscard]] std::vector<std::uint32_t> selectedSpriteEntities(const Scene::Scene& scene,
                                                                const Renderer::SpriteList& sprites,
                                                                std::span<const EntityId> selected);

/// @brief spriteBounds() for a gathered list: its sprites' quads, and each tilemap's box (not tile by tile); parallax
///        layers where they were placed.
/// @param scene   The scene.
/// @param sprites The gathered sprites and tilemaps.
/// @param under   The entity whose sprites count, with those under it; entt::null for all.
/// @return The box, or nothing when nothing counts.
[[nodiscard]] std::optional<Math::MinMax> spriteBounds(const Scene::Scene& scene, const Renderer::SpriteList& sprites,
                                                       entt::entity under = entt::null);

/// @brief The scene of the editor and the Player: a `Scene` with its transform hierarchy and the registry's components,
/// and the GPU meshes
///        its entities draw.
///
/// newScene() starts an empty one (a main camera and an Environment), openScene() and saveScene() read and write
/// `.m2scene` files (docs/wiki/SceneFiles.md), importModel() brings a glTF model in. update() keeps the GPU scene in
/// step: it updates the world transforms and hands every instance to GpuScene::setInstances(), which uploads only what
/// moved. Without a GPU (tests, the offscreen platform) everything but the upload still happens.
/// @par Thread safety
/// Not thread-safe; the main thread (the transform update runs jobs internally).
/// @par Lifetime
/// Opening or starting a scene replaces the Scene: references from scene() don't outlive that.
class GameWorld
{
public:
    /// @brief A world with an empty scene.
    /// @param deps What it uses.
    explicit GameWorld(const GameWorldDeps& deps);

    /// @brief Builds the test scene into the current one: a 12 × 12 m ground slab, five coloured cubes and a main
    ///        camera 8 m back. Its meshes are made on the fly (no model files), so it's for tests, not for saving.
    /// @param gpu Where the meshes and materials go; null without a GPU.
    /// @return Nothing, or the GPU scene's error.
    Result<void> buildDefaultScene(Renderer::GpuScene* gpu);

    /// @brief Gives an empty GPU scene for a new or opened scene (GameRenderer::resetScene()), or null without a GPU.
    using FreshGpu = std::function<Renderer::GpuScene*()>;

    /// @brief Replaces the scene with a new one: a main camera looking at the origin, and c_newSceneEnvironment.
    ///
    /// A 2D scene's camera stands 10 m back on −Z looking straight along +Z, orthographic, 10 m of the XY plane high;
    /// its Environment is 2D (a background colour instead of the sky) with an exposure of 1.
    /// @param freshGpu Empties the GPU scene; unset without a GPU.
    /// @param mode     3D or 2D.
    void newScene(const FreshGpu& freshGpu = {}, Scene::SceneMode mode = Scene::SceneMode::ThreeD);

    /// @brief Replaces the scene with a scene file's, and uploads the models it uses.
    /// @param path Virtual path of the `.m2scene` (its models' `.meta` files must be registered with the assets).
    /// @param freshGpu Empties the GPU scene, called only once the file was read; unset without a GPU.
    /// @return What was read (warnings are logged too), or the error; on an error the current scene and the GPU
    ///         scene are kept as they were.
    Result<Assets::SceneReadReport> openScene(std::string_view path, const FreshGpu& freshGpu = {});

    /// @brief A scene read but not shown yet: loadScene() makes one, showScene() takes it.
    ///
    /// The world goes on with its scene meanwhile, so a game can play a loading screen while readModels() reads the
    /// next scene's models on another thread.
    /// @par Thread safety
    /// Not thread-safe: one thread at a time.
    struct LoadedScene;

    /// @brief Frees a LoadedScene (whose type only GameWorld.cpp knows).
    struct LoadedSceneDeleter
    {
        /// @brief Deletes it.
        /// @param scene The scene; may be null.
        void operator()(LoadedScene* scene) const;
    };

    /// @brief An owned LoadedScene; it must not outlive the world.
    using LoadedScenePtr = std::unique_ptr<LoadedScene, LoadedSceneDeleter>;

    /// @brief Reads a scene file and finds the models it needs, without touching the current scene. openScene() is
    ///        loadScene(), readModels() and showScene().
    /// @param path Virtual path of the `.m2scene`.
    /// @return The scene, or the error.
    [[nodiscard]] Result<LoadedScenePtr> loadScene(std::string_view path);

    /// @brief loadScene() from text: a snapshot() of a scene that other scenes have replaced since.
    /// @param text `.m2scene` text.
    /// @param name What it's called in messages.
    /// @return The scene, or the error.
    [[nodiscard]] Result<LoadedScenePtr> loadSceneText(std::string_view text, std::string_view name);

    /// @brief Reads the models a loaded scene needs from their files (the slow part). Not needed for a scene without
    ///        models.
    /// @param loaded   The scene; it keeps the models until it's shown.
    /// @param assets   Reads them: the world's.
    /// @param log      Receives warnings.
    /// @param jobs     Decodes images in parallel; null: one after another.
    /// @param progress As for Renderer::readSceneModels().
    /// @note May run on any thread while the world is used on its own, as long as nothing else touches `loaded`.
    static void readModels(LoadedScene& loaded, Assets::AssetManager& assets, Log::Logger& log,
                           Jobs::JobSystem* jobs = nullptr, const std::function<bool(double done)>& progress = {});

    /// @brief An empty scene for another thread to fill, so that nothing slow is left for the main thread:
    ///        readFile(), then giveGpu() on the main thread, then prepare().
    /// @param path Virtual path of the `.m2scene`.
    /// @param text Its text, when that isn't what the file holds.
    /// @return The scene, to be shown with showScene() once it's filled.
    [[nodiscard]] LoadedScenePtr beginLoading(std::string_view path, std::optional<std::string> text = {}) const;

    /// @brief Reads a scene's file and finds the models it needs.
    /// @param loaded From beginLoading().
    /// @param jobs   The calling thread's own jobs.
    /// @return Nothing, or why the file can't be read.
    /// @note May run on any thread while the world is used on its own, as long as nothing else touches `loaded`.
    [[nodiscard]] static Result<void> readFile(LoadedScene& loaded, Jobs::JobSystem& jobs);

    /// @brief Gives a scene a GPU scene of its own to be prepared in. Without one, only the models are read.
    /// @param loaded The scene; nothing else may be using it.
    /// @param gpu    An empty GPU scene that isn't drawn; may be null.
    static void giveGpu(LoadedScene& loaded, std::unique_ptr<Renderer::GpuScene> gpu);

    /// @brief The GPU scene from giveGpu().
    /// @param loaded The scene; nothing else may be using it.
    /// @return It, or null.
    [[nodiscard]] static Renderer::GpuScene* gpuOf(const LoadedScene& loaded);

    /// @brief Reads a scene's models and puts all it draws into its GPU scene: meshes, materials, and the textures and
    ///        fonts its entities name.
    /// @param loaded   The scene, after readFile() and giveGpu().
    /// @param jobs     The calling thread's own jobs.
    /// @param progress Told how much is done, 0 to 1, from the jobs' threads too; returning false stops it.
    /// @note May run on any thread while the world is used on its own, as long as nothing else touches `loaded`.
    static void prepare(LoadedScene& loaded, Jobs::JobSystem& jobs, const std::function<bool(double done)>& progress);

    /// @brief Draws a GPU scene from now on, in place of the one drawn so far (GameRenderer::showScene()).
    using ShowGpu = std::function<Renderer::GpuScene&(std::unique_ptr<Renderer::GpuScene> scene)>;

    /// @brief Replaces the scene with a loaded one, and uploads its models unless prepare() did.
    /// @param loaded   The scene, after readModels() or prepare().
    /// @param freshGpu Empties the GPU scene; unset without a GPU.
    /// @param showGpu  Draws the scene's own GPU scene. Needed for one with giveGpu().
    /// @return What reading the file reported.
    /// @pre No game session plays the current scene.
    Assets::SceneReadReport showScene(LoadedScenePtr loaded, const FreshGpu& freshGpu = {},
                                      const ShowGpu& showGpu = {});

    /// @brief Writes the scene to a `.m2scene` file.
    /// @param path Virtual path (a writable mount).
    /// @return Nothing, or the error.
    Result<void> saveScene(std::string_view path) const;

    /// @brief Writes the scene to a `.m2prefab` file: the scene of a prefab opened on its own. The library forgets
    ///        what it had read, so copies made from now on are of the saved prefab.
    /// @param path Virtual path (a writable mount).
    /// @return Nothing, or the error; InvalidArgument unless everything is under one root entity.
    Result<void> savePrefab(std::string_view path) const;

    /// @brief Assets::writePrefab() with this world's components and library: entities as a prefab file's text.
    /// @param records The entities, with IDs of their own.
    /// @return The text, or the error.
    [[nodiscard]] Result<std::string> writePrefab(const std::vector<Scene::EntityRecord>& records) const;

    /// @brief Assets::applyToPrefab() for a copy in the scene: its prefab's text with the copy's changes in it.
    /// @param root The copy's root.
    /// @return The text and the entities the prefab gets, or the error; nothing is written.
    [[nodiscard]] Result<Assets::AppliedPrefab> applyToPrefab(entt::entity root) const;

    /// @brief Makes a copy of a prefab in the scene, its world transforms in place, loading its models first if
    ///        preparePrefab() hasn't.
    /// @param prefab   The `.m2prefab` asset.
    /// @param position Its root's position, in its parent's space; unset: (0, 0, 0).
    /// @param rotation Its root's rotation; unset: the prefab's own.
    /// @param parent   What it goes under (with a LocalTransform); null: nothing.
    /// @return The entities made, the root first; or the library's error, or ErrorCode::NotFound for a parent that's
    ///         gone.
    Result<std::vector<entt::entity>> spawnPrefab(AssetId prefab, const std::optional<Math::Vec3>& position = {},
                                                  const std::optional<Math::Quat>& rotation = {},
                                                  entt::entity parent = entt::null);

    /// @brief Loads the models a prefab's copies draw, collide with and animate by, so the first one appears without a
    ///        hitch. They're uploaded by the next update() with a GPU scene. Only the first call per scene does work.
    /// @param prefab The `.m2prefab` asset.
    /// @return Nothing, or why the prefab can't be read; models that can't be loaded are logged.
    Result<void> preparePrefab(AssetId prefab);

    /// @brief Brings a glTF model into the scene: a root entity named after the file, the model's nodes under it, its
    ///        meshes with stable IDs from its `.meta` (made on first import).
    /// @param source Virtual path of the `.gltf`/`.glb` (a writable mount, for its `.meta`).
    /// @param gpu    Where its meshes go (once per model); null without a GPU.
    /// @return The entities made, the root first; or the error (nothing is added then).
    Result<std::vector<entt::entity>> importModel(std::string_view source, Renderer::GpuScene* gpu);

    /// @brief Destroys entities (an undone import), children before parents.
    /// @param entities The entities; ones already gone are skipped.
    void destroyEntities(std::span<const entt::entity> entities);

    /// @brief Tells who looks at the scene, for the next update(): characters small in every view or in none are then
    ///        animated less often (AnimationAudience). Until this is called all are animated every frame.
    /// @param viewers The views that will be drawn; empty: everyone is animated every frame.
    void setViewers(std::optional<std::vector<Viewer>> viewers)
    {
        m_viewers = std::move(viewers);
    }

    /// @brief Tells how large the picture the game is seen in is, for scripts asking where something is on screen.
    /// @param width  Its width in pixels; a picture without a size changes nothing.
    /// @param height Its height in pixels.
    void setViewSize(std::uint32_t width, std::uint32_t height)
    {
        if (width > 0 && height > 0)
        {
            m_viewAspect = static_cast<float>(width) / static_cast<float>(height);
        }
    }

    /// @brief The shape of the picture the game is seen in.
    /// @return Width divided by height; 16:9 until setViewSize().
    [[nodiscard]] float viewAspect() const
    {
        return m_viewAspect;
    }

    /// @brief How the characters were animated in the last update().
    /// @return The counts; zeros without setViewers().
    [[nodiscard]] const AnimationStats& animationStats() const
    {
        return m_audience.stats();
    }

    /// @brief Updates world transforms, and the GPU scene's instances from them, and gathers the sprites (sprites()).
    /// @param gpu      The GPU scene; null to update the transforms only.
    /// @param selected The selection: their instances, and their children's, are marked InstanceDesc::selected (the
    ///                 outline); IDs not in the scene are ignored.
    void update(Renderer::GpuScene* gpu, std::span<const EntityId> selected = {});

    /// @brief The scene's game UI laid out for a screen (the game viewport), as quads for UiPass, after update(): fonts
    ///        and textures loaded into its GPU scene the first time. The selected elements get an orange frame on top.
    /// @param width    The screen's width in pixels.
    /// @param height   Its height in pixels.
    /// @param selected The selection; elements among them are framed.
    /// @return The quads, in drawing order; empty before an update() with a GPU scene.
    [[nodiscard]] std::vector<GameUi::UiQuad> buildUi(std::uint32_t width, std::uint32_t height,
                                                      std::span<const EntityId> selected = {});

    /// @brief The canvases in the world, laid out on their own pages, for GameRenderer::setWorldUi(), after update().
    ///        Call once a frame, whatever viewports are drawn; the pointer works on what the last call laid out.
    /// @param selected The selection; elements among them, and selected panels, are framed.
    /// @return The panels with their quads; without quads before an update() with a GPU scene.
    [[nodiscard]] std::vector<GameUi::UiPanelPicture> buildWorldUi(std::span<const EntityId> selected = {});

    /// @brief The UI laid out flat on a page, for editing it (the editor's UI view): a canvas in the world alone, or
    ///        every canvas over the screen, its followers where their UiRect puts them.
    /// @param canvas        The canvas in the world; null: those over the screen.
    /// @param width         The page's width in pixels (a panel's: panelPage()).
    /// @param height        Its height.
    /// @param selected      The selection; elements among them are framed.
    /// @param[out] elements What was laid out.
    /// @return The quads, in drawing order.
    [[nodiscard]] std::vector<GameUi::UiQuad> buildUiPage(entt::entity canvas, float width, float height,
                                                          std::span<const EntityId> selected,
                                                          std::vector<GameUi::UiElement>& elements);

    /// @brief A sphere around the meshes of entities and of everything under them, which keeps its size and place as
    ///        they turn (UiFollow::fit). One pass over the scene for all of them.
    /// @param targets The entities.
    /// @return By entity; those with nothing drawn are left out.
    [[nodiscard]] std::unordered_map<entt::entity, Math::Sphere>
    turningBounds(std::span<const entt::entity> targets) const;

    /// @brief The game UI's default font on this GPU, for text the app itself draws with UiPass (the performance
    ///        overlay).
    /// @return The font, for this frame; empty before an update() with a GPU scene, or without a font.
    [[nodiscard]] std::optional<GameUi::UiFont> defaultUiFont();

    /// @brief The UI as the last buildUi() laid it out, in its screen's pixels.
    /// @return The elements; empty before a buildUi().
    [[nodiscard]] std::span<const GameUi::UiElement> uiElements() const
    {
        return m_uiElements;
    }

    /// @brief The entity a GPU instance slot was drawn for by the last update() (a pick names slots).
    /// @param slot The slot.
    /// @return The entity, or entt::null for a slot out of range; it may have been destroyed since (check it).
    [[nodiscard]] entt::entity instanceEntity(std::uint32_t slot) const;

    /// @brief Whether the last update() marked any instance selected.
    /// @return True if one is.
    [[nodiscard]] bool anySelectedInstance() const
    {
        return m_anySelected;
    }

    /// @brief The entities (entt::entity's values) of the sprites and Tilemaps the last update() found selected, or
    ///        under a selected entity: what the selection outline goes around.
    /// @return Each once, in no particular order.
    [[nodiscard]] const std::vector<std::uint32_t>& selectedSprites() const
    {
        return m_selectedSprites;
    }

    /// @brief The scene's sprites and tilemaps as of the last update() with a GPU scene, in no particular order: what
    /// the
    ///        viewports draw (each culls and sorts them for its camera). Animations play on the editor's clock, in and
    ///        out of Play.
    /// @return The sprites.
    [[nodiscard]] const Renderer::SpriteList& sprites() const
    {
        return m_sprites;
    }

    /// @brief What lights the scene's `lit` sprites when it's a 2D one, as of the last update() with a GPU scene: its
    ///        lights, the colliders that block them, and its ambient light.
    /// @return The lighting.
    [[nodiscard]] const Renderer::SpriteLighting& spriteLighting() const
    {
        return m_spriteLighting;
    }

    /// @brief A number that changes whenever the scene does (a new or opened scene, an import, an edit command), so
    ///        panels rebuild only when there's something new to show.
    /// @return The revision.
    [[nodiscard]] std::uint64_t revision() const
    {
        return m_revision;
    }

    /// @brief How many scenes it has held: another number means scene() and hierarchy() are others, so whatever points
    ///        into the old ones must go.
    /// @return The count.
    [[nodiscard]] std::uint64_t sceneCount() const
    {
        return m_sceneCount;
    }

    /// @brief A new entity ID from the editor's generator (for copies made from snapshots).
    /// @return The ID.
    [[nodiscard]] EntityId newEntityId()
    {
        return m_deps.ids.next<IdKind::Entity>();
    }

    /// @brief Says the scene changed (edit commands call it).
    void markChanged()
    {
        ++m_revision;
    }

    /// @brief The scene's Environment, if it has one.
    /// @return A copy, or nothing.
    [[nodiscard]] std::optional<Scene::Environment> environment() const;

    /// @brief A sphere around everything in the scene, for framing it (F).
    /// @return The sphere; a 5 m one at the origin for an empty scene.
    [[nodiscard]] Math::Sphere bounds() const
    {
        return m_bounds;
    }

    /// @brief The scene.
    /// @return It.
    [[nodiscard]] Scene::Scene& scene()
    {
        return *m_scene;
    }

    /// @brief Reloads the models whose files changed on disk since they were loaded (the .gltf, its .bin or a
    ///        texture), at most twice a second: re-imported and uploaded again under the same mesh IDs, so every
    ///        entity drawing them shows the new meshes, materials and textures. The model's node tree isn't
    ///        changed (entities keep their edits); a file that can't be read keeps the old model.
    /// @param gpu Where to upload; null re-imports only (tests, no GPU).
    /// @param now Look at once, without waiting for the half second or for a fresh file to settle (tests).
    /// @return How many models were reloaded.
    std::size_t reloadChangedModels(Renderer::GpuScene* gpu, bool now = false);

    /// @brief A sphere around an entity and everything under it, as drawn (its meshes' boxes in world space), for
    ///        framing it (double-click in the Hierarchy, F).
    /// @param entity The entity.
    /// @return The sphere; a 1 m one at its position when nothing under it is drawn; nothing for an entity that's gone
    ///         or has no transform.
    [[nodiscard]] std::optional<Math::Sphere> boundsOf(entt::entity entity) const;

    /// @brief The scene, read-only.
    /// @return It.
    [[nodiscard]] const Scene::Scene& scene() const
    {
        return *m_scene;
    }

    /// @brief A mesh's name for people: "<model file>: <mesh>" for imported models, as the Inspector shows it.
    /// @param mesh The mesh's AssetId.
    /// @return The name, or empty for a mesh this scene hasn't loaded.
    [[nodiscard]] std::string meshName(AssetId mesh) const;

    /// @brief Every mesh the scene has loaded, with its name, sorted by name (the Inspector's mesh drop-down).
    /// @return The meshes.
    [[nodiscard]] std::vector<std::pair<AssetId, std::string>> meshNames() const;

    /// @brief Every animation in the project's models, for the Inspector's drop-down and agents.
    /// @return Their IDs and names ("Fox: Walk"), sorted by name. A model's animations are known once it has been
    ///         added to a scene or scanned with a `.meta` that lists them.
    [[nodiscard]] std::vector<std::pair<AssetId, std::string>> animationNames() const;

    /// @brief A material slot of a mesh: the model's material it was made with (Unreal's material slots). Plain data.
    struct MaterialSlot
    {
        std::uint32_t slot = 0; ///< The index MeshRenderer::materials overrides (GpuSubmesh::slot).
        std::string name; ///< The model's material name, "Material <slot>" when it has none, or "Default material".
    };

    /// @brief A mesh's material slots, sorted by slot (the Inspector's material overrides).
    /// @param mesh The mesh's AssetId.
    /// @return Them; empty for a mesh this scene hasn't loaded.
    [[nodiscard]] std::vector<MaterialSlot> materialSlots(AssetId mesh) const;

    /// @brief Its transform hierarchy.
    /// @return It.
    [[nodiscard]] Scene::TransformHierarchy& hierarchy()
    {
        return *m_hierarchy;
    }

    /// @brief The job system it was made with (the transform update runs on it; so does Play's physics).
    /// @return It.
    [[nodiscard]] Jobs::JobSystem& jobs()
    {
        return m_deps.jobs;
    }

    /// @brief The component registry it was made with (Play's scripts get and set components by name).
    /// @return It.
    [[nodiscard]] const Scene::ComponentRegistry& components() const
    {
        return m_deps.components;
    }

    /// @brief The asset manager it was made with (Play reads height maps through it).
    /// @return It.
    [[nodiscard]] Assets::AssetManager& assets()
    {
        return m_deps.assets;
    }

    /// @brief The asset manager, read-only (the Inspector lists assets by kind).
    /// @return It.
    [[nodiscard]] const Assets::AssetManager& assets() const
    {
        return m_deps.assets;
    }

    /// @brief The material assets on the GPU (MeshRenderer::materials overrides): made by update() for the GPU scene it
    ///        gets, emptied with the scene. Material and texture editors tell it what changed.
    /// @return The library, or null before the first update() with a GPU scene (or without a GPU).
    [[nodiscard]] Renderer::MaterialLibrary* materials()
    {
        return m_materialLibrary.get();
    }

    /// @brief The triangles of the scene's meshes, for mesh Colliders (kept whenever a model loads or reloads).
    /// @return Them.
    [[nodiscard]] const Physics::CollisionMeshes& collisionMeshes() const
    {
        return m_collisionMeshes;
    }

    /// @brief The prefabs this world's scenes have copies of, read once and kept. After a `.m2prefab` file changed:
    ///        snapshot(), clear() the library, restore(), and the scene's copies follow.
    /// @return The library.
    [[nodiscard]] Assets::PrefabLibrary& prefabs() const
    {
        return *m_prefabs;
    }

    /// @brief The scene as `.m2scene` text: Play's snapshot.
    /// @return The text, or the writer's error.
    [[nodiscard]] Result<std::string> snapshot() const;

    /// @brief Replaces the scene with a snapshot's (Stop). Unlike openScene(), the loaded meshes stay: the snapshot is
    ///        this scene from before Play, so it uses the same models.
    /// @param text From snapshot().
    /// @return Nothing, or the reader's error (the current scene is kept then).
    [[nodiscard]] Result<void> restore(std::string_view text);

    /// @brief Whether the scene is being simulated (Play): the scene file commands are off meanwhile, since saving
    ///        would save the simulation's state.
    /// @return True between Play and Stop.
    [[nodiscard]] bool playing() const
    {
        return m_playing;
    }

    /// @brief Marks the scene as being simulated or not; PlayMode sets it.
    /// @param playing True from Play to Stop.
    void setPlaying(bool playing)
    {
        m_playing = playing;
        m_cameraShake.clear();
        m_uiInteraction.reset(); // hover, press and focus belong to one run
        m_uiHeld.reset();
        m_uiSeconds = 0.0F;
        m_uiEvents.clear();
    }

    /// @brief One frame of the game UI's input while playing, on the UI as the last buildUi() laid it out: hover,
    ///        clicks, drags and focus (GameUi::UiInteraction). What the widgets did waits for takeUiEvents().
    /// @param pointer    The pointer in the game viewport's pixels.
    /// @param navigation Keys and gamepad.
    /// @param deltaSeconds The frame's length, in seconds (a click's pressed flash and the caret's blink run on it).
    ///
    /// The pointer also works on canvases in the world, through the game's camera: a widget on the screen comes first,
    /// then the nearest panel. While the button is held, the panel it was pressed on keeps the pointer.
    void interactUi(const GameUi::UiPointerInput& pointer, const GameUi::UiNavigationInput& navigation,
                    float deltaSeconds = 0.0F);

    /// @brief Activates a widget as a submit would (an agent's `ui.press`): a button clicks, a toggle flips.
    /// @param widget The widget.
    /// @return False when it isn't an interactable button or toggle.
    bool pressUi(entt::entity widget)
    {
        return m_uiInteraction.press(*m_scene, widget, m_uiEvents);
    }

    /// @brief What the game UI's widgets did since the last call, for the scripts (PlayMode).
    /// @return The events, in order; the list is emptied.
    [[nodiscard]] std::vector<GameUi::UiEvent> takeUiEvents()
    {
        return std::exchange(m_uiEvents, {});
    }

    /// @brief Where the game UI's pointer and focus are (tints, `ui.state`).
    /// @return The states; all empty when not playing.
    [[nodiscard]] const GameUi::UiStates& uiStates() const
    {
        return m_uiInteraction.states();
    }

    /// @brief Lets time pass for the scene's particles, trails and beams; they advance at the next update(), once
    ///        everything is where this frame puts it. Not calling it holds them still.
    /// @param seconds Since the last call.
    void advanceEffects(float seconds)
    {
        m_effectSeconds += seconds;
    }

    /// @brief What shakes the game's camera: scripts add to it, the session lets its time pass.
    /// @return It; empty while editing, since playing starts and ends without shakes.
    [[nodiscard]] Scene::CameraShake& cameraShake()
    {
        return m_cameraShake;
    }

    /// @brief What the game is seen through: the scene's main camera (Scene::findMainCamera()), shaken by
    ///        cameraShake(). Only for drawing: the camera entity itself stays where it is.
    /// @return It; std::nullopt when the scene has no camera.
    [[nodiscard]] std::optional<ViewportCamera> gameCamera();

    /// @brief The scene's stars as of the last update().
    /// @return Them; none in a 2D scene.
    [[nodiscard]] std::span<const Renderer::StarDesc> stars() const
    {
        return m_stars;
    }

    /// @brief The scene's particles, trails and beams as of the last update(): what the viewports draw and scripts
    ///        start and stop.
    /// @return Them.
    [[nodiscard]] Effects::EffectScene& effects()
    {
        return m_effects;
    }

    /// @brief The compute shaders of the project that the scene's entities run, as of the last update(): what the
    ///        renderer runs (GameRenderer::setCompute()) and scripts talk to.
    /// @return Them.
    [[nodiscard]] Effects::ComputeScene& compute()
    {
        return m_compute;
    }

    /// @brief The scene's nebulas and their lightning as of the last update().
    /// @return Them.
    [[nodiscard]] Effects::NebulaScene& nebulas()
    {
        return m_nebulas;
    }

    /// @brief Advances the scene's Animators and poses their entities. Only for a running game: while editing, meshes
    ///        bend with their joints but nothing plays.
    /// @param seconds Since the last call.
    void updateAnimations(float seconds)
    {
        m_animations->update(seconds);
        m_animationSeconds = seconds;
    }

    /// @brief What plays the scene's animations: for scripts, their events and the editor's preview.
    /// @return It; another one after the scene was replaced.
    [[nodiscard]] Animation::AnimationSystem& animations()
    {
        return *m_animations;
    }

    /// @brief Takes an animation's events from its model's `.meta` again, after they were changed.
    /// @param animation The animation.
    void refreshAnimationEvents(AssetId animation);

    /// @brief The animations and skins of the models loaded so far.
    /// @return The library.
    [[nodiscard]] const Animation::AnimationLibrary& animationLibrary() const
    {
        return m_animationLibrary;
    }

private:
    /// @brief A UI texture on the GPU, loaded the first time; nothing when it can't be (logged once).
    [[nodiscard]] std::optional<GameUi::UiTexture> uiTexture(AssetId texture);

    /// @brief The quads of laid-out elements, and frames around the selected ones.
    [[nodiscard]] std::vector<GameUi::UiQuad> uiQuads(std::span<const GameUi::UiElement> elements, float width,
                                                      float height, std::span<const EntityId> selected);

    /// @brief Where the followers on the screen go this frame.
    [[nodiscard]] GameUi::UiPlacements placeFollowers(float width, float height);

    /// @brief Where the light with shadows comes from for the first camera drawn, stars included.
    /// @param environment The scene's.
    /// @return Towards it.
    [[nodiscard]] Math::Vec3 mainLightDirection(const Scene::Environment& environment) const;

    /// @brief Advances the effects by the time that passed.
    /// @param selected While editing: the selection, whose explosions show again and again.
    void updateEffects(std::span<const EntityId> selected);

    /// @brief Finds a compute program for m_compute; one that can't be loaded is tried again every second, so it
    ///        starts once it compiles.
    [[nodiscard]] Effects::ComputeSource computeSource(AssetId program);

    /// @brief Takes the meshes of entities whose compute program draws out of m_instances and into m_swarms.
    void gatherSwarms();

    /// @brief The fonts, made the first time.
    /// @pre There's a GPU scene to put them in.
    [[nodiscard]] Renderer::FontLibrary& fonts();

    /// @brief A scene with the registry's components and a hierarchy, ready to fill.
    struct Fresh
    {
        std::unique_ptr<Scene::Scene> scene;
        std::unique_ptr<Scene::TransformHierarchy> hierarchy;
        std::unique_ptr<Animation::AnimationSystem> animations;
    };

    [[nodiscard]] Fresh makeScene() const;

    /// @brief Loads the models of the meshes the scene's MeshRenderers name and that aren't loaded yet: those named
    ///        since the scene was opened, by the Inspector, an agent, a script or an undo. Each mesh is tried once, so
    ///        a missing one is reported once and costs nothing after.
    /// @param gpu Where to upload them, or null for none (their collision shapes are still kept).
    void loadMissingModels(Renderer::GpuScene* gpu);

    /// @brief Uploads models read by importSceneModels() and notes what the world keeps of each: its meshes' names,
    ///        collision shapes and material slots, and its folder to watch.
    /// @param models The models.
    /// @param gpu    Where to upload them, or null for none.
    /// @param what   What they're for, for messages.
    void takeModels(const Renderer::SceneModels& models, Renderer::GpuScene* gpu, std::string_view what,
                    bool keepCollision = true);

    /// @brief Makes `fresh` the current scene; its meshes start empty.
    void adopt(Fresh fresh);

    /// @brief Keeps a model's animations and rig, with the animations' events.
    void takeAnimations(const Assets::ImportedModel& model, std::span<const AssetId> meshIds,
                        std::span<const AssetId> animationIds);

    /// @brief The animations a scene's Animators and AnimationBlends name.
    [[nodiscard]] static std::vector<AssetId> usedAnimations(Scene::Scene& scene);

    /// @brief usedAnimations() without those a loaded model has.
    [[nodiscard]] std::vector<AssetId> missingAnimations(Scene::Scene& scene) const;

    /// @brief The shared end of loadScene(), loadSceneText() and readFile(): warnings logged, the models found.
    static void finishLoading(LoadedScene& loaded, Assets::SceneReadReport report);

    /// @brief Whether a scene's MeshRenderers name meshes that aren't loaded and weren't tried; they count as tried
    ///        from now on.
    [[nodiscard]] bool takeMissingMeshes(Scene::Scene& scene);

    /// @brief Uploads imported models' meshes, logging what couldn't be.
    void uploadModels(const Renderer::SceneModels& models, Renderer::GpuScene& gpu, std::string_view what);

    /// @brief Starts watching a model's folder for reloadChangedModels(); once per model.
    /// @param source  The model's virtual path (a folder mount, so it has a native path).
    /// @param meshIds Its stable mesh IDs.
    void watchModel(std::string_view source, std::span<const AssetId> meshIds);

    /// @brief Keeps a model's meshes' triangles for mesh Colliders (collisionMeshes()).
    /// @param model   The imported model.
    /// @param meshIds Its stable mesh IDs, one per mesh.
    void keepCollisionMeshes(const Assets::ImportedModel& model, std::span<const AssetId> meshIds);

    /// @brief Remembers the names of a model's meshes (meshName()).
    /// @param source  The model's virtual path; its file name prefixes the names.
    /// @param model   The imported model (its meshes' names).
    /// @param meshIds Its stable mesh IDs, one per mesh.
    void nameMeshes(std::string_view source, const Assets::ImportedModel& model, std::span<const AssetId> meshIds);

    GameWorldDeps m_deps;
    std::unique_ptr<Assets::PrefabLibrary> m_prefabs; ///< Behind a pointer: saving, which is const, reads prefabs too.
    std::unique_ptr<Scene::Scene> m_scene;            ///< Behind a pointer: Scene can't move.
    std::unique_ptr<Scene::TransformHierarchy> m_hierarchy;   ///< Likewise; destroyed before the scene.
    Animation::AnimationLibrary m_animationLibrary;           ///< animationLibrary().
    std::unique_ptr<Animation::AnimationSystem> m_animations; ///< The scene's; destroyed before it.
    AnimationAudience m_audience;                             ///< Sets the animators' rates.
    std::optional<std::vector<Viewer>> m_viewers;             ///< setViewers().
    Effects::EffectScene m_effects;                           ///< effects().
    Effects::NebulaScene m_nebulas;                           ///< nebulas().
    Effects::ComputeScene m_compute;                          ///< compute().
    /// @brief A compute program as it was last asked for. Plain data.
    struct ComputeEntry
    {
        Assets::AssetHandle<Assets::ShaderAsset> shader{}; ///< It; empty when it couldn't be loaded.
        std::chrono::steady_clock::time_point tried{};     ///< When that was.
        bool loaded = false;                               ///< Whether `shader` holds it.
    };
    std::unordered_map<AssetId, ComputeEntry> m_computePrograms; ///< computeSource().
    std::vector<Renderer::SwarmDesc> m_swarms;                   ///< What compute programs draw, reused each update.
    std::vector<entt::entity> m_swarmEntities;                   ///< The entity of each of m_swarms.
    float m_effectSeconds = 0.0F;                                ///< advanceEffects() since the last update().
    Scene::CameraShake m_cameraShake;                            ///< cameraShake().
    float m_viewAspect = 16.0F / 9.0F;                           ///< viewAspect().
    float m_animationSeconds = 0.0F;                             ///< Of the last updateAnimations().
    std::unique_ptr<MeshPoser> m_poser;                          ///< Bends meshes in m_materialGpu.
    Renderer::RenderMeshes m_meshes;                             ///< Mesh AssetId → GPU mesh and material.
    std::unordered_map<AssetId, std::string> m_meshNames;        ///< meshName().
    std::unordered_map<AssetId, std::vector<MaterialSlot>> m_materialSlots; ///< materialSlots().
    Physics::CollisionMeshes m_collisionMeshes;                             ///< collisionMeshes().
    std::unique_ptr<Renderer::MaterialLibrary>
        m_materialLibrary;                                  ///< materials(); made for the GPU scene update() gets.
    Renderer::GpuScene* m_materialGpu = nullptr;            ///< The GPU scene m_materialLibrary fills.
    std::unique_ptr<Renderer::FontLibrary> m_fonts;         ///< The UI's fonts in m_materialGpu; made with the library.
    std::shared_ptr<const Assets::FontAsset> m_defaultFont; ///< m_deps.uiFont cooked, once for every scene.
    std::vector<GameUi::UiElement> m_uiElements;            ///< The last UI layout, reused.
    /// @brief A canvas in the world as buildWorldUi() laid it out. Plain data.
    struct WorldCanvas
    {
        GameUi::UiPanel panel{};                   ///< The panel.
        std::vector<GameUi::UiElement> elements{}; ///< Its elements, in page units.
        float left = 0.0F;                         ///< Where its page is beside the screen, for interactUi().
    };
    std::vector<WorldCanvas> m_worldCanvases;  ///< Of the last buildWorldUi().
    std::vector<GameUi::UiElement> m_uiSpaces; ///< interactUi(): the screen's elements and the panels' beside them.
    Math::Vec2 m_uiScreen{};                   ///< The size of the last buildUi().
    std::optional<entt::entity> m_uiHeld;      ///< The panel or bulging canvas the button went down on, null for
                                               ///< the rest of the screen.
    Math::Vec2 m_uiHeldAt{};                   ///< Where the pointer last was on it, as interactUi() places it.
    float m_uiSeconds = 0.0F;                  ///< How long interactUi() has run: what UiEffects move by.
    bool m_playing = false;                    ///< playing().
    GameUi::UiInteraction m_uiInteraction;     ///< The game UI's hover, press and focus while playing.
    std::vector<GameUi::UiEvent> m_uiEvents;   ///< What its widgets did, until takeUiEvents().
    /// @brief A loaded model reloadChangedModels() watches. Plain data.
    struct WatchedModel
    {
        std::string source;                     ///< Its virtual path.
        std::filesystem::path folder;           ///< Its folder on disk.
        std::vector<AssetId> meshIds;           ///< Its stable mesh IDs.
        std::filesystem::file_time_type newest; ///< The newest file time in the folder when last loaded.
    };
    std::vector<WatchedModel> m_models;                        ///< The scene's models.
    std::chrono::steady_clock::time_point m_lastReloadCheck{}; ///< reloadChangedModels()'s last look.
    std::vector<Renderer::StarDesc> m_stars;                   ///< stars().
    std::vector<Renderer::LightDesc> m_lights;                 ///< Reused each update.
    Renderer::SpriteLighting m_spriteLighting;                 ///< spriteLighting().
    LightOccluders2D m_lightOccluders;                         ///< Fills m_spriteLighting's occluders.
    std::vector<Renderer::InstanceDesc> m_instances;           ///< Reused each update.
    std::vector<entt::entity> m_instanceEntities;              ///< The entity of each of m_instances (its slot).
    bool m_anySelected = false;                                ///< anySelectedInstance().
    std::vector<std::uint32_t> m_selectedSprites;              ///< selectedSprites().
    Renderer::SpriteList m_sprites;                            ///< sprites().
    Renderer::SpriteGatherer m_spriteGatherer;                 ///< Fills m_sprites, tilemaps built only when changed.
    std::unordered_set<AssetId> m_triedMeshes;     ///< Meshes and animations loadMissingModels() needn't look at again.
    std::unordered_set<AssetId> m_preparedPrefabs; ///< preparePrefab() has seen them in this scene.
    bool m_checkMissing = true; ///< Whether meshes that aren't there may need the ERROR sign: the scene or its models
                                ///< changed.
    std::vector<Renderer::SceneModels> m_waitingUploads; ///< From preparePrefab(), until update() has a GPU scene.
    std::unordered_set<AssetId> m_failedSpriteTextures;  ///< Sprite textures that can't be loaded (reported once).
    std::chrono::steady_clock::time_point m_spriteClock = std::chrono::steady_clock::now(); ///< Animations' start.
    Math::Sphere m_bounds{.center = {0.0F, 0.0F, 0.0F}, .radius = 5.0F};
    std::uint64_t m_revision = 0;   ///< revision().
    std::uint64_t m_sceneCount = 0; ///< sceneCount().
};
} // namespace Meow2::Game
