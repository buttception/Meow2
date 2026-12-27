/// @file
/// @brief Tests for scene files (SceneFile.h): round trips, order and merging, unknown components, versions and
///        migrations, aliases, and bad input.

#include <Meow2/Assets/SceneFile.h>
#include <Meow2/Core/Id/UuidGenerator.h>
#include <Meow2/Core/Jobs/JobSystem.h>
#include <Meow2/Core/Log/LogSystem.h>
#include <Meow2/Scene/Camera.h>
#include <Meow2/Scene/ComponentRegistry.h>
#include <Meow2/Scene/Environment.h>
#include <Meow2/Scene/Light.h>

#include <gtest/gtest.h>

#include <format>
#include <memory>
#include <memory_resource>
#include <sstream>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace Meow2::Assets
{
namespace
{
/// @brief A test component at version 2; version 1 stored a whole number under `hp`.
struct Health
{
    float value = 100.0F; ///< Hit points.
};

/// @brief The engine's components plus Health (alias HitPoints, a migration from version 1).
Scene::ComponentRegistry makeRegistry()
{
    Scene::ComponentRegistry registry;
    Scene::registerSceneComponents(registry);
    Scene::ComponentDesc health = Scene::component<Health>(
        "Health", 2, {Scene::field<Health>("value", [](Health& c) -> auto& { return c.value; })});
    health.aliases = {"HitPoints"};
    health.migrations.push_back({.from = 1,
                                 .up =
                                     [](Scene::FieldTable& table)
                                 {
                                     const auto node = table.extract("hp");
                                     table.emplace("value", static_cast<double>(std::get<std::int64_t>(node.mapped())));
                                 },
                                 .down =
                                     [](Scene::FieldTable& table)
                                 {
                                     const auto node = table.extract("value");
                                     table.emplace("hp", static_cast<std::int64_t>(std::get<double>(node.mapped())));
                                 }});
    registry.add(std::move(health));
    return registry;
}

/// @brief A scene with its hierarchy, ready for the registry's components.
struct World
{
    World(UuidGenerator& ids, Jobs::JobSystem& jobs, const Scene::ComponentRegistry& registry)
        : scene(std::make_unique<Scene::Scene>(ids, *std::pmr::new_delete_resource(), jobs.threadCount()))
        , hierarchy(std::make_unique<Scene::TransformHierarchy>(*scene, jobs))
    {
        registry.registerAll(*scene);
    }

    std::unique_ptr<Scene::Scene> scene;                  ///< Behind a pointer: Scene can't move.
    std::unique_ptr<Scene::TransformHierarchy> hierarchy; ///< Likewise.
};

/// @brief The lines of a text.
std::vector<std::string> lines(const std::string& text)
{
    std::vector<std::string> out;
    std::istringstream stream{text};
    for (std::string line; std::getline(stream, line);)
    {
        out.push_back(line);
    }
    return out;
}

class SceneFileTest : public ::testing::Test
{
protected:
    /// @brief A camera at the root, a child with Health under it, an environment and a transient helper.
    void buildScene(World& world)
    {
        Scene::Scene& scene = *world.scene;
        m_root = scene.create("Camera rig");
        world.hierarchy->add(
            m_root, Math::Transform{.position = {0.0F, 2.0F, -8.0F}, .rotation = {}, .scale = {1.0F, 1.0F, 1.0F}});
        scene.registry().emplace<Scene::Camera>(m_root, Scene::Camera{.lens = {}, .main = true});
        m_child = scene.create("Target \"A\"");
        world.hierarchy->add(
            m_child, Math::Transform{.position = {1.5F, 0.0F, 0.25F}, .rotation = {}, .scale = {2.0F, 1.0F, 1.0F}},
            m_root);
        scene.registry().emplace<Health>(m_child, Health{.value = 42.5F});
        Scene::Environment sun; // a scene setting, not an entity
        sun.sunElevation = 20.0F;
        sun.exposure = 1.5F;
        Scene::setEnvironment(scene, sun);
        const entt::entity helper = scene.createTransient("Helper");
        world.hierarchy->add(helper);
    }

    /// @brief Reads `text` into a new world, expecting success.
    std::unique_ptr<World> load(const std::string& text, SceneReadReport* report = nullptr)
    {
        auto world = std::make_unique<World>(m_ids, m_jobs, m_registry);
        Result<SceneReadReport> read = readScene(text, *world->scene, *world->hierarchy, m_registry, "test.m2scene");
        EXPECT_TRUE(read) << read.error().message;
        if (read && report != nullptr)
        {
            *report = *read;
        }
        return world;
    }

    /// @brief writeScene(), expecting success.
    std::string write(const World& world, const SceneWriteOptions& options = {})
    {
        Result<std::string> text = writeScene(*world.scene, m_registry, options);
        EXPECT_TRUE(text) << text.error().message;
        return text ? *text : std::string{};
    }

    /// @brief A file of one entity with one component table, the given versions and fields.
    std::string oneEntity(std::string_view component, std::string_view version, std::string_view fields)
    {
        return std::format("format = \"meow2.scene\"\nversion = 1\n\n[components]\n{} = {}\n\n[[entity]]\nid = \"{}\"\n"
                           "name = \"One\"\n\n[entity.{}]\n{}\n",
                           component, version, m_ids.next<IdKind::Entity>().uuid().toString(), component, fields);
    }

    Log::LogSystem m_logSystem{{.appName = "Test", .directory = {}, .console = false}};
    Log::Logger m_log{m_logSystem.createLogger("Engine")};
    Jobs::JobSystem m_jobs{{.threadCount = 2}, m_log};
    UuidGenerator m_ids;
    Scene::ComponentRegistry m_registry = makeRegistry();
    entt::entity m_root = entt::null;
    entt::entity m_child = entt::null;
};
} // namespace

TEST_F(SceneFileTest, RoundTripIsIdentical)
{
    World original{m_ids, m_jobs, m_registry};
    buildScene(original);
    const std::string text = write(original);

    SceneReadReport report;
    const std::unique_ptr<World> loaded = load(text, &report);
    EXPECT_EQ(report.entities, 2U) << "the transient helper isn't saved";
    EXPECT_TRUE(report.warnings.empty()) << report.warnings.front();
    EXPECT_EQ(write(*loaded), text) << "saving what was loaded gives the same file";

    // The entities keep their IDs, names, components and hierarchy.
    Scene::Scene& scene = *loaded->scene;
    const entt::entity root = *scene.find(original.scene->idOf(m_root));
    const entt::entity child = *scene.find(original.scene->idOf(m_child));
    EXPECT_EQ(scene.registry().get<Scene::NameComponent>(child).name, "Target \"A\"");
    EXPECT_EQ(scene.registry().get<Scene::Parent>(child).entity, root);
    EXPECT_FLOAT_EQ(scene.registry().get<Health>(child).value, 42.5F);
    EXPECT_TRUE(scene.registry().get<Scene::Camera>(root).main);
    loaded->hierarchy->update();
    const Math::Mat4& world = scene.registry().get<Scene::WorldTransform>(child).matrix;
    EXPECT_FLOAT_EQ(world._42, 2.0F) << "the child follows its parent once the hierarchy updates";
    ASSERT_TRUE(Scene::hasEnvironment(scene)) << "the scene's setting";
    EXPECT_FLOAT_EQ(Scene::environment(scene).exposure, 1.5F);
    EXPECT_FALSE(Scene::findEnvironment(scene)) << "not on an entity";
}

// #343 T6: only a file with prefab copies needs the newer layout, so older builds still read the others.
TEST_F(SceneFileTest, ScenesWithoutCopiesStayVersion1)
{
    World original{m_ids, m_jobs, m_registry};
    buildScene(original);
    const std::string text = write(original);
    EXPECT_NE(text.find("\nversion = 1\n"), std::string::npos) << text.substr(0, 200);
    EXPECT_EQ(text.find("prefab"), std::string::npos);
}

TEST_F(SceneFileTest, EntitiesSortedAndOneBlockEach)
{
    World world{m_ids, m_jobs, m_registry};
    buildScene(world);
    const std::string text = write(world);
    std::vector<std::string> ids;
    for (const std::string& line : lines(text))
    {
        if (line.starts_with("id = "))
        {
            ids.push_back(line);
        }
    }
    ASSERT_EQ(ids.size(), 2U);
    EXPECT_TRUE(std::ranges::is_sorted(ids)) << "IDs grow with creation time, so the text sorts the same way";
    EXPECT_NE(text.find("[components]\nCamera = 1\nEnvironment = 11\nHealth = 2\nLocalTransform = 1\nParent = 1\n"),
              std::string::npos)
        << text;
    EXPECT_NE(text.find("[entity.LocalTransform]\nposition = [1.5, 0.0, 0.25]\nrotation = [0.0, 0.0, 0.0, 1.0]\n"
                        "scale = [2.0, 1.0, 1.0]\nmobility = \"auto\"\n"),
              std::string::npos)
        << "fields in declared order, floats short\n"
        << text;
    EXPECT_EQ(text.find("Helper"), std::string::npos);
}

TEST_F(SceneFileTest, EditingOneEntityChangesOnlyItsLines)
{
    World world{m_ids, m_jobs, m_registry};
    buildScene(world);
    const std::vector<std::string> before = lines(write(world));
    world.scene->registry().get<Health>(m_child).value = 7.0F;
    const std::vector<std::string> after = lines(write(world));
    ASSERT_EQ(before.size(), after.size());

    // Where the child's block is: from its id line back to its [[entity]], on to the next [[entity]].
    const std::string childId = std::format("id = \"{}\"", world.scene->idOf(m_child).uuid().toString());
    const auto idLine = std::ranges::find(before, childId);
    ASSERT_NE(idLine, before.end());
    const std::size_t start = static_cast<std::size_t>(idLine - before.begin()) - 1;
    std::size_t end = start + 1;
    while (end < before.size() && before[end] != "[[entity]]")
    {
        ++end;
    }
    std::size_t changed = 0;
    for (std::size_t i = 0; i < before.size(); ++i)
    {
        if (before[i] != after[i])
        {
            ++changed;
            EXPECT_TRUE(i > start && i < end) << "line " << i << " changed outside the edited entity: " << after[i];
        }
    }
    EXPECT_EQ(changed, 1U);
}

TEST_F(SceneFileTest, UnknownComponentsSurvive)
{
    const std::string text =
        oneEntity("Script", "3", "path = \"scripts/door.lua\"\nspeed = 2.5\nwaypoints = [1.0, 2.0]\nenabled = true");
    SceneReadReport report;
    const std::unique_ptr<World> world = load(text, &report);
    EXPECT_EQ(report.unknown, 1U);
    const entt::entity entity = *world->scene->registry().view<Scene::IdComponent>().begin();
    const auto& kept = world->scene->registry().get<Scene::UnknownComponents>(entity).components;
    ASSERT_EQ(kept.size(), 1U);
    EXPECT_EQ(kept[0].name, "Script");
    EXPECT_EQ(kept[0].version, 3U);
    // Written back with its version and every field (sorted by name, the order they were kept in).
    const std::string saved = write(*world);
    EXPECT_NE(saved.find("[components]\nScript = 3\n"), std::string::npos) << saved;
    EXPECT_NE(
        saved.find(
            "[entity.Script]\nenabled = true\npath = \"scripts/door.lua\"\nspeed = 2.5\nwaypoints = [1.0, 2.0]\n"),
        std::string::npos)
        << saved;
    EXPECT_EQ(write(*load(saved)), saved) << "and again, unchanged";
}

TEST_F(SceneFileTest, OldVersionMigratesUp)
{
    SceneReadReport report;
    const std::unique_ptr<World> world = load(oneEntity("Health", "1", "hp = 50"), &report);
    EXPECT_EQ(report.migrated, 1U);
    const entt::entity entity = *world->scene->registry().view<Scene::IdComponent>().begin();
    EXPECT_FLOAT_EQ(world->scene->registry().get<Health>(entity).value, 50.0F);
    EXPECT_NE(write(*world).find("[entity.Health]\nvalue = 50.0\n"), std::string::npos) << "saved as version 2";
}

TEST_F(SceneFileTest, WritesOlderVersion)
{
    World world{m_ids, m_jobs, m_registry};
    buildScene(world);
    const std::string text = write(world, {.componentVersions = {{"Health", 1}}});
    EXPECT_NE(text.find("Health = 1\n"), std::string::npos);
    EXPECT_NE(text.find("[entity.Health]\nhp = 42\n"), std::string::npos) << text;
    // And it loads back through the up migration.
    const std::unique_ptr<World> loaded = load(text);
    EXPECT_FLOAT_EQ(loaded->scene->registry().get<Health>(*loaded->scene->find(world.scene->idOf(m_child))).value,
                    42.0F);
    EXPECT_FALSE(writeScene(*world.scene, m_registry, {.componentVersions = {{"Camera", 0}}}))
        << "no migration below version 1";
}

TEST_F(SceneFileTest, NewerComponentVersionIsKept)
{
    SceneReadReport report;
    const std::string text = oneEntity("Health", "3", "value = 80.0\narmour = 5");
    const std::unique_ptr<World> world = load(text, &report);
    EXPECT_EQ(report.unknown, 1U);
    ASSERT_EQ(report.warnings.size(), 1U);
    EXPECT_NE(report.warnings[0].find("newer"), std::string::npos) << report.warnings[0];
    const entt::entity entity = *world->scene->registry().view<Scene::IdComponent>().begin();
    EXPECT_FALSE(world->scene->registry().all_of<Health>(entity)) << "not read with the wrong layout";
    const std::string saved = write(*world);
    EXPECT_NE(saved.find("Health = 3\n"), std::string::npos);
    EXPECT_NE(saved.find("[entity.Health]\narmour = 5\nvalue = 80.0\n"), std::string::npos) << saved;
}

TEST_F(SceneFileTest, RenamedComponentReadByAlias)
{
    const std::unique_ptr<World> world = load(oneEntity("HitPoints", "2", "value = 12.0"));
    const entt::entity entity = *world->scene->registry().view<Scene::IdComponent>().begin();
    EXPECT_FLOAT_EQ(world->scene->registry().get<Health>(entity).value, 12.0F);
    const std::string saved = write(*world);
    EXPECT_NE(saved.find("[entity.Health]"), std::string::npos);
    EXPECT_EQ(saved.find("HitPoints"), std::string::npos);
}

TEST_F(SceneFileTest, BadInputIsAnError)
{
    World world{m_ids, m_jobs, m_registry};
    const auto read = [&](const std::string& text)
    {
        return readScene(text, *world.scene, *world.hierarchy, m_registry, "bad.m2scene");
    };

    EXPECT_EQ(read("format = \"meow2.scene\"\nversion = 3\n").error().code, ErrorCode::Unsupported);
    EXPECT_EQ(read("format = \"meow2.scene\"\nversion = [").error().code, ErrorCode::ParseError);
    EXPECT_EQ(read("version = 1\n").error().code, ErrorCode::ParseError) << "not a scene";
    EXPECT_EQ(read("format = \"meow2.scene\"\nversion = 1\n[[entity]]\nid = \"nope\"\n").error().code,
              ErrorCode::ParseError);
    const std::string id = m_ids.next<IdKind::Entity>().uuid().toString();
    const std::string twice = std::format(
        "format = \"meow2.scene\"\nversion = 1\n[[entity]]\nid = \"{0}\"\n[[entity]]\nid = \"{1}\"\n[[entity]]\nid = "
        "\"{0}\"\n",
        id, m_ids.next<IdKind::Entity>().uuid().toString());
    EXPECT_EQ(read(twice).error().code, ErrorCode::AlreadyExists);
    EXPECT_EQ(world.scene->entityCount(), 0U) << "a file that can't be read adds nothing";

    // Problems inside entities are skipped with a warning: an unknown parent, a cycle, a value of the wrong shape.
    const std::string a = m_ids.next<IdKind::Entity>().uuid().toString();
    const std::string b = m_ids.next<IdKind::Entity>().uuid().toString();
    const std::string c = m_ids.next<IdKind::Entity>().uuid().toString();
    const std::string transform = "[entity.LocalTransform]\nposition = [0.0, 0.0, 0.0]\n";
    const std::string text = std::format(
        "format = \"meow2.scene\"\nversion = 1\n"
        "[[entity]]\nid = \"{0}\"\n{3}[entity.Parent]\nentity = \"{1}\"\n"
        "[[entity]]\nid = \"{1}\"\n{3}[entity.Parent]\nentity = \"{0}\"\n"
        "[[entity]]\nid = \"{2}\"\n{3}[entity.Parent]\nentity = \"{4}\"\n[entity.Camera]\nnearZ = \"close\"\n",
        a, b, c, transform, m_ids.next<IdKind::Entity>().uuid().toString());
    Result<SceneReadReport> report = read(text);
    ASSERT_TRUE(report) << report.error().message;
    EXPECT_EQ(report->entities, 3U);
    EXPECT_GE(report->warnings.size(), 3U);
    std::size_t parents = 0;
    for (const entt::entity entity : world.scene->registry().view<Scene::Parent>())
    {
        static_cast<void>(entity);
        ++parents;
    }
    EXPECT_LE(parents, 1U) << "the cycle is broken; the unknown parent is dropped";
    world.hierarchy->update(); // and the hierarchy copes with what's left
}
} // namespace Meow2::Assets

namespace Meow2::Assets
{
// Owner request (#229): the Environment is the scene's setting, saved as its own table; an older file's Environment
// entity becomes the setting when read, and goes if it held nothing else.
TEST_F(SceneFileTest, EnvironmentIsASetting)
{
    World original{m_ids, m_jobs, m_registry};
    buildScene(original);
    const std::string text = write(original);
    EXPECT_NE(text.find("[settings.Environment]\nsunElevation = 20.0\n"), std::string::npos) << text;
    EXPECT_LT(text.find("[settings.Environment]"), text.find("[[entity]]")) << "before the entities";

    const std::string id = m_ids.next<IdKind::Entity>().uuid().toString();
    const std::string kept = m_ids.next<IdKind::Entity>().uuid().toString();
    const std::string old = std::format(
        "format = \"meow2.scene\"\nversion = 1\n[components]\nEnvironment = 1\n"
        "[[entity]]\nid = \"{}\"\nname = \"Environment\"\n[entity.Environment]\nsunElevation = 55.0\nexposure = 2.0\n"
        "[[entity]]\nid = \"{}\"\nname = \"Lamp post\"\n[entity.LocalTransform]\nposition = [0.0, 0.0, 0.0]\n",
        id, kept);
    SceneReadReport report;
    const std::unique_ptr<World> loaded = load(old, &report);
    Scene::Scene& scene = *loaded->scene;
    ASSERT_TRUE(Scene::hasEnvironment(scene));
    EXPECT_FLOAT_EQ(Scene::environment(scene).sunElevation, 55.0F);
    EXPECT_FLOAT_EQ(Scene::environment(scene).exposure, 2.0F);
    EXPECT_FALSE(Scene::findEnvironment(scene));
    EXPECT_FALSE(scene.find(EntityId::fromUuid(*Uuid::parse(id)).value())) << "the holder entity is gone";
    EXPECT_TRUE(scene.find(EntityId::fromUuid(*Uuid::parse(kept)).value())) << "the others stay";
    EXPECT_EQ(report.entities, 1U);
}
} // namespace Meow2::Assets

namespace Meow2::Assets
{
// #256: a 2D scene's mode and background round-trip in its Environment setting (version 2); a version-1 file, from
// before 2D scenes, reads as a 3D one.
TEST_F(SceneFileTest, TwoDSceneSetting)
{
    World original{m_ids, m_jobs, m_registry};
    Scene::Environment environment;
    environment.mode = Scene::SceneMode::TwoD;
    environment.background = Math::Color{0.1F, 0.2F, 0.3F, 1.0F};
    Scene::setEnvironment(*original.scene, environment);
    const std::string text = write(original);
    EXPECT_NE(text.find("mode = \"2d\""), std::string::npos) << text;
    EXPECT_NE(text.find("Environment = 11"), std::string::npos) << text;

    const std::unique_ptr<World> loaded = load(text);
    EXPECT_TRUE(Scene::is2D(*loaded->scene));
    EXPECT_FLOAT_EQ(Scene::environment(*loaded->scene).background.b, 0.3F);

    const std::unique_ptr<World> old = load("format = \"meow2.scene\"\nversion = 1\n[components]\nEnvironment = 1\n"
                                            "[settings.Environment]\nsunElevation = 40.0\n");
    ASSERT_TRUE(Scene::hasEnvironment(*old->scene));
    EXPECT_FALSE(Scene::is2D(*old->scene)) << "an older file is a 3D scene";
    EXPECT_FLOAT_EQ(Scene::environment(*old->scene).sunElevation, 40.0F);
}

// #300: a Light's fields round-trip, and automatic exposure is a scene setting that's off in files from before it.
TEST_F(SceneFileTest, LightsAndAutomaticExposure)
{
    World original{m_ids, m_jobs, m_registry};
    const entt::entity lamp = original.scene->create("Lamp");
    original.scene->registry().emplace<Scene::Light>(lamp, Scene::Light{.type = Scene::LightType::Spot,
                                                                        .color = {1.0F, 0.5F, 0.25F, 1.0F},
                                                                        .intensity = 40.0F,
                                                                        .range = 12.5F,
                                                                        .innerAngle = 15.0F,
                                                                        .outerAngle = 35.0F,
                                                                        .enabled = false,
                                                                        .castShadows = true,
                                                                        .size = 0.25F,
                                                                        .limitLayers = true,
                                                                        .firstLayer = -3,
                                                                        .lastLayer = 4,
                                                                        .fogStrength = 0.5F});
    const EntityId id = original.scene->idOf(lamp);
    Scene::Environment environment;
    environment.autoExposure = true;
    environment.autoExposureMax = 4.0F;
    environment.bloom = true;
    environment.bloomThreshold = 1.5F;
    environment.bouncedLight = true;
    environment.bounceIntensity = 0.75F;
    environment.bounceQuality = Scene::BounceQuality::High;
    environment.bounceTracing = Scene::BounceTracing::Software;
    environment.ambient = {0.0F, 0.0F, 0.25F, 1.0F};
    environment.sunSize = 2.0F;
    environment.rayTracedShadows = true;
    environment.ambientOcclusion = true;
    environment.occlusionRadius = 0.5F;
    environment.occlusionStrength = 1.5F;
    environment.screenReflections = true;
    environment.reflectionRoughness = 0.25F;
    environment.fog = true;
    environment.fogColor = {0.5F, 0.25F, 1.0F, 1.0F};
    environment.fogGlow = {0.0F, 0.125F, 0.0F, 1.0F};
    environment.fogDensity = 0.05F;
    environment.fogHeight = -2.0F;
    environment.fogFalloff = 0.3F;
    environment.fogAnisotropy = -0.25F;
    environment.fogSky = 0.5F;
    environment.lightShafts = false;
    environment.fogDistance = 100.0F;
    environment.contrast = 1.2F;
    environment.saturation = 0.5F;
    environment.temperature = 0.3F;
    environment.tint = -0.2F;
    environment.shadowTint = Math::Color{0.8F, 0.9F, 1.1F, 1.0F};
    environment.midtoneTint = Math::Color{1.0F, 0.9F, 1.0F, 1.0F};
    environment.highlightTint = Math::Color{1.2F, 1.0F, 0.8F, 1.0F};
    environment.vignette = 0.4F;
    environment.filmGrain = 0.2F;
    environment.colorFringing = 0.1F;
    environment.depthOfField = true;
    environment.focusDistance = 4.0F;
    environment.focusRange = 1.0F;
    environment.focusBlur = 2.0F;
    environment.motionBlur = true;
    environment.motionBlurAmount = 0.8F;
    Scene::setEnvironment(*original.scene, environment);
    const std::string text = write(original);
    EXPECT_NE(text.find("type = \"spot\""), std::string::npos) << text;

    const std::unique_ptr<World> loaded = load(text);
    const std::optional<entt::entity> found = loaded->scene->find(id);
    ASSERT_TRUE(found);
    const Scene::Light& light = loaded->scene->registry().get<Scene::Light>(*found);
    EXPECT_EQ(light.type, Scene::LightType::Spot);
    EXPECT_FLOAT_EQ(light.color.g, 0.5F);
    EXPECT_FLOAT_EQ(light.intensity, 40.0F);
    EXPECT_FLOAT_EQ(light.range, 12.5F);
    EXPECT_FLOAT_EQ(light.innerAngle, 15.0F);
    EXPECT_FLOAT_EQ(light.outerAngle, 35.0F);
    EXPECT_FALSE(light.enabled);
    EXPECT_TRUE(light.castShadows);
    EXPECT_FLOAT_EQ(light.size, 0.25F);
    EXPECT_TRUE(light.limitLayers);
    EXPECT_EQ(light.firstLayer, -3);
    EXPECT_EQ(light.lastLayer, 4);
    EXPECT_FLOAT_EQ(light.fogStrength, 0.5F);
    EXPECT_FLOAT_EQ(Scene::environment(*loaded->scene).sunSize, 2.0F);
    EXPECT_TRUE(Scene::environment(*loaded->scene).bloom);
    EXPECT_FLOAT_EQ(Scene::environment(*loaded->scene).bloomThreshold, 1.5F);
    EXPECT_TRUE(Scene::environment(*loaded->scene).bouncedLight);
    EXPECT_FLOAT_EQ(Scene::environment(*loaded->scene).bounceIntensity, 0.75F);
    EXPECT_EQ(Scene::environment(*loaded->scene).bounceQuality, Scene::BounceQuality::High);
    EXPECT_NE(text.find("bounceQuality = \"high\""), std::string::npos);
    EXPECT_EQ(Scene::environment(*loaded->scene).bounceTracing, Scene::BounceTracing::Software);
    EXPECT_NE(text.find("bounceTracing = \"software\""), std::string::npos);
    EXPECT_FLOAT_EQ(Scene::environment(*loaded->scene).ambient.b, 0.25F);
    EXPECT_TRUE(Scene::environment(*loaded->scene).rayTracedShadows);
    EXPECT_TRUE(Scene::environment(*loaded->scene).ambientOcclusion);
    EXPECT_FLOAT_EQ(Scene::environment(*loaded->scene).occlusionRadius, 0.5F);
    EXPECT_FLOAT_EQ(Scene::environment(*loaded->scene).occlusionStrength, 1.5F);
    EXPECT_TRUE(Scene::environment(*loaded->scene).screenReflections);
    EXPECT_FLOAT_EQ(Scene::environment(*loaded->scene).reflectionRoughness, 0.25F);
    EXPECT_TRUE(Scene::environment(*loaded->scene).fog);
    EXPECT_FLOAT_EQ(Scene::environment(*loaded->scene).fogColor.g, 0.25F);
    EXPECT_FLOAT_EQ(Scene::environment(*loaded->scene).fogGlow.g, 0.125F);
    EXPECT_FLOAT_EQ(Scene::environment(*loaded->scene).fogDensity, 0.05F);
    EXPECT_FLOAT_EQ(Scene::environment(*loaded->scene).fogHeight, -2.0F);
    EXPECT_FLOAT_EQ(Scene::environment(*loaded->scene).fogFalloff, 0.3F);
    EXPECT_FLOAT_EQ(Scene::environment(*loaded->scene).fogAnisotropy, -0.25F);
    EXPECT_FLOAT_EQ(Scene::environment(*loaded->scene).fogSky, 0.5F);
    EXPECT_FALSE(Scene::environment(*loaded->scene).lightShafts);
    EXPECT_FLOAT_EQ(Scene::environment(*loaded->scene).fogDistance, 100.0F);
    const Scene::Environment look = Scene::environment(*loaded->scene);
    EXPECT_FLOAT_EQ(look.contrast, 1.2F);
    EXPECT_FLOAT_EQ(look.saturation, 0.5F);
    EXPECT_FLOAT_EQ(look.temperature, 0.3F);
    EXPECT_FLOAT_EQ(look.tint, -0.2F);
    EXPECT_FLOAT_EQ(look.shadowTint.b, 1.1F);
    EXPECT_FLOAT_EQ(look.midtoneTint.g, 0.9F);
    EXPECT_FLOAT_EQ(look.highlightTint.r, 1.2F);
    EXPECT_FLOAT_EQ(look.vignette, 0.4F);
    EXPECT_FLOAT_EQ(look.filmGrain, 0.2F);
    EXPECT_FLOAT_EQ(look.colorFringing, 0.1F);
    EXPECT_TRUE(look.depthOfField);
    EXPECT_FLOAT_EQ(look.focusDistance, 4.0F);
    EXPECT_FLOAT_EQ(look.focusRange, 1.0F);
    EXPECT_FLOAT_EQ(look.focusBlur, 2.0F);
    EXPECT_TRUE(look.motionBlur);
    EXPECT_FLOAT_EQ(look.motionBlurAmount, 0.8F);
    EXPECT_TRUE(Scene::environment(*loaded->scene).autoExposure);
    EXPECT_FLOAT_EQ(Scene::environment(*loaded->scene).autoExposureMax, 4.0F);

    const std::unique_ptr<World> old = load("format = \"meow2.scene\"\nversion = 1\n[components]\nEnvironment = 2\n"
                                            "[settings.Environment]\nexposure = 2.0\n");
    EXPECT_FALSE(Scene::environment(*old->scene).autoExposure) << "an older scene looks as it did";
    EXPECT_FLOAT_EQ(Scene::environment(*old->scene).exposure, 2.0F);
}

// #302: lights and the sun in files from before shadows had penumbras look as they did: no lamp casts a shadow, and
// the sun's have sharp edges.
TEST_F(SceneFileTest, OldLightsCastNoShadowsAndTheSunStaysSharp)
{
    World original{m_ids, m_jobs, m_registry};
    const entt::entity lamp = original.scene->create("Lamp");
    original.scene->registry().emplace<Scene::Light>(lamp, Scene::Light{.intensity = 40.0F});
    const EntityId id = original.scene->idOf(lamp);
    Scene::setEnvironment(*original.scene, Scene::Environment{.sunElevation = 40.0F});
    std::string text = write(original);
    // The same scene as a build before version 2 of Light and version 4 of Environment wrote it.
    const auto replace = [&text](std::string_view from, std::string_view to)
    {
        const std::size_t at = text.find(from);
        ASSERT_NE(at, std::string::npos) << from << " in\n" << text;
        text.replace(at, from.size(), to);
    };
    replace("Environment = 11", "Environment = 3");
    replace("Light = 4", "Light = 1");
    // Every line of a field that came later, whatever its value.
    for (const std::string_view field : {"limitLayers",
                                         "firstLayer",
                                         "lastLayer",
                                         "ambient",
                                         "bloom",
                                         "bloomIntensity",
                                         "bloomThreshold",
                                         "bloomSpread",
                                         "bouncedLight",
                                         "bounceIntensity",
                                         "bounceQuality",
                                         "bounceTracing",
                                         "ambientOcclusion",
                                         "occlusionRadius",
                                         "occlusionStrength",
                                         "screenReflections",
                                         "reflectionRoughness",
                                         "fogStrength",
                                         "fog",
                                         "fogColor",
                                         "fogGlow",
                                         "fogDensity",
                                         "fogHeight",
                                         "fogFalloff",
                                         "fogAnisotropy",
                                         "fogSky",
                                         "lightShafts",
                                         "fogDistance",
                                         "contrast",
                                         "saturation",
                                         "temperature",
                                         "tint",
                                         "shadowTint",
                                         "midtoneTint",
                                         "highlightTint",
                                         "vignette",
                                         "filmGrain",
                                         "colorFringing",
                                         "depthOfField",
                                         "focusDistance",
                                         "focusRange",
                                         "focusBlur",
                                         "motionBlur",
                                         "motionBlurAmount"})
    {
        const std::size_t at = text.find(std::format("\n{} = ", field));
        ASSERT_NE(at, std::string::npos) << field;
        text.erase(at, text.find('\n', at + 1) - at);
    }
    replace("castShadows = false\n", "");
    replace("size = 0.05\n", "");
    replace("sunSize = 0.0\n", "");
    replace("rayTracedShadows = false\n", "");

    const std::unique_ptr<World> loaded = load(text);
    const std::optional<entt::entity> found = loaded->scene->find(id);
    ASSERT_TRUE(found);
    const Scene::Light& light = loaded->scene->registry().get<Scene::Light>(*found);
    EXPECT_FLOAT_EQ(light.intensity, 40.0F);
    EXPECT_FALSE(light.castShadows);
    EXPECT_FLOAT_EQ(light.size, 0.05F);
    EXPECT_FLOAT_EQ(Scene::environment(*loaded->scene).sunElevation, 40.0F);
    EXPECT_FLOAT_EQ(Scene::environment(*loaded->scene).sunSize, 0.0F);
}

// #306: a 2D scene from before 2D lights looks as it did: its sprites aren't lit, and nothing glows.
TEST_F(SceneFileTest, OlderScenesAreNotLitAndDoNotGlow)
{
    const std::unique_ptr<World> old = load("format = \"meow2.scene\"\nversion = 1\n[components]\nEnvironment = 5\n"
                                            "[settings.Environment]\nmode = \"2d\"\n");
    const Scene::Environment environment = Scene::environment(*old->scene);
    EXPECT_FALSE(environment.bloom);
    EXPECT_FLOAT_EQ(environment.ambient.r, 1.0F);
}

// #339: a scene from before colour grading and camera effects keeps its look.
TEST_F(SceneFileTest, OlderScenesHaveNoCameraEffects)
{
    const std::unique_ptr<World> old = load("format = \"meow2.scene\"\nversion = 1\n[components]\nEnvironment = 10\n"
                                            "[settings.Environment]\nfogDistance = 50.0\n");
    const Scene::Environment environment = Scene::environment(*old->scene);
    EXPECT_FLOAT_EQ(environment.fogDistance, 50.0F);
    EXPECT_FLOAT_EQ(environment.contrast, 1.0F);
    EXPECT_FLOAT_EQ(environment.saturation, 1.0F);
    EXPECT_FLOAT_EQ(environment.highlightTint.g, 1.0F);
    EXPECT_FLOAT_EQ(environment.vignette, 0.0F);
    EXPECT_FALSE(environment.depthOfField);
    EXPECT_FALSE(environment.motionBlur);
}

// #308: a 2D scene from before bounced light keeps its look.
TEST_F(SceneFileTest, OlderScenesHaveNoBouncedLight)
{
    const std::unique_ptr<World> old = load("format = \"meow2.scene\"\nversion = 1\n[components]\nEnvironment = 6\n"
                                            "[settings.Environment]\nmode = \"2d\"\n");
    EXPECT_FALSE(Scene::environment(*old->scene).bouncedLight);
    EXPECT_FLOAT_EQ(Scene::environment(*old->scene).bounceIntensity, 1.0F);
}

// #310: a scene from before bounced light had a quality gets the default one, and an older build drops it.
TEST_F(SceneFileTest, OlderScenesGetMediumBounceQuality)
{
    const std::unique_ptr<World> old = load("format = \"meow2.scene\"\nversion = 1\n[components]\nEnvironment = 7\n"
                                            "[settings.Environment]\nbouncedLight = true\n");
    EXPECT_TRUE(Scene::environment(*old->scene).bouncedLight);
    EXPECT_EQ(Scene::environment(*old->scene).bounceQuality, Scene::BounceQuality::Medium);
    EXPECT_EQ(Scene::environment(*old->scene).bounceTracing, Scene::BounceTracing::Auto);
}

// #333: a scene from before ambient occlusion and reflections looks as it did.
TEST_F(SceneFileTest, OlderScenesHaveNoScreenSpaceEffects)
{
    const std::unique_ptr<World> old = load("format = \"meow2.scene\"\nversion = 1\n[components]\nEnvironment = 8\n"
                                            "[settings.Environment]\nexposure = 2.0\n");
    const Scene::Environment environment = Scene::environment(*old->scene);
    EXPECT_FALSE(environment.ambientOcclusion);
    EXPECT_FALSE(environment.screenReflections);
    EXPECT_FLOAT_EQ(environment.occlusionRadius, 1.0F);
    EXPECT_FLOAT_EQ(environment.exposure, 2.0F);
}

// #337: a scene from before fog has none, and its lights would show in it once it's turned on.
TEST_F(SceneFileTest, OlderScenesHaveNoFog)
{
    const std::unique_ptr<World> old = load("format = \"meow2.scene\"\nversion = 1\n[components]\nEnvironment = 9\n"
                                            "[settings.Environment]\nexposure = 2.0\n");
    const Scene::Environment environment = Scene::environment(*old->scene);
    EXPECT_FALSE(environment.fog);
    EXPECT_TRUE(environment.lightShafts);
    EXPECT_FLOAT_EQ(environment.fogDensity, 0.02F);
    EXPECT_FLOAT_EQ(environment.exposure, 2.0F);
}

// #304: a scene from before ray-traced shadows opens with the shadow maps it was made with.
TEST_F(SceneFileTest, OlderScenesKeepShadowMaps)
{
    const std::unique_ptr<World> old = load("format = \"meow2.scene\"\nversion = 1\n[components]\nEnvironment = 4\n"
                                            "[settings.Environment]\nsunSize = 2.0\n");
    EXPECT_FALSE(Scene::environment(*old->scene).rayTracedShadows);
    EXPECT_FLOAT_EQ(Scene::environment(*old->scene).sunSize, 2.0F);
}
} // namespace Meow2::Assets
