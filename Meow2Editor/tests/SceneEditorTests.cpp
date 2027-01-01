/// @file
/// @brief Tests for SceneEditor: entity and component commands with undo, and the queries (offscreen, no GPU).

#include "EditorTestRig.h"

#include <Meow2/Audio/AudioComponents.h>
#include <Meow2/Audio/AudioTypes.h>
#include <Meow2/GameUi/UiComponents.h>
#include <Meow2/Graphics/Renderer/Sprites.h>
#include <Meow2/Scene/Camera.h>
#include <Meow2/Scene/Environment.h>

#include <QJsonArray>
#include <QJsonObject>

namespace
{
using namespace Qt::StringLiterals;
using SceneEditorTest = Meow2::Tests::EditorTest;

/// @brief Runs a command that must succeed and returns its result.
QJsonObject ok(Meow2::Editor::EditorCommandRegistry& commands, QStringView name, const QJsonObject& parameters = {})
{
    const Meow2::Result<QJsonValue> ran = commands.execute(name, parameters);
    EXPECT_TRUE(ran) << name.toString().toStdString() << ": " << (ran ? "" : ran.error().message);
    return ran ? ran->toObject() : QJsonObject{};
}

/// @brief The entity with an ID.
entt::entity entityOf(Meow2::Editor::GameWorld& world, const QString& id)
{
    const Meow2::Result<Meow2::Uuid> uuid = Meow2::Uuid::parse(id.toStdString());
    if (!uuid)
    {
        return entt::null;
    }
    return world.scene().find(Meow2::EntityId{*uuid}).value_or(entt::entity{entt::null});
}
} // namespace

TEST_F(SceneEditorTest, CreateDeleteUndoKeepsIds)
{
    const QString parent = ok(m_commands, u"entity.create", {{u"name"_s, u"Car"_s}}).value(u"id").toString();
    const QString child =
        ok(m_commands, u"entity.create", {{u"name"_s, u"Wheel"_s}, {u"parent"_s, parent}}).value(u"id").toString();
    ok(m_commands, u"component.add", {{u"id"_s, child}, {u"component"_s, u"Camera"_s}});
    ASSERT_TRUE(entityOf(m_world, child) != entt::null);
    const std::size_t before = m_world.scene().entityCount();

    ok(m_commands, u"entity.delete", {{u"id"_s, parent}});
    EXPECT_EQ(m_world.scene().entityCount(), before - 2) << "the child goes with its parent";
    EXPECT_TRUE(entityOf(m_world, child) == entt::null);

    ASSERT_TRUE(m_commands.execute(u"edit.undo"));
    const entt::entity wheel = entityOf(m_world, child);
    ASSERT_TRUE(wheel != entt::null) << "the same ID";
    EXPECT_EQ(m_world.scene().registry().get<Meow2::Scene::NameComponent>(wheel).name, "Wheel");
    EXPECT_TRUE(m_world.scene().registry().all_of<Meow2::Scene::Camera>(wheel)) << "its components";
    EXPECT_EQ(m_world.scene().registry().get<Meow2::Scene::Parent>(wheel).entity, entityOf(m_world, parent))
        << "and its parent";
    m_world.update(nullptr); // the hierarchy copes with what came back

    ASSERT_TRUE(m_commands.execute(u"edit.redo"));
    EXPECT_TRUE(entityOf(m_world, parent) == entt::null);
    ASSERT_TRUE(m_commands.execute(u"edit.undo")); // the delete
    ASSERT_TRUE(m_commands.execute(u"edit.undo")); // the camera
    ASSERT_TRUE(m_commands.execute(u"edit.undo")); // the child
    EXPECT_TRUE(entityOf(m_world, child) == entt::null);
    ASSERT_TRUE(m_commands.execute(u"edit.redo"));
    EXPECT_TRUE(entityOf(m_world, child) != entt::null) << "recreated with the ID it had";
}

TEST_F(SceneEditorTest, DuplicateCopiesTheSubtree)
{
    const QString parent = ok(m_commands, u"entity.create", {{u"name"_s, u"Tree"_s}}).value(u"id").toString();
    ok(m_commands, u"entity.create", {{u"name"_s, u"Branch"_s}, {u"parent"_s, parent}});
    ok(m_commands, u"component.setField",
       {{u"id"_s, parent},
        {u"component"_s, u"LocalTransform"_s},
        {u"field"_s, u"position"_s},
        {u"value"_s, QJsonArray{1.0, 2.0, 3.0}}});
    const std::size_t before = m_world.scene().entityCount();

    const QString copy = ok(m_commands, u"entity.duplicate", {{u"id"_s, parent}}).value(u"id").toString();
    EXPECT_NE(copy, parent);
    EXPECT_EQ(m_world.scene().entityCount(), before + 2);
    const QJsonObject copied = ok(m_commands, u"entity.get", {{u"id"_s, copy}});
    EXPECT_EQ(copied.value(u"name").toString(), u"Tree"_s);
    const QJsonObject transform = copied.value(u"components").toArray().at(0).toObject();
    EXPECT_EQ(transform.value(u"fields").toObject().value(u"position").toArray(), (QJsonArray{1.0, 2.0, 3.0}));

    // The copy's child hangs under the copy, not under the original.
    const QJsonArray roots = ok(m_commands, u"scene.hierarchy").value(u"entities").toArray();
    bool found = false;
    for (const QJsonValue& root : roots)
    {
        if (root.toObject().value(u"id").toString() == copy)
        {
            found = true;
            const QJsonArray children = root.toObject().value(u"children").toArray();
            ASSERT_EQ(children.size(), 1);
            EXPECT_EQ(children.at(0).toObject().value(u"name").toString(), u"Branch"_s);
        }
    }
    EXPECT_TRUE(found);
    ASSERT_TRUE(m_commands.execute(u"edit.undo"));
    EXPECT_EQ(m_world.scene().entityCount(), before);
}

TEST_F(SceneEditorTest, RenameAndReparent)
{
    const QString a = ok(m_commands, u"entity.create", {{u"name"_s, u"A"_s}}).value(u"id").toString();
    const QString b = ok(m_commands, u"entity.create", {{u"name"_s, u"B"_s}}).value(u"id").toString();
    ok(m_commands, u"entity.rename", {{u"id"_s, a}, {u"name"_s, u"Renamed"_s}});
    EXPECT_EQ(ok(m_commands, u"entity.get", {{u"id"_s, a}}).value(u"name").toString(), u"Renamed"_s);
    ASSERT_TRUE(m_commands.execute(u"edit.undo"));
    EXPECT_EQ(ok(m_commands, u"entity.get", {{u"id"_s, a}}).value(u"name").toString(), u"A"_s);

    ok(m_commands, u"entity.setParent", {{u"id"_s, b}, {u"parent"_s, a}});
    EXPECT_EQ(ok(m_commands, u"entity.get", {{u"id"_s, b}}).value(u"parent").toString(), a);
    EXPECT_FALSE(m_commands.execute(u"entity.setParent", {{u"id"_s, a}, {u"parent"_s, b}}))
        << "A can't hang under its own child";
    EXPECT_FALSE(m_commands.execute(u"entity.setParent", {{u"id"_s, a}, {u"parent"_s, a}}));
    ASSERT_TRUE(m_commands.execute(u"edit.undo"));
    EXPECT_TRUE(ok(m_commands, u"entity.get", {{u"id"_s, b}}).value(u"parent").toString().isEmpty())
        << "back at the root";
    EXPECT_FALSE(m_commands.execute(u"entity.rename", {{u"id"_s, u"not an id"_s}, {u"name"_s, u"X"_s}}));
}

TEST_F(SceneEditorTest, ComponentsAddRemoveSetField)
{
    const QString id = ok(m_commands, u"entity.create", {{u"name"_s, u"Thing"_s}}).value(u"id").toString();
    const entt::entity entity = entityOf(m_world, id);
    ok(m_commands, u"component.add", {{u"id"_s, id}, {u"component"_s, u"Camera"_s}});
    EXPECT_FALSE(m_commands.execute(u"component.add", {{u"id"_s, id}, {u"component"_s, u"Camera"_s}})) << "twice";
    EXPECT_FALSE(m_commands.execute(u"component.add", {{u"id"_s, id}, {u"component"_s, u"Parent"_s}}))
        << "parents through entity.setParent";
    EXPECT_FALSE(m_commands.execute(u"component.add", {{u"id"_s, id}, {u"component"_s, u"Nonsense"_s}}));

    ok(m_commands, u"component.setField",
       {{u"id"_s, id}, {u"component"_s, u"Camera"_s}, {u"field"_s, u"nearZ"_s}, {u"value"_s, 0.5}});
    EXPECT_FLOAT_EQ(m_world.scene().registry().get<Meow2::Scene::Camera>(entity).lens.nearZ, 0.5F);
    EXPECT_FALSE(m_commands.execute(
        u"component.setField",
        {{u"id"_s, id}, {u"component"_s, u"Camera"_s}, {u"field"_s, u"nearZ"_s}, {u"value"_s, u"far"_s}}))
        << "wrong shape";
    EXPECT_FALSE(m_commands.execute(
        u"component.setField",
        {{u"id"_s, id}, {u"component"_s, u"Camera"_s}, {u"field"_s, u"projection"_s}, {u"value"_s, u"fisheye"_s}}))
        << "not one of the enum's values";

    ok(m_commands, u"component.remove", {{u"id"_s, id}, {u"component"_s, u"Camera"_s}});
    EXPECT_FALSE(m_world.scene().registry().all_of<Meow2::Scene::Camera>(entity));
    ASSERT_TRUE(m_commands.execute(u"edit.undo"));
    ASSERT_TRUE(m_world.scene().registry().all_of<Meow2::Scene::Camera>(entity));
    EXPECT_FLOAT_EQ(m_world.scene().registry().get<Meow2::Scene::Camera>(entity).lens.nearZ, 0.5F)
        << "removed and put back with its values";
    ASSERT_TRUE(m_commands.execute(u"edit.undo")); // the near plane
    EXPECT_FLOAT_EQ(m_world.scene().registry().get<Meow2::Scene::Camera>(entity).lens.nearZ, 0.1F);

    // A transform edit moves the world transform at the next update.
    ok(m_commands, u"component.setField",
       {{u"id"_s, id},
        {u"component"_s, u"LocalTransform"_s},
        {u"field"_s, u"position"_s},
        {u"value"_s, QJsonArray{0.0, 7.0, 0.0}}});
    m_world.update(nullptr);
    EXPECT_FLOAT_EQ(m_world.scene().registry().get<Meow2::Scene::WorldTransform>(entity).matrix._42, 7.0F);

    // A transform with children stays.
    ok(m_commands, u"entity.create", {{u"name"_s, u"Child"_s}, {u"parent"_s, id}});
    EXPECT_FALSE(m_commands.execute(u"component.remove", {{u"id"_s, id}, {u"component"_s, u"LocalTransform"_s}}));
}

// #254 T10: sprites through the same commands as every component (so the Inspector and MCP have them): listed with
// their fields and enum values, added, edited and undone.
TEST_F(SceneEditorTest, SpriteComponentsThroughCommands)
{
    const QJsonArray components = ok(m_commands, u"component.list").value(u"components").toArray();
    QJsonObject sprite;
    bool animation = false;
    for (const QJsonValue& component : components)
    {
        const QString name = component.toObject().value(u"name").toString();
        sprite = name == u"SpriteRenderer"_s ? component.toObject() : sprite;
        animation = animation || name == u"SpriteAnimation"_s;
    }
    ASSERT_FALSE(sprite.isEmpty()) << "SpriteRenderer is listed";
    EXPECT_TRUE(animation) << "and SpriteAnimation";
    bool filterListed = false;
    for (const QJsonValue& field : sprite.value(u"fields").toArray())
    {
        if (field.toObject().value(u"name").toString() == u"filter"_s)
        {
            filterListed = true;
            EXPECT_EQ(field.toObject().value(u"values").toArray(), (QJsonArray{u"linear"_s, u"nearest"_s}));
        }
    }
    EXPECT_TRUE(filterListed);

    const QString id = ok(m_commands, u"entity.create", {{u"name"_s, u"Hero"_s}}).value(u"id").toString();
    const entt::entity entity = entityOf(m_world, id);
    ok(m_commands, u"component.add", {{u"id"_s, id}, {u"component"_s, u"SpriteRenderer"_s}});
    ok(m_commands, u"component.add", {{u"id"_s, id}, {u"component"_s, u"SpriteAnimation"_s}});
    const QString texture = QString::fromStdString(m_ids.next<Meow2::IdKind::Asset>().uuid().toString());
    ok(m_commands, u"component.setField",
       {{u"id"_s, id}, {u"component"_s, u"SpriteRenderer"_s}, {u"field"_s, u"texture"_s}, {u"value"_s, texture}});
    ok(m_commands, u"component.setField",
       {{u"id"_s, id}, {u"component"_s, u"SpriteRenderer"_s}, {u"field"_s, u"filter"_s}, {u"value"_s, u"nearest"_s}});
    ok(m_commands, u"component.setField",
       {{u"id"_s, id}, {u"component"_s, u"SpriteAnimation"_s}, {u"field"_s, u"columns"_s}, {u"value"_s, 8}});
    const auto& registry = m_world.scene().registry();
    EXPECT_EQ(registry.get<Meow2::Renderer::SpriteRenderer>(entity).texture.uuid().toString(), texture.toStdString());
    EXPECT_EQ(registry.get<Meow2::Renderer::SpriteRenderer>(entity).filter, Meow2::Renderer::SpriteFilter::Nearest);
    EXPECT_EQ(registry.get<Meow2::Renderer::SpriteAnimation>(entity).columns, 8);
    EXPECT_FALSE(m_commands.execute(
        u"component.setField",
        {{u"id"_s, id}, {u"component"_s, u"SpriteRenderer"_s}, {u"field"_s, u"drawMode"_s}, {u"value"_s, u"tiled"_s}}))
        << "not one of the draw modes";
    ASSERT_TRUE(m_commands.execute(u"edit.undo")); // the columns
    ASSERT_TRUE(m_commands.execute(u"edit.undo")); // the filter
    EXPECT_EQ(registry.get<Meow2::Renderer::SpriteRenderer>(entity).filter, Meow2::Renderer::SpriteFilter::Linear);
    EXPECT_EQ(registry.get<Meow2::Renderer::SpriteAnimation>(entity).columns, 1);

    // Without a GPU scene nothing is gathered; the world keeps no sprites.
    m_world.update(nullptr);
    EXPECT_EQ(Meow2::Renderer::spriteQuadCount(m_world.sprites()), 0U);
}

TEST_F(SceneEditorTest, QueriesDescribeTheScene)
{
    const QJsonArray components = ok(m_commands, u"component.list").value(u"components").toArray();
    bool sawTransform = false;
    for (const QJsonValue& component : components)
    {
        if (component.toObject().value(u"name").toString() != u"LocalTransform"_s)
        {
            continue;
        }
        sawTransform = true;
        const QJsonArray fields = component.toObject().value(u"fields").toArray();
        EXPECT_EQ(fields.at(0).toObject().value(u"type").toString(), u"vec3"_s);
        EXPECT_EQ(fields.at(1).toObject().value(u"type").toString(), u"quat"_s);
        EXPECT_EQ(fields.at(3).toObject().value(u"values").toArray(),
                  (QJsonArray{u"auto"_s, u"static"_s, u"movable"_s}));
    }
    EXPECT_TRUE(sawTransform);

    const QString id = ok(m_commands, u"entity.create", {{u"name"_s, u"Picked"_s}}).value(u"id").toString();
    ok(m_commands, u"selection.set", {{u"ids"_s, QJsonArray{id}}});
    EXPECT_EQ(ok(m_commands, u"selection.get").value(u"ids").toArray(), (QJsonArray{id}));
    EXPECT_FALSE(m_history.undoLabels().contains(u"selection.set"_s)) << "selecting isn't an undo step";
    EXPECT_FALSE(m_commands.execute(u"selection.set", {{u"ids"_s, QJsonArray{u"nope"_s}}}));
    ok(m_commands, u"entity.delete", {{u"id"_s, id}});
    EXPECT_TRUE(ok(m_commands, u"selection.get").value(u"ids").toArray().isEmpty())
        << "a deleted entity isn't selected";
}

// #228: the gizmos' command: previews while dragging aren't recorded; the last step undoes back to `from`.
TEST_F(SceneEditorTest, SetTransformCommand)
{
    const QString id = ok(m_commands, u"entity.create", {{u"name"_s, u"Box"_s}}).value(u"id").toString();
    const auto local = [this, &id]
    {
        return m_world.scene().registry().get<Meow2::Scene::LocalTransform>(entityOf(m_world, id)).value;
    };
    const qsizetype stepsBefore = m_history.undoLabels().size(); // Qt sizes are signed

    // Only what's given changes.
    ok(m_commands, u"entity.setTransform", {{u"id"_s, id}, {u"position"_s, QJsonArray{1.0, 2.0, 3.0}}});
    EXPECT_FLOAT_EQ(local().position.y, 2.0F);
    EXPECT_FLOAT_EQ(local().scale.x, 1.0F) << "scale kept";
    EXPECT_EQ(m_history.undoLabels().size(), stepsBefore + 1);

    // A drag: previews move it without steps; the last step names where it began.
    const QJsonObject start{{u"position"_s, QJsonArray{1.0, 2.0, 3.0}},
                            {u"rotation"_s, QJsonArray{0.0, 0.0, 0.0, 1.0}},
                            {u"scale"_s, QJsonArray{1.0, 1.0, 1.0}}};
    const std::uint64_t revision = m_world.revision();
    for (const double x : {1.5, 2.0, 2.5})
    {
        ok(m_commands, u"entity.setTransform",
           {{u"id"_s, id}, {u"position"_s, QJsonArray{x, 2.0, 3.0}}, {u"preview"_s, true}});
    }
    EXPECT_EQ(m_world.revision(), revision) << "previews don't rebuild the docks every frame";
    EXPECT_FLOAT_EQ(local().position.x, 2.5F);
    EXPECT_EQ(m_history.undoLabels().size(), stepsBefore + 1) << "previews aren't recorded";
    ok(m_commands, u"entity.setTransform",
       {{u"id"_s, id},
        {u"position"_s, QJsonArray{3.0, 2.0, 3.0}},
        {u"rotation"_s, QJsonArray{0.0, 0.0, 0.0, 2.0}},
        {u"from"_s, start}});
    EXPECT_FLOAT_EQ(local().position.x, 3.0F);
    EXPECT_FLOAT_EQ(local().rotation.w, 1.0F) << "rotations are normalised";
    EXPECT_EQ(m_history.undoLabels().size(), stepsBefore + 2) << "one step for the drag";
    ASSERT_TRUE(m_commands.execute(u"edit.undo"));
    EXPECT_FLOAT_EQ(local().position.x, 1.0F) << "undo goes back to where the drag began, not the last preview";
    ASSERT_TRUE(m_commands.execute(u"edit.redo"));
    EXPECT_FLOAT_EQ(local().position.x, 3.0F);

    // The world transform follows at the next update.
    m_world.update(nullptr);
    const Meow2::Math::Mat4& world =
        m_world.scene().registry().get<Meow2::Scene::WorldTransform>(entityOf(m_world, id)).matrix;
    EXPECT_FLOAT_EQ(world._41, 3.0F);

    // Wrong shapes are refused and change nothing.
    EXPECT_FALSE(m_commands.execute(u"entity.setTransform", {{u"id"_s, id}, {u"position"_s, QJsonArray{1.0, 2.0}}}));
    EXPECT_FALSE(
        m_commands.execute(u"entity.setTransform", {{u"id"_s, id}, {u"rotation"_s, QJsonArray{0.0, 0.0, 0.0, 0.0}}}));
    EXPECT_FALSE(
        m_commands.execute(u"entity.setTransform", {{u"id"_s, id}, {u"scale"_s, QJsonArray{1.0, u"a"_s, 1.0}}}));
    EXPECT_FALSE(
        m_commands.execute(u"entity.setTransform", {{u"id"_s, u"nope"_s}, {u"position"_s, QJsonArray{0.0, 0.0, 0.0}}}));
    EXPECT_FLOAT_EQ(local().position.x, 3.0F);
}

// Owner request (#229): the Environment is a scene setting, not an entity: its own commands, undoable, and never a
// component to add.
TEST_F(SceneEditorTest, EnvironmentIsASceneSetting)
{
    m_world.newScene();
    EXPECT_TRUE(Meow2::Scene::hasEnvironment(m_world.scene()));
    EXPECT_FALSE(Meow2::Scene::findEnvironment(m_world.scene())) << "no Environment entity in a new scene";

    const QJsonObject list = ok(m_commands, u"component.list");
    bool listedAsComponent = false;
    for (const QJsonValue& entry : list.value(u"components").toArray())
    {
        listedAsComponent = listedAsComponent || entry.toObject().value(u"name").toString() == u"Environment"_s;
    }
    EXPECT_FALSE(listedAsComponent);
    // The Environment and Navigation, and the audio buses' mixes (MasterBus … VoiceBus, AudioComponents.h).
    ASSERT_EQ(list.value(u"settings").toArray().size(), 2 + static_cast<qsizetype>(Meow2::Audio::c_busCount));
    EXPECT_EQ(list.value(u"settings").toArray().at(0).toObject().value(u"name").toString(), u"Environment"_s);

    const QString id = ok(m_commands, u"entity.create", {{u"name"_s, u"Box"_s}}).value(u"id").toString();
    EXPECT_FALSE(m_commands.execute(u"component.add", {{u"id"_s, id}, {u"component"_s, u"Environment"_s}}))
        << "a setting isn't added to entities";

    EXPECT_DOUBLE_EQ(ok(m_commands, u"scene.settings").value(u"Environment")[u"sunElevation"].toDouble(), 55.0)
        << "a new scene starts in daylight (c_newSceneEnvironment)";
    EXPECT_DOUBLE_EQ(ok(m_commands, u"scene.settings").value(u"Environment")[u"exposure"].toDouble(), 2.5);
    const std::uint64_t revision = m_world.revision();
    ok(m_commands, u"scene.setSetting",
       {{u"setting"_s, u"Environment"_s}, {u"field"_s, u"sunElevation"_s}, {u"value"_s, 60.0}});
    EXPECT_FLOAT_EQ(Meow2::Scene::environment(m_world.scene()).sunElevation, 60.0F);
    EXPECT_GT(m_world.revision(), revision) << "the docks and the viewports follow";
    ASSERT_TRUE(m_commands.execute(u"edit.undo"));
    EXPECT_FLOAT_EQ(Meow2::Scene::environment(m_world.scene()).sunElevation, 55.0F);
    // A drag: previews record nothing and don't rebuild the docks; the last value undoes to where it began.
    const std::uint64_t settled = m_world.revision();
    const qsizetype steps = m_history.undoLabels().size();
    ok(m_commands, u"scene.setSetting",
       {{u"setting"_s, u"Environment"_s}, {u"field"_s, u"sunElevation"_s}, {u"value"_s, 20.0}, {u"preview"_s, true}});
    EXPECT_FLOAT_EQ(Meow2::Scene::environment(m_world.scene()).sunElevation, 20.0F);
    EXPECT_EQ(m_world.revision(), settled);
    EXPECT_EQ(m_history.undoLabels().size(), steps);
    ok(m_commands, u"scene.setSetting",
       {{u"setting"_s, u"Environment"_s}, {u"field"_s, u"sunElevation"_s}, {u"value"_s, 30.0}, {u"from"_s, 55.0}});
    ASSERT_TRUE(m_commands.execute(u"edit.undo"));
    EXPECT_FLOAT_EQ(Meow2::Scene::environment(m_world.scene()).sunElevation, 55.0F);
    EXPECT_FALSE(m_commands.execute(
        u"scene.setSetting",
        {{u"setting"_s, u"Environment"_s}, {u"field"_s, u"sunElevation"_s}, {u"value"_s, u"high"_s}}));
    EXPECT_FALSE(m_commands.execute(
        u"scene.setSetting",
        {{u"setting"_s, u"Environment"_s}, {u"field"_s, u"sunElevation"_s}, {u"value"_s, 1.0}, {u"from"_s, u"low"_s}}));
    EXPECT_FALSE(m_commands.execute(u"scene.setSetting",
                                    {{u"setting"_s, u"Weather"_s}, {u"field"_s, u"rain"_s}, {u"value"_s, 1.0}}));
}

// #258 T5: the tilemap commands set, fill and resize cells in one undo step each, tilemap.get reads them back, and
// cells outside the map are refused; the tiles field is an int list through component.setField.
// #351: a ready-made sky changes only the sky, in one step.
TEST_F(SceneEditorTest, SkiesAreUndoable)
{
    m_world.newScene();
    ok(m_commands, u"scene.setSetting",
       {{u"setting"_s, u"Environment"_s}, {u"field"_s, u"fogDensity"_s}, {u"value"_s, 0.25}});
    const std::uint64_t revision = m_world.revision();
    const qsizetype steps = m_history.undoLabels().size();
    ok(m_commands, u"scene.setSky", {{u"preset"_s, u"space"_s}});
    Meow2::Scene::Environment sky = Meow2::Scene::environment(m_world.scene());
    EXPECT_EQ(sky.sky, Meow2::Scene::SkyKind::Space);
    EXPECT_GT(sky.nebula, 0.0F);
    EXPECT_FLOAT_EQ(sky.fogDensity, 0.25F) << "the rest stays";
    EXPECT_GT(m_world.revision(), revision);
    EXPECT_EQ(m_history.undoLabels().size(), steps + 1);
    ok(m_commands, u"scene.setSky", {{u"preset"_s, u"night"_s}});
    EXPECT_LT(Meow2::Scene::environment(m_world.scene()).sunElevation, 0.0F);
    ASSERT_TRUE(m_commands.execute(u"edit.undo"));
    ASSERT_TRUE(m_commands.execute(u"edit.undo"));
    sky = Meow2::Scene::environment(m_world.scene());
    EXPECT_EQ(sky.sky, Meow2::Scene::SkyKind::Planet);
    EXPECT_FLOAT_EQ(sky.sunElevation, 55.0F);
    EXPECT_FLOAT_EQ(sky.fogDensity, 0.25F);
    ASSERT_TRUE(m_commands.execute(u"edit.redo"));
    EXPECT_EQ(Meow2::Scene::environment(m_world.scene()).sky, Meow2::Scene::SkyKind::Space);
    EXPECT_FALSE(m_commands.execute(u"scene.setSky", {{u"preset"_s, u"dawn"_s}}));
}

// #351: a made-up sky comes back from its seed, and can keep the colours chosen by hand.
TEST_F(SceneEditorTest, SkiesAreRandomized)
{
    m_world.newScene();
    ok(m_commands, u"scene.setSky", {{u"preset"_s, u"space"_s}});
    const Meow2::Scene::Environment before = Meow2::Scene::environment(m_world.scene());
    ok(m_commands, u"scene.randomizeSky", {{u"seed"_s, 42}, {u"keepColors"_s, true}});
    Meow2::Scene::Environment sky = Meow2::Scene::environment(m_world.scene());
    EXPECT_EQ(sky.skySeed, 42U);
    EXPECT_TRUE(Meow2::Math::nearlyEqual(sky.nebulaColor, before.nebulaColor));
    ok(m_commands, u"scene.randomizeSky", {{u"seed"_s, 42}});
    sky = Meow2::Scene::environment(m_world.scene());
    EXPECT_FALSE(Meow2::Math::nearlyEqual(sky.nebulaColor, before.nebulaColor));
    EXPECT_EQ(sky.sky, Meow2::Scene::SkyKind::Space);
    EXPECT_FLOAT_EQ(sky.sunElevation, before.sunElevation);
    ok(m_commands, u"scene.randomizeSky", {});
    ok(m_commands, u"scene.randomizeSky", {{u"seed"_s, 42}});
    EXPECT_TRUE(Meow2::Math::nearlyEqual(Meow2::Scene::environment(m_world.scene()).nebulaColor, sky.nebulaColor))
        << "the same seed, the same sky";
    for (int i = 0; i < 4; ++i)
    {
        ASSERT_TRUE(m_commands.execute(u"edit.undo"));
    }
    EXPECT_EQ(Meow2::Scene::environment(m_world.scene()).skySeed, before.skySeed);
    EXPECT_FALSE(m_commands.execute(u"scene.randomizeSky", {{u"seed"_s, -1}}));
}

TEST_F(SceneEditorTest, TilemapCommands)
{
    const QString id = ok(m_commands, u"entity.create", {{u"name"_s, u"Level"_s}}).value(u"id").toString();
    EXPECT_FALSE(m_commands.execute(u"tilemap.get", {{u"id"_s, id}})) << "no Tilemap yet";
    ok(m_commands, u"component.add", {{u"id"_s, id}, {u"component"_s, u"Tilemap"_s}});
    ok(m_commands, u"component.setField",
       {{u"id"_s, id}, {u"component"_s, u"Tilemap"_s}, {u"field"_s, u"width"_s}, {u"value"_s, 4}});
    ok(m_commands, u"component.setField",
       {{u"id"_s, id}, {u"component"_s, u"Tilemap"_s}, {u"field"_s, u"height"_s}, {u"value"_s, 3}});
    ok(m_commands, u"component.setField",
       {{u"id"_s, id}, {u"component"_s, u"Tilemap"_s}, {u"field"_s, u"tiles"_s}, {u"value"_s, QJsonArray{2, -1, 5}}});
    EXPECT_FALSE(m_commands.execute(
        u"component.setField",
        {{u"id"_s, id}, {u"component"_s, u"Tilemap"_s}, {u"field"_s, u"tiles"_s}, {u"value"_s, QJsonArray{1.5}}}))
        << "tiles are whole numbers";
    const auto& registry = m_world.scene().registry();
    const entt::entity entity = entityOf(m_world, id);
    EXPECT_EQ(registry.get<Meow2::Renderer::Tilemap>(entity).tiles, (std::vector<std::int32_t>{2, -1, 5}));

    ok(m_commands, u"tilemap.fill",
       {{u"id"_s, id}, {u"column"_s, 0}, {u"row"_s, 2}, {u"width"_s, 4}, {u"height"_s, 1}, {u"tile"_s, 7}});
    ok(m_commands, u"tilemap.setTiles",
       {{u"id"_s, id},
        {u"tiles"_s, QJsonArray{QJsonObject{{u"column"_s, 3}, {u"row"_s, 1}, {u"tile"_s, 9}},
                                QJsonObject{{u"column"_s, 0}, {u"row"_s, 0}, {u"tile"_s, -1}}}}});
    const QJsonObject got = ok(m_commands, u"tilemap.get", {{u"id"_s, id}});
    EXPECT_EQ(got.value(u"width").toInt(), 4);
    EXPECT_EQ(got.value(u"rows").toArray(),
              (QJsonArray{QJsonArray{-1, -1, 5, -1}, QJsonArray{-1, -1, -1, 9}, QJsonArray{7, 7, 7, 7}}));

    EXPECT_FALSE(m_commands.execute(
        u"tilemap.setTiles",
        {{u"id"_s, id}, {u"tiles"_s, QJsonArray{QJsonObject{{u"column"_s, 4}, {u"row"_s, 0}, {u"tile"_s, 1}}}}}))
        << "outside the map";
    EXPECT_FALSE(m_commands.execute(
        u"tilemap.fill",
        {{u"id"_s, id}, {u"column"_s, 2}, {u"row"_s, 0}, {u"width"_s, 3}, {u"height"_s, 1}, {u"tile"_s, 1}}))
        << "runs off the right";

    // Resizing keeps every tile in its cell.
    ok(m_commands, u"tilemap.resize", {{u"id"_s, id}, {u"width"_s, 2}, {u"height"_s, 4}});
    EXPECT_EQ(ok(m_commands, u"tilemap.get", {{u"id"_s, id}}).value(u"rows").toArray(),
              (QJsonArray{QJsonArray{-1, -1}, QJsonArray{-1, -1}, QJsonArray{7, 7}, QJsonArray{-1, -1}}));

    ASSERT_TRUE(m_commands.execute(u"edit.undo")); // the resize
    EXPECT_EQ(registry.get<Meow2::Renderer::Tilemap>(entity).width, 4);
    ASSERT_TRUE(m_commands.execute(u"edit.undo")); // the cells
    ASSERT_TRUE(m_commands.execute(u"edit.undo")); // the fill
    EXPECT_EQ(registry.get<Meow2::Renderer::Tilemap>(entity).tiles, (std::vector<std::int32_t>{2, -1, 5}));
    ASSERT_TRUE(m_commands.execute(u"edit.redo"));
    EXPECT_EQ(Meow2::Renderer::tileAt(registry.get<Meow2::Renderer::Tilemap>(entity), 1, 2), 7);
}

// #262 T2: component.setField previews apply without an undo step or a rebuild of the docks; the final call with
// `from` is one step whose undo goes back to `from`.
TEST_F(SceneEditorTest, SetFieldPreviewAndFrom)
{
    const QString id = ok(m_commands, u"entity.create", {{u"name"_s, u"Crate"_s}}).value(u"id").toString();
    const entt::entity crate = entityOf(m_world, id);
    const auto x = [this, crate]
    {
        return m_world.scene().registry().get<Meow2::Scene::LocalTransform>(crate).value.position.x;
    };
    const auto set = [this, &id](const QJsonObject& extra)
    {
        QJsonObject parameters{{u"id"_s, id}, {u"component"_s, u"LocalTransform"_s}, {u"field"_s, u"position"_s}};
        for (auto it = extra.begin(); it != extra.end(); ++it)
        {
            parameters.insert(it.key(), it.value());
        }
        return m_commands.execute(u"component.setField", parameters);
    };
    const qsizetype steps = m_history.undoLabels().size();
    const std::uint64_t revision = m_world.revision();
    for (const double at : {1.0, 2.0, 3.0})
    {
        ASSERT_TRUE(set({{u"value"_s, QJsonArray{at, 0.0, 0.0}}, {u"preview"_s, true}}));
    }
    EXPECT_FLOAT_EQ(x(), 3.0F) << "applied";
    EXPECT_EQ(m_history.undoLabels().size(), steps) << "no undo steps";
    EXPECT_EQ(m_world.revision(), revision) << "the docks aren't told (no rebuild under a drag)";

    ASSERT_TRUE(set({{u"value"_s, QJsonArray{4.0, 0.0, 0.0}}, {u"from"_s, QJsonArray{0.0, 0.0, 0.0}}}));
    EXPECT_EQ(m_history.undoLabels().size(), steps + 1);
    EXPECT_NE(m_world.revision(), revision);
    ASSERT_TRUE(m_commands.execute(u"edit.undo"));
    EXPECT_FLOAT_EQ(x(), 0.0F) << "to `from`, not to the last preview";
    ASSERT_TRUE(m_commands.execute(u"edit.redo"));
    EXPECT_FLOAT_EQ(x(), 4.0F);

    EXPECT_FALSE(set({{u"value"_s, QJsonArray{5.0, 0.0, 0.0}}, {u"from"_s, u"left"_s}})) << "from shaped as the value";
    EXPECT_FLOAT_EQ(x(), 4.0F) << "nothing changed";
}

// #263 T2: tilemap.floodFill fills the side-joined region of the clicked cell's tile and nothing else, one undo
// step, none when it's already that tile; tilemap.setTiles previews take no steps, and the final call with `from`
// undoes to it.
TEST_F(SceneEditorTest, TilemapFloodFillAndStrokes)
{
    const QString id = ok(m_commands, u"entity.create", {{u"name"_s, u"Level"_s}}).value(u"id").toString();
    ok(m_commands, u"component.add", {{u"id"_s, id}, {u"component"_s, u"Tilemap"_s}});
    ok(m_commands, u"tilemap.resize", {{u"id"_s, id}, {u"width"_s, 4}, {u"height"_s, 3}});
    const QJsonArray start{1, 1, 2, -1, 1, 2, 2, -1, 1, 1, 1, -1};
    ok(m_commands, u"component.setField",
       {{u"id"_s, id}, {u"component"_s, u"Tilemap"_s}, {u"field"_s, u"tiles"_s}, {u"value"_s, start}});
    const auto rows = [this, &id]
    {
        return ok(m_commands, u"tilemap.get", {{u"id"_s, id}}).value(u"rows").toArray();
    };

    const qsizetype steps = m_history.undoLabels().size();
    ok(m_commands, u"tilemap.floodFill", {{u"id"_s, id}, {u"column"_s, 0}, {u"row"_s, 0}, {u"tile"_s, 5}});
    EXPECT_EQ(rows(), (QJsonArray{QJsonArray{5, 5, 2, -1}, QJsonArray{5, 2, 2, -1}, QJsonArray{5, 5, 5, -1}}))
        << "the 1s joined by sides; the 2s untouched";
    EXPECT_EQ(m_history.undoLabels().size(), steps + 1);
    ok(m_commands, u"tilemap.floodFill", {{u"id"_s, id}, {u"column"_s, 3}, {u"row"_s, 1}, {u"tile"_s, 7}});
    EXPECT_EQ(rows().at(2).toArray(), (QJsonArray{5, 5, 5, 7})) << "an empty region fills too";
    ok(m_commands, u"tilemap.floodFill", {{u"id"_s, id}, {u"column"_s, 2}, {u"row"_s, 0}, {u"tile"_s, 2}});
    EXPECT_EQ(m_history.undoLabels().size(), steps + 2) << "already that tile: no step";
    EXPECT_FALSE(
        m_commands.execute(u"tilemap.floodFill", {{u"id"_s, id}, {u"column"_s, 4}, {u"row"_s, 0}, {u"tile"_s, 1}}))
        << "outside the map";
    ASSERT_TRUE(m_commands.execute(u"edit.undo"));
    ASSERT_TRUE(m_commands.execute(u"edit.undo"));
    EXPECT_EQ(rows().at(0).toArray(), (QJsonArray{1, 1, 2, -1}));

    // A stroke: previews, then every cell again with `from`.
    const std::uint64_t revision = m_world.revision();
    ok(m_commands, u"tilemap.setTiles",
       {{u"id"_s, id},
        {u"tiles"_s, QJsonArray{QJsonObject{{u"column"_s, 3}, {u"row"_s, 0}, {u"tile"_s, 9}}}},
        {u"preview"_s, true}});
    ok(m_commands, u"tilemap.setTiles",
       {{u"id"_s, id},
        {u"tiles"_s, QJsonArray{QJsonObject{{u"column"_s, 3}, {u"row"_s, 1}, {u"tile"_s, 9}}}},
        {u"preview"_s, true}});
    EXPECT_EQ(m_history.undoLabels().size(), steps) << "previews take no steps";
    EXPECT_EQ(m_world.revision(), revision) << "nor tell the docks";
    EXPECT_EQ(rows().at(1).toArray(), (QJsonArray{1, 2, 2, 9}));
    ok(m_commands, u"tilemap.setTiles",
       {{u"id"_s, id},
        {u"tiles"_s, QJsonArray{QJsonObject{{u"column"_s, 3}, {u"row"_s, 0}, {u"tile"_s, 9}},
                                QJsonObject{{u"column"_s, 3}, {u"row"_s, 1}, {u"tile"_s, 9}}}},
        {u"from"_s, start}});
    EXPECT_EQ(m_history.undoLabels().size(), steps + 1);
    ASSERT_TRUE(m_commands.execute(u"edit.undo"));
    EXPECT_EQ(rows().at(0).toArray(), (QJsonArray{1, 1, 2, -1})) << "back to `from`, not the last preview";
    EXPECT_EQ(rows().at(1).toArray(), (QJsonArray{1, 2, 2, -1}));
    EXPECT_FALSE(m_commands.execute(u"tilemap.setTiles",
                                    {{u"id"_s, id}, {u"tiles"_s, QJsonArray{}}, {u"from"_s, QJsonArray{0.5}}}))
        << "from: whole numbers";
}

// #284 T15: the audio buses' mixes are scene settings: listed with their fields, changed by scene.setSetting (bools
//           and enums too), saved with the scene's revision, and undone.
TEST_F(SceneEditorTest, AudioBusSettings)
{
    m_world.newScene();
    const QJsonObject settings = ok(m_commands, u"scene.settings");
    for (const char* name : {"MasterBus", "MusicBus", "EffectsBus", "UiBus", "VoiceBus"})
    {
        EXPECT_TRUE(settings.contains(QLatin1StringView{name})) << name;
    }
    EXPECT_EQ(settings.value(u"MusicBus").toObject().value(u"duckedBy").toString(), u"none"_s);
    EXPECT_FALSE(settings.value(u"MusicBus").toObject().value(u"reverb").toBool());

    const std::uint64_t revision = m_world.revision();
    ok(m_commands, u"scene.setSetting",
       {{u"setting"_s, u"MusicBus"_s}, {u"field"_s, u"duckedBy"_s}, {u"value"_s, u"voice"_s}});
    ok(m_commands, u"scene.setSetting", {{u"setting"_s, u"MusicBus"_s}, {u"field"_s, u"reverb"_s}, {u"value"_s, true}});
    ok(m_commands, u"scene.setSetting",
       {{u"setting"_s, u"MusicBus"_s}, {u"field"_s, u"duckVolume"_s}, {u"value"_s, 0.4}});
    EXPECT_GT(m_world.revision(), revision);
    const Meow2::Audio::BusMix music =
        Meow2::Audio::audioMix(m_world.scene()).buses[static_cast<std::size_t>(Meow2::Audio::Bus::Music)];
    EXPECT_EQ(music.duckedBy, Meow2::Audio::DuckBy::Voice);
    EXPECT_TRUE(music.reverb);
    EXPECT_FLOAT_EQ(music.duckVolume, 0.4F);
    EXPECT_FALSE(m_commands.execute(
        u"scene.setSetting", {{u"setting"_s, u"MusicBus"_s}, {u"field"_s, u"duckedBy"_s}, {u"value"_s, u"x"_s}}));
    EXPECT_FALSE(m_commands.execute(u"scene.setSetting",
                                    {{u"setting"_s, u"DrumBus"_s}, {u"field"_s, u"reverb"_s}, {u"value"_s, true}}));

    ok(m_commands, u"edit.undo");
    ok(m_commands, u"edit.undo");
    ok(m_commands, u"edit.undo");
    EXPECT_EQ(Meow2::Audio::audioMix(m_world.scene()).buses[static_cast<std::size_t>(Meow2::Audio::Bus::Music)],
              Meow2::Audio::BusMix{});
}

namespace
{
using UiCommands = Meow2::Tests::EditorTest;
} // namespace

// #286 T12: ui.create makes a canvas when there's none and puts elements under it; ui.layout reports their
//           rectangles on a screen; a parent outside any canvas or an unknown kind is refused; undo removes them.
TEST_F(UiCommands, CreateAndLayout)
{
    const QJsonObject text = ok(m_commands, u"ui.create", {{u"kind"_s, u"text"_s}, {u"text"_s, u"Score: 0"_s}});
    const QString canvas = text.value(u"canvas").toString();
    ASSERT_FALSE(canvas.isEmpty()) << "a canvas was made";
    const QJsonObject image = ok(m_commands, u"ui.create", {{u"kind"_s, u"image"_s}, {u"name"_s, u"Icon"_s}});
    EXPECT_EQ(image.value(u"canvas").toString(), canvas) << "the same canvas";
    const entt::entity label = entityOf(m_world, text.value(u"id").toString());
    ASSERT_NE(label, entt::entity{entt::null});
    EXPECT_EQ(m_world.scene().registry().get<Meow2::GameUi::UiText>(label).text, "Score: 0");

    // A 1920 × 1080 canvas on a 960 × 540 screen: half size.
    const QJsonArray elements =
        ok(m_commands, u"ui.layout", {{u"width"_s, 960}, {u"height"_s, 540}}).value(u"elements").toArray();
    ASSERT_EQ(elements.size(), 3);
    const QJsonObject root = elements[0].toObject();
    EXPECT_EQ(root.value(u"id").toString(), canvas);
    EXPECT_EQ(root.value(u"depth").toInt(), 0);
    EXPECT_DOUBLE_EQ(root.value(u"width").toDouble(), 960.0);
    EXPECT_DOUBLE_EQ(root.value(u"scale").toDouble(), 0.5);
    const QJsonObject first = elements[1].toObject();
    EXPECT_EQ(first.value(u"id").toString(), text.value(u"id").toString()) << "made first, drawn first";
    EXPECT_DOUBLE_EQ(first.value(u"x").toDouble(), 380.0) << "400 × 80 units, centred";
    EXPECT_DOUBLE_EQ(first.value(u"y").toDouble(), 250.0);
    EXPECT_DOUBLE_EQ(first.value(u"width").toDouble(), 200.0);
    const QJsonObject second = elements[2].toObject();
    EXPECT_EQ(second.value(u"name").toString(), u"Icon"_s);
    EXPECT_DOUBLE_EQ(second.value(u"height").toDouble(), 50.0);
    EXPECT_EQ(second.value(u"depth").toInt(), 1);

    const QString outside = ok(m_commands, u"entity.create", {{u"name"_s, u"World"_s}}).value(u"id").toString();
    EXPECT_FALSE(m_commands.execute(u"ui.create", {{u"kind"_s, u"image"_s}, {u"parent"_s, outside}}))
        << "not under a canvas";
    EXPECT_FALSE(m_commands.execute(u"ui.create", {{u"kind"_s, u"carousel"_s}})) << "not a kind (yet)";
    EXPECT_FALSE(m_commands.execute(u"ui.layout", {{u"width"_s, 0}}));

    ok(m_commands, u"edit.undo"); // the World entity
    ok(m_commands, u"edit.undo"); // the image
    ok(m_commands, u"edit.undo"); // the text and its canvas
    EXPECT_TRUE(ok(m_commands, u"ui.layout").value(u"elements").toArray().isEmpty());
    EXPECT_EQ(entityOf(m_world, canvas), entt::entity{entt::null});
    ok(m_commands, u"edit.redo");
    EXPECT_NE(entityOf(m_world, canvas), entt::entity{entt::null}) << "the same IDs again";
    EXPECT_EQ(ok(m_commands, u"ui.layout").value(u"elements").toArray().size(), 2);
}

namespace
{
/// @brief An element's rectangle from ui.layout at 1920 × 1080, by ID.
QJsonObject laidOut(Meow2::Editor::EditorCommandRegistry& commands, const QString& id)
{
    const QJsonArray elements =
        ok(commands, u"ui.layout", {{u"width"_s, 1920}, {u"height"_s, 1080}}).value(u"elements").toArray();
    for (const QJsonValue element : elements)
    {
        if (element.toObject().value(u"id").toString() == id)
        {
            return element.toObject();
        }
    }
    return {};
}
} // namespace

// #288 T3: ui.setRect sets several UiRect fields as one undo step; a preview records nothing and the final call's
//          `from` is what undo restores; an unknown field is refused.
TEST_F(UiCommands, SetRect)
{
    const QString id = ok(m_commands, u"ui.create", {{u"kind"_s, u"image"_s}}).value(u"id").toString();
    const entt::entity image = entityOf(m_world, id);
    const auto rect = [this, image]
    {
        return m_world.scene().registry().get<Meow2::GameUi::UiRect>(image);
    };
    const Meow2::GameUi::UiRect start = rect();

    ok(m_commands, u"ui.setRect", {{u"id"_s, id}, {u"rect"_s, QJsonObject{{u"x"_s, 10}, {u"width"_s, 300}}}});
    EXPECT_FLOAT_EQ(rect().x, 10.0F);
    EXPECT_FLOAT_EQ(rect().width, 300.0F);
    EXPECT_FLOAT_EQ(rect().height, start.height) << "only the fields named";
    ok(m_commands, u"edit.undo");
    EXPECT_FLOAT_EQ(rect().x, start.x);
    EXPECT_FLOAT_EQ(rect().width, start.width);

    // A drag: previews, then one recorded step from where it began.
    ok(m_commands, u"ui.setRect", {{u"id"_s, id}, {u"rect"_s, QJsonObject{{u"x"_s, 50}}}, {u"preview"_s, true}});
    EXPECT_FLOAT_EQ(rect().x, 50.0F);
    ok(m_commands, u"ui.setRect",
       {{u"id"_s, id},
        {u"rect"_s, QJsonObject{{u"x"_s, 60}}},
        {u"from"_s, QJsonObject{{u"x"_s, static_cast<double>(start.x)}}}});
    EXPECT_FLOAT_EQ(rect().x, 60.0F);
    ok(m_commands, u"edit.undo");
    EXPECT_FLOAT_EQ(rect().x, start.x) << "back to before the drag, not the last preview";

    EXPECT_FALSE(m_commands.execute(u"ui.setRect", {{u"id"_s, id}, {u"rect"_s, QJsonObject{{u"left"_s, 1}}}}));
    EXPECT_FALSE(m_commands.execute(u"ui.setRect", {{u"id"_s, id}, {u"rect"_s, QJsonObject{{u"x"_s, u"a"_s}}}}));
}

// #288 T4: ui.anchorPreset keeps the element where it is on screen, or with position moves it to the anchors and
//          fills a stretched parent; pivot moves the pivot; canvases and bad names are refused; one undo step.
TEST_F(UiCommands, AnchorPreset)
{
    const QJsonObject made = ok(m_commands, u"ui.create", {{u"kind"_s, u"image"_s}});
    const QString id = made.value(u"id").toString();
    const entt::entity image = entityOf(m_world, id);
    const auto rect = [this, image]
    {
        return m_world.scene().registry().get<Meow2::GameUi::UiRect>(image);
    };
    ok(m_commands, u"ui.setRect", {{u"id"_s, id}, {u"rect"_s, QJsonObject{{u"x"_s, 120}, {u"y"_s, -40}}}});
    const QJsonObject before = laidOut(m_commands, id);

    ok(m_commands, u"ui.anchorPreset", {{u"id"_s, id}, {u"x"_s, u"left"_s}, {u"y"_s, u"top"_s}});
    EXPECT_FLOAT_EQ(rect().anchorMinX, 0.0F);
    EXPECT_FLOAT_EQ(rect().anchorMaxY, 1.0F);
    const QJsonObject after = laidOut(m_commands, id);
    EXPECT_NEAR(after.value(u"x").toDouble(), before.value(u"x").toDouble(), 1e-3) << "stays where it was";
    EXPECT_NEAR(after.value(u"y").toDouble(), before.value(u"y").toDouble(), 1e-3);
    EXPECT_NEAR(after.value(u"width").toDouble(), before.value(u"width").toDouble(), 1e-3);

    ok(m_commands, u"ui.anchorPreset",
       {{u"id"_s, id}, {u"x"_s, u"stretch"_s}, {u"y"_s, u"stretch"_s}, {u"pivot"_s, true}, {u"position"_s, true}});
    EXPECT_FLOAT_EQ(rect().anchorMinX, 0.0F);
    EXPECT_FLOAT_EQ(rect().anchorMaxX, 1.0F);
    EXPECT_FLOAT_EQ(rect().pivotX, 0.5F);
    const QJsonObject filled = laidOut(m_commands, id);
    EXPECT_NEAR(filled.value(u"width").toDouble(), 1920.0, 1e-3) << "fills the canvas";
    EXPECT_NEAR(filled.value(u"height").toDouble(), 1080.0, 1e-3);

    ok(m_commands, u"edit.undo");
    EXPECT_FLOAT_EQ(rect().anchorMaxX, 0.0F) << "one step back: the left-top preset";

    EXPECT_FALSE(m_commands.execute(u"ui.anchorPreset", {{u"id"_s, id}, {u"x"_s, u"middle"_s}, {u"y"_s, u"top"_s}}));
    EXPECT_FALSE(m_commands.execute(
        u"ui.anchorPreset", {{u"id"_s, made.value(u"canvas").toString()}, {u"x"_s, u"left"_s}, {u"y"_s, u"top"_s}}))
        << "a canvas has no anchors";
}

// #288 T15: ui.create makes a button, toggle, slider and progress bar with their parts wired to the widget; undo
//           removes the widget and its parts; ui.press is refused outside Play.
TEST_F(UiCommands, CreateWidgets)
{
    using namespace Meow2::GameUi;
    const auto& registry = m_world.scene().registry();
    const auto named = [&registry](entt::entity entity)
    {
        return registry.valid(entity) ? registry.get<Meow2::Scene::NameComponent>(entity).name : std::string{};
    };
    const std::size_t before = registry.view<Meow2::Scene::NameComponent>().size();

    const QString buttonId = ok(m_commands, u"ui.create", {{u"kind"_s, u"button"_s}}).value(u"id").toString();
    const entt::entity button = entityOf(m_world, buttonId);
    EXPECT_TRUE(registry.all_of<UiButton>(button));
    EXPECT_TRUE(registry.all_of<UiColorTint>(button));
    EXPECT_EQ(named(button), "Button");
    EXPECT_FALSE(m_commands.execute(u"ui.press", {{u"id"_s, buttonId}})) << "only while playing";

    const entt::entity toggle =
        entityOf(m_world, ok(m_commands, u"ui.create", {{u"kind"_s, u"toggle"_s}}).value(u"id").toString());
    const UiToggle& toggleData = registry.get<UiToggle>(toggle);
    EXPECT_EQ(named(toggleData.checkmark), "Checkmark");
    EXPECT_FALSE(registry.get<UiRect>(toggleData.checkmark).visible) << "off at first";
    EXPECT_EQ(named(registry.get<UiColorTint>(toggle).target), "Background");

    const entt::entity slider =
        entityOf(m_world, ok(m_commands, u"ui.create", {{u"kind"_s, u"slider"_s}}).value(u"id").toString());
    const UiSlider& sliderData = registry.get<UiSlider>(slider);
    EXPECT_EQ(named(sliderData.fill), "Fill");
    EXPECT_EQ(named(sliderData.handle), "Handle");
    EXPECT_FLOAT_EQ(sliderData.value, 0.5F);

    const QString barId =
        ok(m_commands, u"ui.create", {{u"kind"_s, u"progressBar"_s}, {u"name"_s, u"Health"_s}}).value(u"id").toString();
    const entt::entity bar = entityOf(m_world, barId);
    EXPECT_EQ(named(bar), "Health");
    EXPECT_EQ(named(registry.get<UiProgressBar>(bar).fill), "Fill");

    // The fills follow the values once laid out: half the slider's width.
    ok(m_commands, u"component.setField",
       {{u"id"_s, barId}, {u"component"_s, u"UiProgressBar"_s}, {u"field"_s, u"value"_s}, {u"value"_s, 0.25}});
    ok(m_commands, u"ui.layout", {});
    static_cast<void>(m_world.buildUi(1920, 1080));
    EXPECT_FLOAT_EQ(registry.get<UiRect>(registry.get<UiProgressBar>(bar).fill).anchorMaxX, 0.25F);

    ok(m_commands, u"edit.undo"); // the value
    ok(m_commands, u"edit.undo"); // the progress bar and its parts
    EXPECT_FALSE(registry.valid(bar));
    EXPECT_FALSE(m_commands.execute(u"ui.create", {{u"kind"_s, u"carousel"_s}}));
    // A canvas, then 2 + 4 + 4 entities for the button, toggle and slider.
    EXPECT_EQ(registry.view<Meow2::Scene::NameComponent>().size(), before + 1 + 2 + 4 + 4);
}

// #364 T9: ui.create makes a canvas in the world, and an arc, brackets and a target marker; one undo removes each; a
//          panel's elements are laid out, and given anchors, on its own page; a marker can't go on a panel.
TEST_F(UiCommands, CreateWorldCanvasArcAndMarker)
{
    using namespace Meow2::GameUi;
    const auto& registry = m_world.scene().registry();
    const QString panelId = ok(m_commands, u"ui.create", {{u"kind"_s, u"worldCanvas"_s}}).value(u"id").toString();
    const entt::entity panel = entityOf(m_world, panelId);
    EXPECT_TRUE((registry.all_of<UiCanvas, UiWorldCanvas>(panel)));
    EXPECT_FALSE(registry.all_of<UiRect>(panel));

    const QString arcId =
        ok(m_commands, u"ui.create", {{u"kind"_s, u"arc"_s}, {u"parent"_s, panelId}}).value(u"id").toString();
    const entt::entity arc = entityOf(m_world, arcId);
    EXPECT_TRUE(registry.all_of<UiArc>(arc));
    m_world.update(nullptr);
    ok(m_commands, u"ui.anchorPreset",
       {{u"id"_s, arcId}, {u"x"_s, u"stretch"_s}, {u"y"_s, u"stretch"_s}, {u"position"_s, true}});
    const QJsonArray page = ok(m_commands, u"ui.layout", {{u"canvas"_s, panelId}}).value(u"elements").toArray();
    ASSERT_EQ(page.size(), 2);
    EXPECT_DOUBLE_EQ(page[1].toObject().value(u"width").toDouble(), 1600.0);
    EXPECT_DOUBLE_EQ(page[1].toObject().value(u"height").toDouble(), 900.0);
    EXPECT_TRUE(ok(m_commands, u"ui.layout").value(u"elements").toArray().isEmpty());

    EXPECT_FALSE(m_commands.execute(u"ui.create", {{u"kind"_s, u"targetMarker"_s}, {u"parent"_s, panelId}}));
    // Without a parent it makes a canvas over the screen, not one more element on the panel.
    const QJsonObject made = ok(m_commands, u"ui.create", {{u"kind"_s, u"targetMarker"_s}});
    EXPECT_NE(made.value(u"canvas").toString(), panelId);
    const entt::entity marker = entityOf(m_world, made.value(u"id").toString());
    const UiFollow& follow = registry.get<UiFollow>(marker);
    EXPECT_TRUE(registry.all_of<UiBrackets>(follow.frame));
    EXPECT_TRUE(registry.all_of<UiArc>(follow.pointer));
    EXPECT_TRUE(registry.all_of<UiBrackets>(
        entityOf(m_world, ok(m_commands, u"ui.create", {{u"kind"_s, u"brackets"_s}}).value(u"id").toString())));

    ok(m_commands, u"edit.undo"); // the brackets
    ok(m_commands, u"edit.undo"); // the marker, its parts and its canvas
    EXPECT_FALSE(registry.valid(marker));
    ok(m_commands, u"edit.undo"); // the anchors
    ok(m_commands, u"edit.undo"); // the arc
    EXPECT_FALSE(registry.valid(arc));
    ok(m_commands, u"edit.undo");
    EXPECT_FALSE(registry.valid(panel));
}

// #290 T18: ui.create makes an input field (text and placeholder), a scroll view (masked, a content column and a
//           scrollbar) and a drop-down (caption, hidden list and item template); one undo removes each; regex.test
//           reports whole and partial matches, groups, every match and replacements, and refuses a broken pattern.
TEST_F(UiCommands, CreateInputScrollDropdown)
{
    using namespace Meow2::GameUi;
    const auto& registry = m_world.scene().registry();
    const auto named = [&registry](entt::entity entity)
    {
        return registry.valid(entity) ? registry.get<Meow2::Scene::NameComponent>(entity).name : std::string{};
    };

    const entt::entity field =
        entityOf(m_world, ok(m_commands, u"ui.create", {{u"kind"_s, u"inputField"_s}}).value(u"id").toString());
    const UiInputField& fieldData = registry.get<UiInputField>(field);
    EXPECT_EQ(named(fieldData.textElement), "Text");
    EXPECT_EQ(named(fieldData.placeholder), "Placeholder");
    EXPECT_FALSE(registry.get<UiText>(fieldData.textElement).richText);

    const entt::entity scroll =
        entityOf(m_world, ok(m_commands, u"ui.create", {{u"kind"_s, u"scrollView"_s}}).value(u"id").toString());
    EXPECT_TRUE(registry.all_of<UiMask>(scroll));
    const UiScrollRect& scrollData = registry.get<UiScrollRect>(scroll);
    EXPECT_EQ(named(scrollData.content), "Content");
    EXPECT_TRUE(registry.all_of<UiLayoutGroup>(scrollData.content));
    EXPECT_EQ(named(scrollData.verticalBar), "Scrollbar");
    EXPECT_TRUE(registry.all_of<UiSlider>(scrollData.verticalBar));

    const QString dropdownId = ok(m_commands, u"ui.create", {{u"kind"_s, u"dropdown"_s}}).value(u"id").toString();
    const entt::entity dropdown = entityOf(m_world, dropdownId);
    const UiDropdown& dropdownData = registry.get<UiDropdown>(dropdown);
    EXPECT_EQ(dropdownData.options.size(), 3U);
    EXPECT_EQ(named(dropdownData.caption), "Caption");
    EXPECT_EQ(named(dropdownData.list), "List");
    EXPECT_EQ(named(dropdownData.itemTemplate), "Item");
    EXPECT_FALSE(registry.get<UiRect>(dropdownData.list).visible) << "closed at first";

    // Laid out: the caption shows the first option.
    static_cast<void>(m_world.buildUi(1920, 1080));
    EXPECT_EQ(registry.get<UiText>(dropdownData.caption).text, "Option A");

    ok(m_commands, u"edit.undo");
    EXPECT_FALSE(registry.valid(dropdown));
    ok(m_commands, u"edit.undo");
    EXPECT_FALSE(registry.valid(scroll));

    const QJsonObject email = ok(m_commands, u"regex.test",
                                 {{u"pattern"_s, u"(?<user>\\w+)@(\\w+)\\.com"_s},
                                  {u"text"_s, u"a@b.com and c@d.com"_s},
                                  {u"replacement"_s, u"${user} at $2"_s}});
    EXPECT_FALSE(email.value(u"matchesWhole").toBool());
    EXPECT_TRUE(email.value(u"found").toBool());
    EXPECT_EQ(email.value(u"groups").toArray(), (QJsonArray{u"a@b.com"_s, u"a"_s, u"b"_s}));
    EXPECT_EQ(email.value(u"all").toArray(), (QJsonArray{u"a@b.com"_s, u"c@d.com"_s}));
    EXPECT_EQ(email.value(u"replaced").toString(), u"a at b and c at d"_s);
    const QJsonObject digits =
        ok(m_commands, u"regex.test", {{u"pattern"_s, u"[A-F\\d]+"_s}, {u"text"_s, u"c0ffee"_s}, {u"flags"_s, u"i"_s}});
    EXPECT_TRUE(digits.value(u"matchesWhole").toBool());
    EXPECT_FALSE(m_commands.execute(u"regex.test", {{u"pattern"_s, u"(unclosed"_s}, {u"text"_s, u"x"_s}}));
    EXPECT_FALSE(
        m_commands.execute(u"regex.test", {{u"pattern"_s, u"x"_s}, {u"text"_s, u"x"_s}, {u"flags"_s, u"q"_s}}));
}
