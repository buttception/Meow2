/// @file
/// @brief Tests for prefabs (PrefabLibrary.h) and their copies in scene files: overrides, added and removed parts,
///        prefabs in prefabs, cycles, missing prefabs, and changed ones.

#include <Meow2/Assets/PrefabLibrary.h>
#include <Meow2/Assets/SceneFile.h>
#include <Meow2/Core/Id/UuidGenerator.h>
#include <Meow2/Core/Jobs/JobSystem.h>
#include <Meow2/Core/Log/LogSystem.h>
#include <Meow2/Platform/FileSystem/FileSystem.h>
#include <Meow2/Scene/Camera.h>
#include <Meow2/Scene/ComponentRegistry.h>
#include <Meow2/Scene/EntityRecord.h>
#include <Meow2/Scene/PrefabLink.h>

#include <gtest/gtest.h>

#include <algorithm>
#include <filesystem>
#include <format>
#include <memory>
#include <memory_resource>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace Meow2::Assets
{
namespace
{
/// @brief A test component at version 2 with a second field; version 1 called `value` `hp`.
struct Armour
{
    float value = 1.0F;               ///< Points.
    float weight = 2.0F;              ///< Kilograms.
    entt::entity wearer = entt::null; ///< Another entity.
};

Scene::ComponentRegistry makeRegistry(bool withArmour = true)
{
    Scene::ComponentRegistry registry;
    Scene::registerSceneComponents(registry);
    if (!withArmour)
    {
        return registry;
    }
    Scene::ComponentDesc armour =
        Scene::component<Armour>("Armour", 2,
                                 {Scene::field<Armour>("value", [](Armour& c) -> auto& { return c.value; }),
                                  Scene::field<Armour>("weight", [](Armour& c) -> auto& { return c.weight; }),
                                  Scene::field<Armour>("wearer", [](Armour& c) -> auto& { return c.wearer; })});
    const auto rename = [](const char* from, const char* to)
    {
        return [from, to](Scene::FieldTable& table)
        {
            auto node = table.extract(from); // not there: a migration of a partial table would go wrong here
            table.emplace(to, node.mapped());
        };
    };
    armour.migrations.push_back({.from = 1, .up = rename("hp", "value"), .down = rename("value", "hp")});
    registry.add(std::move(armour));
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

    std::unique_ptr<Scene::Scene> scene;
    std::unique_ptr<Scene::TransformHierarchy> hierarchy;
};

std::size_t count(std::string_view text, std::string_view what)
{
    std::size_t found = 0;
    for (std::size_t at = text.find(what); at != std::string_view::npos; at = text.find(what, at + what.size()))
    {
        ++found;
    }
    return found;
}

class PrefabTest : public ::testing::Test
{
protected:
    void SetUp() override
    {
        m_folder =
            std::filesystem::temp_directory_path() / ("Meow2Prefab" + m_ids.next<IdKind::Entity>().uuid().toString());
        std::filesystem::create_directories(m_folder);
        ASSERT_TRUE(m_files.mountDirectory("p", m_folder, FileSystem::MountAccess::ReadWrite));
    }

    void TearDown() override
    {
        std::error_code ignored;
        std::filesystem::remove_all(m_folder, ignored);
    }

    /// @brief Adds an entity with a transform.
    entt::entity add(World& world, std::string_view name, entt::entity parent = entt::null, float x = 0.0F)
    {
        const entt::entity entity = world.scene->create(name);
        world.hierarchy->add(entity, {.position = {x, 0.0F, 0.0F}, .rotation = {}, .scale = {1.0F, 1.0F, 1.0F}},
                             parent);
        return entity;
    }

    /// @brief Saves an entity and those under it as a prefab.
    AssetId save(const World& world, entt::entity root, const std::string& name)
    {
        Result<std::string> text =
            writePrefab(Scene::recordEntities(*world.scene, m_registry, root), m_registry, m_library, m_ids, m_jobs);
        EXPECT_TRUE(text) << text.error().message;
        const std::string path = "p/" + name + ".m2prefab";
        EXPECT_TRUE(m_files.writeText(path, text.value_or("")));
        Result<AssetId> id = m_assets.importSource(path);
        EXPECT_TRUE(id);
        m_library.clear();
        return id.value_or(AssetId{});
    }

    /// @brief A tank: a hull with Armour, a turret under it, a barrel under that; the turret's Armour names the hull.
    AssetId tank(float hull = 10.0F)
    {
        World world{m_ids, m_jobs, m_registry};
        const entt::entity root = add(world, "Tank", entt::null, 5.0F);
        const entt::entity turret = add(world, "Turret", root, 1.0F);
        add(world, "Barrel", turret, 2.0F);
        world.scene->registry().emplace<Armour>(root, Armour{.value = hull});
        world.scene->registry().emplace<Armour>(turret, Armour{.value = 3.0F, .weight = 4.0F, .wearer = root});
        return save(world, root, "Tank");
    }

    /// @brief Places a copy; the entities in the prefab's order.
    std::vector<entt::entity> place(World& world, AssetId prefab)
    {
        const auto loaded = m_library.load(prefab);
        EXPECT_TRUE(loaded) << loaded.error().message;
        std::vector<std::string> warnings;
        auto made = Scene::createEntities(*world.scene, *world.hierarchy, m_registry,
                                          copyPrefab(**loaded, m_ids.next<IdKind::Entity>(), m_registry), warnings);
        EXPECT_TRUE(warnings.empty()) << warnings.front();
        return made.value_or(std::vector<entt::entity>{});
    }

    std::string write(const World& world)
    {
        Result<std::string> text = writeScene(*world.scene, m_registry, {.prefabs = &m_library});
        EXPECT_TRUE(text) << text.error().message;
        return text.value_or("");
    }

    std::unique_ptr<World> read(const std::string& text, std::size_t warnings = 0)
    {
        auto world = std::make_unique<World>(m_ids, m_jobs, m_registry);
        Result<SceneReadReport> report =
            readScene(text, *world->scene, *world->hierarchy, m_registry, "test", &m_library);
        EXPECT_TRUE(report) << report.error().message;
        if (report)
        {
            EXPECT_EQ(report->warnings.size(), warnings)
                << (report->warnings.empty() ? "" : report->warnings.front()) << "\n"
                << text;
        }
        return world;
    }

    /// @brief The entity with a name, or null.
    static entt::entity named(const World& world, std::string_view name)
    {
        for (const auto [entity, component] : world.scene->registry().view<const Scene::NameComponent>().each())
        {
            if (component.name == name)
            {
                return entity;
            }
        }
        return entt::null;
    }

    Log::LogSystem m_logSystem{{.appName = "Test", .directory = {}, .console = false}};
    Log::Logger m_log{m_logSystem.createLogger("Engine")};
    Jobs::JobSystem m_jobs{{.threadCount = 2}, m_log};
    UuidGenerator m_ids;
    Scene::ComponentRegistry m_registry = makeRegistry();
    std::filesystem::path m_folder;
    FileSystem::FileSystem m_files{m_log};
    AssetManager m_assets{m_files, m_ids, m_log};
    PrefabLibrary m_library{{.assets = m_assets, .components = m_registry, .ids = m_ids, .jobs = m_jobs, .log = m_log}};
};
} // namespace

TEST_F(PrefabTest, CopyRoundTrips)
{
    const AssetId prefab = tank();
    World world{m_ids, m_jobs, m_registry};
    const std::vector<entt::entity> copy = place(world, prefab);
    ASSERT_EQ(copy.size(), 3U);
    auto& registry = world.scene->registry();
    EXPECT_EQ(registry.get<Armour>(copy[1]).wearer, copy[0]) << "references inside a copy are to the copy";
    EXPECT_FLOAT_EQ(registry.get<Scene::LocalTransform>(copy[0]).value.position.x, 0.0F) << "a prefab's at the origin";

    const std::string plain = write(world);
    EXPECT_EQ(count(plain, "[[entity]]"), 1U) << "children just as in the prefab have no block\n" << plain;
    EXPECT_NE(plain.find("version = 2"), std::string::npos);

    registry.get<Armour>(copy[1]).weight = 9.0F;
    world.hierarchy->setLocal(copy[0], {.position = {7.0F, 0.0F, 0.0F}, .rotation = {}, .scale = {1.0F, 1.0F, 1.0F}});
    const std::string text = write(world);
    EXPECT_EQ(count(text, "[[entity]]"), 2U) << text;
    EXPECT_NE(text.find("[entity.Armour]\nweight = 9.0\n"), std::string::npos) << "only the changed field\n" << text;

    const auto loaded = read(text);
    EXPECT_EQ(write(*loaded), text) << "saving what was read gives the same file";
    const entt::entity turret = named(*loaded, "Turret");
    ASSERT_TRUE(loaded->scene->contains(turret));
    EXPECT_EQ(loaded->scene->idOf(turret), world.scene->idOf(copy[1])) << "a copy's IDs are the same every time";
    EXPECT_FLOAT_EQ(loaded->scene->registry().get<Armour>(turret).weight, 9.0F);
    EXPECT_FLOAT_EQ(loaded->scene->registry().get<Armour>(turret).value, 3.0F);
    EXPECT_EQ(loaded->scene->registry().get<Armour>(turret).wearer, named(*loaded, "Tank"));
    EXPECT_FLOAT_EQ(loaded->scene->registry().get<Scene::LocalTransform>(named(*loaded, "Tank")).value.position.x,
                    7.0F);
}

TEST_F(PrefabTest, CopiesFollowThePrefab)
{
    const AssetId prefab = tank(10.0F);
    World world{m_ids, m_jobs, m_registry};
    const std::vector<entt::entity> first = place(world, prefab);
    const std::vector<entt::entity> second = place(world, prefab);
    world.scene->registry().get<Armour>(first[0]).value = 99.0F;
    const std::string text = write(world);

    // The prefab, changed as its editor would: read, edited, written with the same IDs.
    const auto edit = read(*m_files.readText("p/Tank.m2prefab"));
    edit->scene->registry().get<Armour>(named(*edit, "Tank")).value = 20.0F;
    add(*edit, "Antenna", named(*edit, "Turret"));
    ASSERT_TRUE(saveScene(m_files, "p/Tank.m2prefab", *edit->scene, m_registry, {.settings = false}));
    m_library.clear();

    const auto loaded = read(text);
    const auto valueOf = [&](entt::entity in)
    {
        return loaded->scene->registry().get<Armour>(*loaded->scene->find(world.scene->idOf(in))).value;
    };
    EXPECT_FLOAT_EQ(valueOf(first[0]), 99.0F) << "what a copy changed stays";
    EXPECT_FLOAT_EQ(valueOf(second[0]), 20.0F) << "the rest follows";
    EXPECT_EQ(loaded->scene->entityCount(), 8U) << "each copy has the new child";
}

TEST_F(PrefabTest, AddedAndRemovedPartsRoundTrip)
{
    const AssetId prefab = tank();
    World world{m_ids, m_jobs, m_registry};
    const std::vector<entt::entity> copy = place(world, prefab);
    auto& registry = world.scene->registry();
    registry.remove<Armour>(copy[1]);
    registry.emplace<Armour>(copy[2], Armour{.value = 6.0F});
    add(world, "Flag", copy[1]);
    const auto loaded = read(write(world));
    EXPECT_EQ(write(*loaded), write(world));
    EXPECT_FALSE(loaded->scene->registry().all_of<Armour>(named(*loaded, "Turret")));
    EXPECT_FLOAT_EQ(loaded->scene->registry().get<Armour>(named(*loaded, "Barrel")).value, 6.0F);
    EXPECT_EQ(loaded->scene->registry().get<Scene::Parent>(named(*loaded, "Flag")).entity, named(*loaded, "Turret"));

    // A removed child takes what's under it along, unless this copy moved that elsewhere.
    World other{m_ids, m_jobs, m_registry};
    const std::vector<entt::entity> moved = place(other, prefab);
    other.hierarchy->setParent(moved[2], moved[0]);
    other.scene->destroy(moved[1]);
    const auto without = read(write(other));
    EXPECT_EQ(named(*without, "Turret"), entt::entity{entt::null});
    ASSERT_NE(named(*without, "Barrel"), entt::entity{entt::null});
    EXPECT_EQ(write(*without), write(other));
}

TEST_F(PrefabTest, ReferencesToRemovedEntitiesAreNone)
{
    World source{m_ids, m_jobs, m_registry};
    const entt::entity root = add(source, "Car");
    const entt::entity driver = add(source, "Driver", root);
    source.scene->registry().emplace<Armour>(root, Armour{.value = 5.0F, .weight = 6.0F, .wearer = driver});
    const AssetId prefab = save(source, root, "Car");

    World world{m_ids, m_jobs, m_registry};
    const std::vector<entt::entity> copy = place(world, prefab);
    world.scene->registry().get<Armour>(copy[0]).wearer = entt::null;
    world.scene->destroy(copy[1]);
    const std::string text = write(world);
    EXPECT_EQ(text.find("wearer"), std::string::npos) << "no difference: reading makes it none anyway\n" << text;
    const auto loaded = read(text); // without a warning
    EXPECT_FLOAT_EQ(loaded->scene->registry().get<Armour>(named(*loaded, "Car")).weight, 6.0F);
}

TEST_F(PrefabTest, NestedPrefabsAndCycles)
{
    const AssetId inner = tank();
    World world{m_ids, m_jobs, m_registry};
    const entt::entity base = add(world, "Base");
    const std::vector<entt::entity> copy = place(world, inner);
    world.hierarchy->setParent(copy[0], base);
    world.scene->registry().get<Armour>(copy[1]).value = 77.0F;
    const AssetId outer = save(world, base, "Base");
    EXPECT_EQ(count(*m_files.readText("p/Base.m2prefab"), "prefab = "), 1U) << "a copy inside a prefab stays one";

    World level{m_ids, m_jobs, m_registry};
    EXPECT_EQ(place(level, outer).size(), 4U);
    EXPECT_FLOAT_EQ(level.scene->registry().get<Armour>(named(level, "Turret")).value, 77.0F);
    EXPECT_EQ(count(write(level), "[[entity]]"), 1U);
    EXPECT_TRUE(m_library.contains(outer, inner));
    EXPECT_FALSE(m_library.contains(inner, outer));

    // A tank with a base on it: each contains the other.
    const auto edit = read(*m_files.readText("p/Tank.m2prefab"));
    const entt::entity barrel = named(*edit, "Barrel"); // before the base brings one of its own
    const std::vector<entt::entity> placed = place(*edit, outer);
    edit->hierarchy->setParent(placed[0], barrel);
    ASSERT_TRUE(
        saveScene(m_files, "p/Tank.m2prefab", *edit->scene, m_registry, {.settings = false, .prefabs = &m_library}));
    m_library.clear();
    const auto loaded = m_library.load(outer);
    ASSERT_FALSE(loaded);
    EXPECT_NE(loaded.error().message.find("contains itself"), std::string::npos) << loaded.error().message;
    EXPECT_FALSE(m_library.load(inner)) << "from the other end too";
}

TEST_F(PrefabTest, MissingPrefabIsKept)
{
    const AssetId prefab = tank();
    World world{m_ids, m_jobs, m_registry};
    const std::vector<entt::entity> copy = place(world, prefab);
    auto& registry = world.scene->registry();
    registry.get<Armour>(copy[0]).value = 42.0F;
    registry.get<Armour>(copy[1]).weight = 8.0F;
    world.scene->destroy(copy[2]);
    const std::string text = write(world);

    const std::string file = *m_files.readText("p/Tank.m2prefab");
    std::filesystem::remove(m_folder / "Tank.m2prefab");
    m_library.clear();
    const auto loaded = read(text, 1);
    EXPECT_EQ(loaded->scene->entityCount(), 1U) << "a placeholder where it stood";
    EXPECT_EQ(write(*loaded), text) << "nothing is lost by saving meanwhile";

    // Moved meanwhile, then the prefab comes back.
    loaded->hierarchy->setLocal(named(*loaded, "Tank"),
                                {.position = {0.0F, 3.0F, 0.0F}, .rotation = {}, .scale = {1.0F, 1.0F, 1.0F}});
    const std::string moved = write(*loaded);
    ASSERT_TRUE(m_files.writeText("p/Tank.m2prefab", file));
    const auto back = read(moved);
    EXPECT_EQ(back->scene->entityCount(), 2U);
    EXPECT_FLOAT_EQ(back->scene->registry().get<Armour>(named(*back, "Turret")).weight, 8.0F);
    EXPECT_FLOAT_EQ(back->scene->registry().get<Scene::LocalTransform>(named(*back, "Tank")).value.position.y, 3.0F);
}

TEST_F(PrefabTest, OldComponentVersionsUpgradeWithThePrefab)
{
    // The copy's block says only `hp`, from version 1; the prefab has version 2.
    const AssetId prefab = tank();
    const std::string text = std::format("format = \"meow2.scene\"\nversion = 2\n[components]\nArmour = 1\n"
                                         "[[entity]]\nid = \"{}\"\nprefab = \"{}\"\n[entity.Armour]\nhp = 55.0\n",
                                         m_ids.next<IdKind::Entity>().uuid().toString(), prefab.uuid().toString());
    const auto loaded = read(text);
    const auto& armour = loaded->scene->registry().get<Armour>(named(*loaded, "Tank"));
    EXPECT_FLOAT_EQ(armour.value, 55.0F);
    EXPECT_FLOAT_EQ(armour.weight, 2.0F) << "the rest is the prefab's";
}

TEST_F(PrefabTest, ComponentsThisBuildLacksAreKept)
{
    const AssetId prefab = tank();
    World world{m_ids, m_jobs, m_registry};
    const std::vector<entt::entity> copy = place(world, prefab);
    world.scene->registry().get<Armour>(copy[1]).weight = 9.0F;
    const std::string text = write(world);

    const Scene::ComponentRegistry fewer = makeRegistry(false);
    PrefabLibrary library{{.assets = m_assets, .components = fewer, .ids = m_ids, .jobs = m_jobs, .log = m_log}};
    World other{m_ids, m_jobs, fewer};
    ASSERT_TRUE(readScene(text, *other.scene, *other.hierarchy, fewer, "test", &library));
    EXPECT_EQ(writeScene(*other.scene, fewer, {.prefabs = &library}).value_or(""), text);
}

TEST_F(PrefabTest, WithoutALibraryNothingIsLost)
{
    const AssetId prefab = tank();
    World world{m_ids, m_jobs, m_registry};
    static_cast<void>(place(world, prefab));
    const std::string text = writeScene(*world.scene, m_registry).value_or("");
    EXPECT_EQ(count(text, "[[entity]]"), 3U) << "written whole";
    EXPECT_NE(text.find("version = 1"), std::string::npos) << "and older builds can read it";
}

TEST_F(PrefabTest, NeedsOneRoot)
{
    World world{m_ids, m_jobs, m_registry};
    add(world, "A");
    add(world, "B");
    ASSERT_TRUE(saveScene(m_files, "p/Two.m2prefab", *world.scene, m_registry, {.settings = false}));
    const AssetId id = m_assets.importSource("p/Two.m2prefab").value_or(AssetId{});
    EXPECT_EQ(m_library.load(id).error().code, ErrorCode::InvalidArgument);
}

TEST_F(PrefabTest, RenumberingKeepsCopiesWhole)
{
    // Duplicating a copy gives another copy; duplicating one of its children gives an ordinary entity.
    const AssetId prefab = tank();
    World world{m_ids, m_jobs, m_registry};
    const std::vector<entt::entity> copy = place(world, prefab);
    const auto newId = [this]
    {
        return m_ids.next<IdKind::Entity>();
    };
    std::vector<std::string> warnings;
    std::vector<Scene::EntityRecord> records = Scene::recordEntities(*world.scene, m_registry, copy[0]);
    Scene::renumberEntities(m_registry, records, newId);
    ASSERT_TRUE(Scene::createEntities(*world.scene, *world.hierarchy, m_registry, records, warnings));
    EXPECT_EQ(count(write(world), "[[entity]]"), 2U) << write(world);

    records = Scene::recordEntities(*world.scene, m_registry, copy[1]);
    Scene::renumberEntities(m_registry, records, newId);
    EXPECT_FALSE(records[0].prefab);
    auto made = Scene::createEntities(*world.scene, *world.hierarchy, m_registry, records, warnings);
    ASSERT_TRUE(made);
    EXPECT_EQ(world.scene->registry().get<Scene::Parent>(made->front()).entity, copy[0]) << "under the same parent";
    EXPECT_FALSE(Scene::createEntities(*world.scene, *world.hierarchy, m_registry, records, warnings))
        << "the IDs are taken";
    EXPECT_TRUE(warnings.empty());
}

TEST_F(PrefabTest, DifferencesAndMatching)
{
    const AssetId prefab = tank();
    World world{m_ids, m_jobs, m_registry};
    const std::vector<entt::entity> copy = place(world, prefab);
    const auto differences = [&](std::size_t i)
    {
        return prefabDifferences(*world.scene, copy[i], m_registry, m_library);
    };
    EXPECT_TRUE(differences(0).empty());
    EXPECT_TRUE(differences(1).empty());

    auto& registry = world.scene->registry();
    world.hierarchy->setLocal(copy[0], {.position = {7.0F, 0.0F, 0.0F}, .rotation = {}, .scale = {1.0F, 1.0F, 1.0F}});
    EXPECT_TRUE(differences(0).empty()) << "where it stands is its own";
    registry.remove<Armour>(copy[0]);
    registry.get<Armour>(copy[1]).weight = 1.0F;
    registry.emplace<Armour>(copy[2]);
    ASSERT_EQ(differences(0).size(), 1U);
    EXPECT_EQ(differences(0)[0].kind, PrefabDifferenceKind::Removed);
    ASSERT_EQ(differences(1).size(), 1U);
    EXPECT_EQ(differences(1)[0].component + "." + differences(1)[0].field, "Armour.weight");
    ASSERT_EQ(differences(2).size(), 1U);
    EXPECT_EQ(differences(2)[0].kind, PrefabDifferenceKind::Added);

    // Back to the prefab, in place.
    add(world, "Flag", copy[1]);
    world.scene->destroy(copy[2]);
    std::vector<std::string> warnings;
    ASSERT_TRUE(Scene::matchEntities(*world.scene, *world.hierarchy, m_registry, copy[0],
                                     copyPrefab(**m_library.load(prefab), world.scene->idOf(copy[0]), m_registry),
                                     warnings));
    EXPECT_TRUE(warnings.empty());
    EXPECT_EQ(world.scene->entityCount(), 3U);
    EXPECT_TRUE(registry.valid(copy[1])) << "what stays keeps its handle";
    EXPECT_TRUE(differences(0).empty());
    EXPECT_TRUE(differences(1).empty());
    EXPECT_FLOAT_EQ(registry.get<Scene::LocalTransform>(copy[0]).value.position.x, 7.0F);
    EXPECT_EQ(count(write(world), "[[entity]]"), 1U);
}

TEST_F(PrefabTest, ApplyingACopyChangesTheOthers)
{
    const AssetId inner = tank();
    World source{m_ids, m_jobs, m_registry};
    const entt::entity base = add(source, "Base");
    source.hierarchy->setParent(place(source, inner)[0], base);
    const AssetId outer = save(source, base, "Base");

    World world{m_ids, m_jobs, m_registry};
    const std::vector<entt::entity> first = place(world, outer); // Base, Tank, Turret, Barrel
    const std::vector<entt::entity> second = place(world, outer);
    auto& registry = world.scene->registry();
    registry.get<Armour>(first[2]).weight = 11.0F;
    world.scene->destroy(first[3]);
    const entt::entity flag = add(world, "Flag", first[1]);
    registry.emplace<Armour>(flag, Armour{.value = 1.0F, .weight = 1.0F, .wearer = first[2]});
    registry.get<Armour>(first[1]).wearer = flag;

    const auto applied = applyToPrefab(*world.scene, first[0], m_registry, m_library, m_assets, m_ids, m_jobs);
    ASSERT_TRUE(applied) << applied.error().message;
    ASSERT_EQ(applied->added.size(), 1U);
    EXPECT_EQ(applied->added[0].first, flag);
    EXPECT_EQ(count(applied->text, "prefab = "), 1U) << "the tank in it is still a copy\n" << applied->text;
    const EntityId root = world.scene->idOf(first[0]);
    Scene::linkToPrefab(*world.scene, flag, {.prefab = outer, .source = applied->added[0].second, .root = root});
    EXPECT_EQ(registry.get<Armour>(first[1]).wearer, flag) << "a new ID, the same entity";
    EXPECT_EQ(*world.scene->find(Scene::prefabEntityId(root, applied->added[0].second)), flag);

    const std::string text = write(world); // against the old prefab
    ASSERT_TRUE(m_files.writeText("p/Base.m2prefab", applied->text));
    m_library.clear();
    const auto loaded = read(text);
    EXPECT_EQ(loaded->scene->entityCount(), 8U) << "both have the flag and neither the barrel";
    EXPECT_EQ(count(write(*loaded), "[[entity]]"), 2U) << "no differences left\n" << write(*loaded);
    const entt::entity otherTurret = *loaded->scene->find(world.scene->idOf(second[2]));
    EXPECT_FLOAT_EQ(loaded->scene->registry().get<Armour>(otherTurret).weight, 11.0F);
    const entt::entity otherTank = *loaded->scene->find(world.scene->idOf(second[1]));
    const entt::entity otherFlag = loaded->scene->registry().get<Armour>(otherTank).wearer;
    ASSERT_TRUE(loaded->scene->contains(otherFlag));
    EXPECT_EQ(loaded->scene->registry().get<Armour>(otherFlag).wearer, otherTurret);
}
} // namespace Meow2::Assets
