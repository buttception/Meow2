/// @file
/// @brief Tests for ComponentRegistry: fields read and written through descriptors, enums, references, names and
///        aliases, migrations.

#include <Meow2/Assets/SceneFile.h>
#include <Meow2/Core/Id/UuidGenerator.h>
#include <Meow2/Core/Jobs/JobSystem.h>
#include <Meow2/Core/Log/LogSystem.h>
#include <Meow2/Scene/Camera.h>
#include <Meow2/Scene/ComponentRegistry.h>
#include <Meow2/Scene/Environment.h>
#include <Meow2/Scene/Star.h>

#include <gtest/gtest.h>

#include <algorithm>
#include <memory_resource>
#include <variant>

namespace Meow2::Scene
{
namespace
{
/// @brief A scene with the engine's components registered.
class ComponentRegistryTest : public ::testing::Test
{
protected:
    ComponentRegistryTest()
    {
        registerSceneComponents(m_registry);
        m_registry.registerAll(m_scene);
    }

    /// @brief A field of a component by name.
    const FieldDesc& fieldOf(std::string_view component, std::string_view name) const
    {
        const ComponentDesc* desc = m_registry.find(component);
        EXPECT_NE(desc, nullptr);
        const auto found =
            std::ranges::find_if(desc->fields, [name](const FieldDesc& field) { return field.name == name; });
        EXPECT_NE(found, desc->fields.end());
        return *found;
    }

    Log::LogSystem m_logSystem{{.appName = "Test", .directory = {}, .console = false}};
    Log::Logger m_log{m_logSystem.createLogger("Engine")};
    Jobs::JobSystem m_jobs{{.threadCount = 2}, m_log};
    UuidGenerator m_ids;
    Scene m_scene{m_ids, *std::pmr::new_delete_resource(), m_jobs.threadCount()};
    TransformHierarchy m_hierarchy{m_scene, m_jobs};
    ComponentRegistry m_registry;
};
} // namespace

TEST_F(ComponentRegistryTest, FieldsReadAndWriteMembers)
{
    LocalTransform transform{.value = {.position = {1.0F, 2.0F, 3.0F}, .rotation = {}, .scale = {1.0F, 1.0F, 1.0F}},
                             .mobility = Mobility::Auto};
    const FieldDesc& position = fieldOf("LocalTransform", "position");
    EXPECT_EQ(position.type, FieldType::Vec3);
    EXPECT_EQ(position.get(&transform, m_scene), (FieldValue{std::vector<double>{1.0, 2.0, 3.0}}));
    ASSERT_TRUE(position.set(&transform, std::vector<double>{4.0, 5.0, 6.0}, m_scene));
    EXPECT_FLOAT_EQ(transform.value.position.z, 6.0F);
    EXPECT_FALSE(position.set(&transform, std::vector<double>{1.0}, m_scene)) << "three numbers, not one";
    EXPECT_FALSE(position.set(&transform, true, m_scene));

    // Floats are kept in their shortest form, so files say 0.1 rather than 0.10000000149011612.
    Environment environment;
    environment.exposure = 0.1F;
    EXPECT_EQ(fieldOf("Environment", "exposure").get(&environment, m_scene), FieldValue{0.1});
    ASSERT_TRUE(fieldOf("Environment", "exposure").set(&environment, std::int64_t{2}, m_scene)) << "1 for 1.0 is fine";
    EXPECT_FLOAT_EQ(environment.exposure, 2.0F);

    // Enums by name.
    const FieldDesc& mobility = fieldOf("LocalTransform", "mobility");
    EXPECT_EQ(mobility.type, FieldType::Enum);
    EXPECT_EQ(mobility.enumNames, (std::vector<std::string>{"auto", "static", "movable"}));
    ASSERT_TRUE(mobility.set(&transform, std::string{"movable"}, m_scene));
    EXPECT_EQ(transform.mobility, Mobility::Movable);
    EXPECT_EQ(mobility.get(&transform, m_scene), FieldValue{std::string{"movable"}});
    EXPECT_FALSE(mobility.set(&transform, std::string{"flying"}, m_scene));
}

TEST_F(ComponentRegistryTest, EntityReferencesUseIds)
{
    const entt::entity saved = m_scene.create("Saved");
    const entt::entity transient = m_scene.createTransient();
    Parent parent{.entity = saved};
    const FieldDesc& entity = fieldOf("Parent", "entity");
    EXPECT_EQ(entity.get(&parent, m_scene), FieldValue{m_scene.idOf(saved).uuid().toString()});
    parent.entity = transient;
    EXPECT_EQ(entity.get(&parent, m_scene), FieldValue{std::string{}}) << "a transient entity can't be named";

    ASSERT_TRUE(entity.set(&parent, m_scene.idOf(saved).uuid().toString(), m_scene));
    EXPECT_EQ(parent.entity, saved);
    ASSERT_TRUE(entity.set(&parent, std::string{}, m_scene));
    EXPECT_EQ(parent.entity, entt::entity{entt::null});
    const std::string stranger = m_ids.next<IdKind::Entity>().uuid().toString();
    EXPECT_EQ(entity.set(&parent, stranger, m_scene).error().code, ErrorCode::NotFound);
}

TEST_F(ComponentRegistryTest, FindsByNameAndAlias)
{
    struct Health
    {
        float value = 100.0F;
    };
    ComponentDesc health =
        component<Health>("Health", 1, {field<Health>("value", [](Health& c) -> auto& { return c.value; })});
    health.aliases = {"HitPoints"};
    m_registry.add(std::move(health));
    ASSERT_NE(m_registry.find("Health"), nullptr);
    EXPECT_EQ(m_registry.find("HitPoints"), m_registry.find("Health"));
    EXPECT_EQ(m_registry.find("Mana"), nullptr);
    EXPECT_NE(m_registry.find("Camera"), nullptr);
    EXPECT_EQ(m_registry.components().size(), 7U);
}

TEST_F(ComponentRegistryTest, MigratesUpAndDown)
{
    struct Speed
    {
        float metresPerSecond = 0.0F;
    };
    ComponentDesc speed = component<Speed>(
        "Speed", 2, {field<Speed>("metresPerSecond", [](Speed& c) -> auto& { return c.metresPerSecond; })});
    // Version 1 stored kilometres per hour under another name.
    speed.migrations.push_back({.from = 1,
                                .up =
                                    [](FieldTable& table)
                                {
                                    const double kmh = std::get<double>(table.at("kmh"));
                                    table.erase("kmh");
                                    table.emplace("metresPerSecond", kmh / 3.6);
                                },
                                .down =
                                    [](FieldTable& table)
                                {
                                    const double ms = std::get<double>(table.at("metresPerSecond"));
                                    table.erase("metresPerSecond");
                                    table.emplace("kmh", ms * 3.6);
                                }});
    FieldTable table{{"kmh", 36.0}};
    ASSERT_TRUE(migrate(speed, table, 1, 2));
    EXPECT_DOUBLE_EQ(std::get<double>(table.at("metresPerSecond")), 10.0);
    ASSERT_TRUE(migrate(speed, table, 2, 1));
    EXPECT_DOUBLE_EQ(std::get<double>(table.at("kmh")), 36.0);
    EXPECT_EQ(migrate(speed, table, 1, 3).error().code, ErrorCode::Unsupported) << "no step from 2 to 3";
}

// #351: scenes from before the night sky keep theirs, and an older build drops what it doesn't know.
TEST_F(ComponentRegistryTest, OldScenesKeepTheirSky)
{
    const Environment plain{};
    EXPECT_EQ(plain.sky, SkyKind::Planet);
    EXPECT_FLOAT_EQ(plain.stars + plain.milkyWay + plain.nebula + plain.moon, 0.0F);
    ComponentRegistry registry;
    registerSceneComponents(registry);
    const ComponentDesc* desc = registry.find("Environment");
    ASSERT_NE(desc, nullptr);
    FieldTable table{{"sunElevation", 40.0}};
    ASSERT_TRUE(migrate(*desc, table, 11, 12));
    EXPECT_EQ(table.size(), 1U) << "what's missing keeps the defaults: no stars";
    table.emplace("sky", std::string{"space"});
    table.emplace("moonColor", std::vector<double>{1.0, 1.0, 1.0, 1.0});
    ASSERT_TRUE(migrate(*desc, table, 12, 11));
    EXPECT_EQ(table.size(), 1U);
}

// #353: every field of a star is described, so it's saved; and the sun's glow is left out for older builds.
TEST_F(ComponentRegistryTest, StarsAreSaved)
{
    ComponentRegistry registry;
    registerSceneComponents(registry);
    const ComponentDesc* desc = registry.find("Star");
    ASSERT_NE(desc, nullptr);
    Star star{.color = {0.25F, 0.5F, 1.0F, 1.0F},
              .radius = 12.0F,
              .intensity = 5.0F,
              .falloffDistance = 900.0F,
              .glow = 2.0F,
              .activity = 0.75F,
              .enabled = false};
    Star loaded;
    for (const FieldDesc& one : desc->fields)
    {
        ASSERT_TRUE(one.set(&loaded, one.get(&star, m_scene), m_scene)) << one.name;
    }
    EXPECT_TRUE(Math::nearlyEqual(loaded.color, star.color));
    EXPECT_FLOAT_EQ(loaded.radius, 12.0F);
    EXPECT_FLOAT_EQ(loaded.intensity, 5.0F);
    EXPECT_FLOAT_EQ(loaded.falloffDistance, 900.0F);
    EXPECT_FLOAT_EQ(loaded.glow, 2.0F);
    EXPECT_FLOAT_EQ(loaded.activity, 0.75F);
    EXPECT_FALSE(loaded.enabled);

    FieldTable table{{"sunElevation", 40.0}, {"sunGlow", 0.5}};
    ASSERT_TRUE(migrate(*registry.find("Environment"), table, 13, 12));
    EXPECT_EQ(table.size(), 1U);
}

// #351: a made-up sky is the same for the same number, and leaves the sun and the moon alone.
TEST_F(ComponentRegistryTest, RandomSkiesComeFromTheirSeed)
{
    const Environment start{.sunElevation = 12.0F, .moon = 0.3F};
    const Environment one = randomSky(7, start);
    const Environment again = randomSky(7, start);
    const Environment other = randomSky(8, start);
    EXPECT_TRUE(Math::nearlyEqual(one.nebulaColor, again.nebulaColor));
    EXPECT_TRUE(Math::nearlyEqual(one.starColor3, again.starColor3));
    EXPECT_FALSE(Math::nearlyEqual(one.nebulaColor, other.nebulaColor));
    EXPECT_EQ(one.skySeed, 7U);
    EXPECT_GT(one.nebula, 0.0F);
    EXPECT_GT(one.stars, 0.0F);
    EXPECT_FLOAT_EQ(one.sunElevation, 12.0F);
    EXPECT_FLOAT_EQ(one.moon, 0.3F);
    // Every hue turns up: over a few skies each of red, green and blue is the strongest once.
    int strongest[3] = {};
    for (std::uint32_t seed = 1; seed <= 30; ++seed)
    {
        const Math::Color color = randomSky(seed, start).nebulaColor;
        ++strongest[color.r >= color.g && color.r >= color.b ? 0 : (color.g >= color.b ? 1 : 2)];
    }
    EXPECT_GT(strongest[0], 2);
    EXPECT_GT(strongest[1], 2);
    EXPECT_GT(strongest[2], 2);
    const Environment moved = randomSky(0x1000009, start, true);
    EXPECT_EQ(moved.skySeed, 9U) << "24 bits";
    EXPECT_TRUE(Math::nearlyEqual(moved.nebulaColor, start.nebulaColor));
    EXPECT_FLOAT_EQ(moved.stars, start.stars);
}

// The moon lights the scene once the sun has set, never both at once, and without a jump.
TEST_F(ComponentRegistryTest, TheMoonTakesOverFromTheSun)
{
    Environment environment{.sunElevation = 30.0F, .sunIntensity = 3.0F, .moon = 0.2F, .moonPhase = 0.5F};
    EXPECT_FALSE(keyLight(environment).moon);
    EXPECT_FLOAT_EQ(keyLight(environment).intensity, 3.0F);
    EXPECT_FLOAT_EQ(nightAmount(environment), 0.0F);
    environment.sunElevation = -20.0F;
    EXPECT_TRUE(keyLight(environment).moon);
    EXPECT_NEAR(keyLight(environment).intensity, 0.2F, 1e-5F);
    EXPECT_NEAR(keyLight(environment).direction.y, moonDirection(environment).y, 1e-6F);
    EXPECT_FLOAT_EQ(nightAmount(environment), 1.0F);
    environment.moonPhase = 0.25F;
    EXPECT_NEAR(keyLight(environment).intensity, 0.1F, 1e-5F) << "a half moon";
    // Both are dark where one hands over to the other.
    environment.sunElevation = -1.99F;
    EXPECT_FALSE(keyLight(environment).moon);
    EXPECT_NEAR(keyLight(environment).intensity, 0.0F, 1e-3F);
    environment.sunElevation = -2.01F;
    EXPECT_TRUE(keyLight(environment).moon);
    EXPECT_NEAR(keyLight(environment).intensity, 0.0F, 1e-3F);
    // Without a moon, or in space, the sun stays as it is wherever it stands.
    environment.moon = 0.0F;
    EXPECT_FLOAT_EQ(keyLight(environment).intensity, 3.0F);
    environment.moon = 0.2F;
    environment.sky = SkyKind::Space;
    EXPECT_FALSE(keyLight(environment).moon);
    EXPECT_FLOAT_EQ(keyLight(environment).intensity, 3.0F);
}

TEST_F(ComponentRegistryTest, SunDirectionFollowsTheAngles)
{
    Environment environment;
    environment.sunElevation = 90.0F;
    EXPECT_NEAR(sunDirection(environment).y, 1.0F, 1e-5F);
    environment.sunElevation = 0.0F;
    environment.sunAzimuth = 90.0F;
    EXPECT_NEAR(sunDirection(environment).x, 1.0F, 1e-5F);
    EXPECT_FALSE(findEnvironment(m_scene));
    const entt::entity entity = m_scene.create("Environment");
    m_scene.registry().emplace<Environment>(entity);
    EXPECT_EQ(findEnvironment(m_scene), entity);
}
} // namespace Meow2::Scene

namespace Meow2::Scene
{
namespace
{
/// @brief A component with an asset list, like MeshRenderer's material slots.
struct Slots
{
    std::vector<AssetId> materials{}; ///< By slot; invalid for "keep the mesh's own".
};
} // namespace

// T6 (#246): an asset-list field reads and writes IDs, keeps empty slots, survives a scene file, and refuses bad IDs.
TEST_F(ComponentRegistryTest, AssetListField)
{
    m_registry.add(
        component<Slots>("Slots", 1, {field<Slots>("materials", [](Slots& c) -> auto& { return c.materials; })}));
    m_registry.registerAll(m_scene);
    const FieldDesc& materials = fieldOf("Slots", "materials");
    EXPECT_EQ(materials.type, FieldType::AssetList);

    const AssetId brick = m_ids.next<IdKind::Asset>();
    Slots slots{.materials = {AssetId{}, brick}};
    EXPECT_EQ(materials.get(&slots, m_scene), (FieldValue{std::vector<std::string>{"", brick.uuid().toString()}}))
        << "an empty slot is \"\"";
    ASSERT_TRUE(materials.set(&slots, std::vector<std::string>{brick.uuid().toString()}, m_scene));
    EXPECT_EQ(slots.materials, (std::vector<AssetId>{brick}));
    ASSERT_TRUE(materials.set(&slots, std::vector<double>{}, m_scene)) << "an empty TOML array is an empty list";
    EXPECT_TRUE(slots.materials.empty());
    EXPECT_FALSE(materials.set(&slots, std::vector<std::string>{"not an id"}, m_scene));
    EXPECT_FALSE(materials.set(&slots, std::string{"one"}, m_scene)) << "a list, not one ID";

    // Through a scene file and back.
    const entt::entity entity = m_scene.create("Wall");
    m_scene.registry().emplace<Slots>(entity, Slots{.materials = {brick, AssetId{}, brick}});
    const Result<std::string> text = Assets::writeScene(m_scene, m_registry);
    ASSERT_TRUE(text) << text.error().message;
    EXPECT_NE(text->find("materials = [\"" + brick.uuid().toString() + "\", \"\", "), std::string::npos) << *text;
    Scene other{m_ids, *std::pmr::new_delete_resource(), m_jobs.threadCount()};
    TransformHierarchy otherHierarchy{other, m_jobs};
    m_registry.registerAll(other);
    const Result<Assets::SceneReadReport> read = Assets::readScene(*text, other, otherHierarchy, m_registry);
    ASSERT_TRUE(read) << read.error().message;
    EXPECT_TRUE(read->warnings.empty());
    const std::optional<entt::entity> copy = other.find(m_scene.idOf(entity));
    ASSERT_TRUE(copy);
    EXPECT_EQ(other.registry().get<Slots>(*copy).materials, (std::vector<AssetId>{brick, AssetId{}, brick}));

    // A bad ID in a file is a warning, and the rest of the scene still loads.
    std::string broken = *text;
    broken.replace(broken.find(brick.uuid().toString()), brick.uuid().toString().size(), "rubbish");
    Scene third{m_ids, *std::pmr::new_delete_resource(), m_jobs.threadCount()};
    TransformHierarchy thirdHierarchy{third, m_jobs};
    m_registry.registerAll(third);
    const Result<Assets::SceneReadReport> partly = Assets::readScene(broken, third, thirdHierarchy, m_registry);
    ASSERT_TRUE(partly) << partly.error().message;
    EXPECT_FALSE(partly->warnings.empty());
}
} // namespace Meow2::Scene
