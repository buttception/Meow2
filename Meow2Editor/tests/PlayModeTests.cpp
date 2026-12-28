/// @file
/// @brief Tests for PlayMode (play.start / play.stop) and the collider outlines (offscreen, no GPU).

#include "Assets/SkinnedBar.h"
#include "Editing/AssetCommands.h"
#include "Editing/ColliderLines.h"
#include "Editing/PlayMode.h"
#include "EditorTestRig.h"

#include <Meow2/Graphics/Renderer/SceneModel.h>
#include <Meow2/Math/Scalar.h>
#include <Meow2/Math/Transform.h>
#include <Meow2/Physics/PhysicsLibrary.h>
#include <Meow2/Physics2D/PhysicsLibrary2D.h>
#include <Meow2/Scene/Camera.h>
#include <Meow2/Scripting/ScriptScene.h>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <QClipboard>
#include <QGuiApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QToolBar>
#include <string_view>

namespace
{
using namespace Qt::StringLiterals;
using PlayModeTest = Meow2::Tests::EditorTest;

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

/// @brief Sets a field through component.setField.
void setField(Meow2::Editor::EditorCommandRegistry& commands, const QString& id, const QString& component,
              const QString& field, const QJsonValue& value)
{
    ok(commands, u"component.setField",
       {{u"id"_s, id}, {u"component"_s, component}, {u"field"_s, field}, {u"value"_s, value}});
}

/// @brief A floor (a static box collider) and a box with a RigidBody 3 m above it, made through the commands.
struct BoxOnFloor
{
    QString floor;
    QString box;
};

BoxOnFloor makeBoxOnFloor(Meow2::Editor::EditorCommandRegistry& commands)
{
    BoxOnFloor made;
    made.floor = ok(commands, u"entity.create", {{u"name"_s, u"Floor"_s}}).value(u"id").toString();
    ok(commands, u"component.add", {{u"id"_s, made.floor}, {u"component"_s, u"Collider"_s}});
    setField(commands, made.floor, u"Collider"_s, u"size"_s, QJsonArray{20.0, 1.0, 20.0});
    setField(commands, made.floor, u"LocalTransform"_s, u"position"_s, QJsonArray{0.0, -0.5, 0.0});

    made.box = ok(commands, u"entity.create", {{u"name"_s, u"Box"_s}}).value(u"id").toString();
    ok(commands, u"component.add", {{u"id"_s, made.box}, {u"component"_s, u"Collider"_s}});
    ok(commands, u"component.add", {{u"id"_s, made.box}, {u"component"_s, u"RigidBody"_s}});
    setField(commands, made.box, u"LocalTransform"_s, u"position"_s, QJsonArray{0.0, 3.0, 0.0});
    return made;
}
} // namespace

TEST_F(PlayModeTest, PlayStepsAndStopRestores)
{
    Meow2::Physics::PhysicsLibrary physics{m_log};
    Meow2::Editor::PlayMode play{{.commands = m_commands,
                                  .history = m_history,
                                  .world = m_world,
                                  .jobs = m_jobs,
                                  .physics = &physics,
                                  .log = m_log}};
    const BoxOnFloor scene = makeBoxOnFloor(m_commands);
    m_world.update(nullptr);
    const entt::entity box = entityOf(m_world, scene.box);
    ASSERT_TRUE(box != entt::null);

    EXPECT_FALSE(m_commands.isEnabled(u"play.stop"));
    const Meow2::Result<QJsonValue> started = m_commands.execute(u"play.start");
    if (!started && started.error().code == Meow2::ErrorCode::Unsupported)
    {
        GTEST_SKIP() << "built without physics (MEOW2_PHYSICS_BACKEND=None)";
    }
    ASSERT_TRUE(started) << started.error().message;
    EXPECT_EQ(started->toObject().value(u"bodies").toInt(), 2);
    EXPECT_TRUE(started->toObject().value(u"warnings").toArray().isEmpty());
    EXPECT_TRUE(play.playing());
    EXPECT_FALSE(m_commands.isEnabled(u"play.start")) << "already playing";
    EXPECT_FALSE(m_commands.isEnabled(u"scene.saveAs")) << "the played scene isn't saved";
    EXPECT_FALSE(m_commands.isEnabled(u"edit.undo")) << "undo is off while playing";

    // Two seconds: the box falls onto the floor and rests on it (its half-height, 0.5 m, above y = 0).
    for (int i = 0; i < 120; ++i)
    {
        play.fixedUpdate(1.0F / 60.0F);
    }
    const float fallen = m_world.scene().registry().get<Meow2::Scene::LocalTransform>(box).value.position.y;
    EXPECT_NEAR(fallen, 0.5F, 0.05F);
    const QJsonObject state = ok(m_commands, u"play.state");
    EXPECT_TRUE(state.value(u"playing").toBool());
    EXPECT_NEAR(state.value(u"seconds").toDouble(), 2.0, 1e-3);

    ok(m_commands, u"play.stop");
    EXPECT_FALSE(play.playing());
    const entt::entity restored = entityOf(m_world, scene.box);
    ASSERT_TRUE(restored != entt::null) << "the same entity IDs after Stop";
    EXPECT_FLOAT_EQ(m_world.scene().registry().get<Meow2::Scene::LocalTransform>(restored).value.position.y, 3.0F)
        << "Stop puts the scene back as it was at Play";
    // The last step is still the edit before Play (the box raised to 3 m): playing recorded none.
    ok(m_commands, u"edit.undo");
    EXPECT_FLOAT_EQ(m_world.scene().registry().get<Meow2::Scene::LocalTransform>(restored).value.position.y, 0.0F);

    EXPECT_TRUE(m_commands.isEnabled(u"scene.saveAs"));
    EXPECT_FALSE(m_commands.execute(u"play.stop")) << "not playing";
}

// #312: a skinned model dropped into a scene comes with an Animator that plays its first animation in Play only; Stop
// puts the pose back; a copy of the model has joints of its own.
TEST_F(PlayModeTest, SkinnedModelPlaysItsAnimation)
{
    Meow2::Physics::PhysicsLibrary physics{m_log};
    Meow2::Editor::PlayMode play{{.commands = m_commands,
                                  .history = m_history,
                                  .world = m_world,
                                  .jobs = m_jobs,
                                  .physics = &physics,
                                  .log = m_log}};
    const Meow2::Editor::AssetCommands assetCommands{{.commands = m_commands,
                                                      .document = *m_document,
                                                      .assets = m_assets,
                                                      .world = m_world,
                                                      .jobs = m_jobs,
                                                      .log = m_log}};
    std::filesystem::create_directories(m_project / "Models");
    std::ofstream{m_project / "Models" / "Bar.gltf", std::ios::binary} << Meow2::Assets::Testing::skinnedBarGltf();
    ok(m_commands, u"asset.importModel", {{u"path"_s, u"Models/Bar.gltf"_s}});

    const QJsonArray animations = ok(m_commands, u"animation.list").value(u"animations").toArray();
    ASSERT_EQ(animations.size(), 2);
    EXPECT_EQ(animations[0].toObject().value(u"name").toString(), u"Bar: Bend"_s);
    EXPECT_NEAR(animations[0].toObject().value(u"seconds").toDouble(), 1.0, 1e-6);
    EXPECT_EQ(animations[1].toObject().value(u"name").toString(), u"Bar: Grow"_s);

    auto& before = m_world.scene().registry();
    ASSERT_EQ(before.view<Meow2::Animation::Animator>().size(), 1U);
    const entt::entity root = before.view<Meow2::Animation::Animator>().front();
    EXPECT_EQ(QString::fromStdString(before.get<Meow2::Animation::Animator>(root).animation.uuid().toString()),
              animations[0].toObject().value(u"id").toString());
    ASSERT_EQ(before.view<Meow2::Animation::SkinnedMesh>().size(), 1U);

    // The copy's mesh follows the copy's joints.
    const QString copyId = ok(m_commands, u"entity.duplicate",
                              {{u"id"_s, QString::fromStdString(m_world.scene().idOf(root).uuid().toString())}})
                               .value(u"id")
                               .toString();
    const entt::entity copy = entityOf(m_world, copyId);
    ASSERT_TRUE(copy != entt::null);
    std::vector<entt::entity> roots;
    for (const auto [entity, skinned] : before.view<Meow2::Animation::SkinnedMesh>().each())
    {
        roots.push_back(skinned.root);
    }
    EXPECT_TRUE(std::ranges::find(roots, root) != roots.end());
    EXPECT_TRUE(std::ranges::find(roots, copy) != roots.end());

    const auto turnOfTop = [this]
    {
        auto& registry = m_world.scene().registry();
        for (const auto [entity, name] : registry.view<Meow2::Scene::NameComponent>().each())
        {
            if (name.name == "Top")
            {
                return std::abs(registry.get<Meow2::Scene::LocalTransform>(entity).value.rotation.z);
            }
        }
        return -1.0F;
    };
    m_world.updateAnimations(0.0F); // Nothing but Play calls it; here it must not matter to what Stop restores.
    const float rest = turnOfTop();
    EXPECT_NEAR(rest, 0.0F, 1e-5F);
    const Meow2::Result<QJsonValue> started = m_commands.execute(u"play.start");
    if (!started && started.error().code == Meow2::ErrorCode::Unsupported)
    {
        GTEST_SKIP() << "built without physics (MEOW2_PHYSICS_BACKEND=None)";
    }
    ASSERT_TRUE(started) << started.error().message;
    play.update(0.0F);
    play.update(0.5F);
    EXPECT_NEAR(turnOfTop(), std::sin(Meow2::Math::c_pi / 8.0F), 1e-3F) << "half of a quarter turn";
    ok(m_commands, u"play.stop");
    EXPECT_NEAR(turnOfTop(), rest, 1e-5F);
}

TEST_F(PlayModeTest, RefusedWithoutPhysics)
{
    Meow2::Editor::PlayMode play{{.commands = m_commands,
                                  .history = m_history,
                                  .world = m_world,
                                  .jobs = m_jobs,
                                  .physics = nullptr,
                                  .log = m_log}};
    EXPECT_FALSE(m_commands.execute(u"play.start"));
    EXPECT_FALSE(play.playing());
    EXPECT_FALSE(ok(m_commands, u"play.state").value(u"playing").toBool());
}

TEST_F(PlayModeTest, PhysicsComponentsThroughCommands)
{
    const QString id = ok(m_commands, u"entity.create", {{u"name"_s, u"Ball"_s}}).value(u"id").toString();
    ok(m_commands, u"component.add", {{u"id"_s, id}, {u"component"_s, u"Collider"_s}});
    setField(m_commands, id, u"Collider"_s, u"shape"_s, u"sphere"_s);
    setField(m_commands, id, u"Collider"_s, u"radius"_s, 0.25);
    ok(m_commands, u"component.add", {{u"id"_s, id}, {u"component"_s, u"RigidBody"_s}});
    setField(m_commands, id, u"RigidBody"_s, u"mass"_s, 2.0);
    const entt::entity entity = entityOf(m_world, id);
    const auto& collider = m_world.scene().registry().get<Meow2::Physics::Collider>(entity);
    EXPECT_EQ(collider.shape, Meow2::Physics::ColliderShape::Sphere);
    EXPECT_FLOAT_EQ(collider.radius, 0.25F);
    EXPECT_FLOAT_EQ(m_world.scene().registry().get<Meow2::Physics::RigidBody>(entity).mass, 2.0F);
    EXPECT_FALSE(m_commands.execute(
        u"component.setField",
        {{u"id"_s, id}, {u"component"_s, u"Collider"_s}, {u"field"_s, u"shape"_s}, {u"value"_s, u"cone"_s}}))
        << "not a shape";

    // component.list (what the Inspector and MCP offer) names both.
    const Meow2::Result<QJsonValue> listed = m_commands.execute(u"component.list");
    ASSERT_TRUE(listed);
    const QString text = QString::fromUtf8(QJsonDocument{listed->toObject()}.toJson());
    EXPECT_TRUE(text.contains(u"RigidBody"_s));
    EXPECT_TRUE(text.contains(u"Collider"_s));
}

TEST_F(PlayModeTest, ColliderLinesForTheSelection)
{
    const BoxOnFloor scene = makeBoxOnFloor(m_commands);
    const QString ball =
        ok(m_commands, u"entity.create", {{u"name"_s, u"Ball"_s}, {u"parent"_s, scene.box}}).value(u"id").toString();
    ok(m_commands, u"component.add", {{u"id"_s, ball}, {u"component"_s, u"Collider"_s}});
    setField(m_commands, ball, u"Collider"_s, u"shape"_s, u"sphere"_s);
    m_world.update(nullptr);
    const auto meshOf = [](entt::entity) -> std::optional<Meow2::AssetId>
    {
        return std::nullopt;
    };
    const Meow2::Physics::CollisionMeshes& meshes = m_world.collisionMeshes();

    EXPECT_TRUE(Meow2::Editor::colliderLines(m_world.scene(), {}, meshes, meshOf).empty()) << "nothing selected";

    const std::vector<entt::entity> floor{entityOf(m_world, scene.floor)};
    const std::vector<Meow2::Renderer::DebugLine> box =
        Meow2::Editor::colliderLines(m_world.scene(), floor, meshes, meshOf);
    ASSERT_EQ(box.size(), 12U) << "a box's twelve edges";
    float lowest = 1e9F;
    float widest = 0.0F;
    for (const Meow2::Renderer::DebugLine& line : box)
    {
        lowest = std::min({lowest, line.from.y, line.to.y});
        widest = std::max({widest, line.from.x, line.to.x});
    }
    EXPECT_NEAR(lowest, -1.0F, 1e-4F) << "the floor's bottom: at y = -0.5, 1 m high";
    EXPECT_NEAR(widest, 10.0F, 1e-4F);

    // Selecting the box shows its collider and its child's sphere (three circles).
    const std::vector<entt::entity> parent{entityOf(m_world, scene.box)};
    EXPECT_GT(Meow2::Editor::colliderLines(m_world.scene(), parent, meshes, meshOf).size(), 12U + 3U * 30U);
}

TEST_F(PlayModeTest, PauseHoldsTheScene)
{
    Meow2::Physics::PhysicsLibrary physics{m_log};
    Meow2::Editor::PlayMode play{{.commands = m_commands,
                                  .history = m_history,
                                  .world = m_world,
                                  .jobs = m_jobs,
                                  .physics = &physics,
                                  .log = m_log}};
    const BoxOnFloor scene = makeBoxOnFloor(m_commands);
    m_world.update(nullptr);
    EXPECT_FALSE(m_commands.isEnabled(u"play.pause")) << "only while playing";
    const Meow2::Result<QJsonValue> started = m_commands.execute(u"play.start");
    if (!started && started.error().code == Meow2::ErrorCode::Unsupported)
    {
        GTEST_SKIP() << "built without physics (MEOW2_PHYSICS_BACKEND=None)";
    }
    ASSERT_TRUE(started) << started.error().message;
    const entt::entity box = entityOf(m_world, scene.box);
    const auto height = [&]
    {
        return m_world.scene().registry().get<Meow2::Scene::LocalTransform>(box).value.position.y;
    };
    for (int i = 0; i < 10; ++i)
    {
        play.fixedUpdate(1.0F / 60.0F);
    }
    const float falling = height();
    EXPECT_LT(falling, 3.0F);

    EXPECT_FALSE(m_commands.isEnabled(u"play.resume")) << "not paused";
    ok(m_commands, u"play.pause");
    EXPECT_TRUE(play.paused());
    EXPECT_TRUE(ok(m_commands, u"play.state").value(u"paused").toBool());
    EXPECT_FALSE(m_commands.isEnabled(u"play.pause")) << "already paused";
    for (int i = 0; i < 30; ++i)
    {
        play.fixedUpdate(1.0F / 60.0F);
    }
    EXPECT_FLOAT_EQ(height(), falling) << "nothing moves while paused";
    EXPECT_NEAR(ok(m_commands, u"play.state").value(u"seconds").toDouble(), 10.0 / 60.0, 1e-4)
        << "paused time isn't played";

    ok(m_commands, u"play.resume");
    play.fixedUpdate(1.0F / 60.0F);
    EXPECT_LT(height(), falling) << "falls again";

    // Stop from a pause restores the scene too, and the next Play starts unpaused.
    ok(m_commands, u"play.pause");
    ok(m_commands, u"play.stop");
    EXPECT_FALSE(play.paused());
    ok(m_commands, u"play.start");
    EXPECT_FALSE(play.paused());
    ok(m_commands, u"play.stop");
}

namespace
{
/// @brief An entity with a Lua script, in the open scene.
QString addScripted(Meow2::Editor::EditorCommandRegistry& commands, const std::filesystem::path& project,
                    const QString& name, std::string_view text)
{
    const QString path = u"Assets/Scripts/"_s + name + u".lua"_s;
    const QString script = ok(commands, u"script.create", {{u"path"_s, path}}).value(u"id").toString();
    std::ofstream{project / path.toStdString(), std::ios::binary | std::ios::trunc} << text;
    const QString entity = ok(commands, u"entity.create", {{u"name"_s, name}}).value(u"id").toString();
    ok(commands, u"component.add", {{u"id"_s, entity}, {u"component"_s, u"Script"_s}});
    setField(commands, entity, u"Script"_s, u"scripts"_s, QJsonArray{script});
    return entity;
}
} // namespace

// #347 T12: a script changes the scene in Play and saves the game in the project's Saves folder; Stop puts the edited
// scene back, with its unsaved changes and its models.
TEST_F(PlayModeTest, StopRestoresAfterASceneChange)
{
    if (!Meow2::Physics::physicsAvailable() ||
        !Meow2::Scripting::scriptLanguageAvailable(Meow2::Scripting::ScriptLanguage::Lua))
    {
        GTEST_SKIP() << "built without physics or Lua";
    }
    Meow2::Physics::PhysicsLibrary physics{m_log};
    Meow2::Editor::EditorMainWindowDeps deps = windowDeps();
    deps.physics = &physics;
    Meow2::Editor::AssetCommands assets{{.commands = m_commands,
                                         .document = *m_document,
                                         .assets = m_assets,
                                         .world = m_world,
                                         .jobs = m_jobs,
                                         .log = m_log}};
    Meow2::Editor::EditorMainWindow window{deps};
    ok(m_commands, u"project.setScriptLanguage", {{u"language"_s, u"lua"_s}});
    ok(m_commands, u"entity.create", {{u"name"_s, u"Only in level 2"_s}});
    ok(m_commands, u"scene.saveAs", {{u"path"_s, u"Scenes/Level2.m2scene"_s}});
    ok(m_commands, u"scene.new");
    std::ofstream{m_project / "Assets" / "Bar.gltf", std::ios::binary} << Meow2::Assets::Testing::skinnedBarGltf();
    ok(m_commands, u"asset.importModel", {{u"path"_s, u"Assets/Bar.gltf"_s}});
    const QString starter = addScripted(m_commands, m_project, u"Starter"_s, R"(local S = {}
function S:onStart()
    save.write("slot", { level = 2 })
    scene.open("Level2")
end
return S
)");
    ok(m_commands, u"scene.saveAs", {{u"path"_s, u"Scenes/Level1.m2scene"_s}});
    ok(m_commands, u"entity.rename", {{u"id"_s, starter}, {u"name"_s, u"Not saved yet"_s}});
    const std::string before = m_world.snapshot().value();

    ok(m_commands, u"play.start");
    EXPECT_EQ(ok(m_commands, u"play.state").value(u"scene").toString(), u"Scenes/Level1.m2scene"_s);
    window.playMode().fixedUpdate(1.0F / 60.0F);
    window.playMode().update(1.0F / 60.0F);
    window.tick();
    const QJsonObject state = ok(m_commands, u"play.state");
    EXPECT_TRUE(state.value(u"scriptErrors").toArray().isEmpty());
    EXPECT_EQ(state.value(u"scene").toString(), u"Scenes/Level2.m2scene"_s);
    EXPECT_TRUE(entityOf(m_world, starter) == entt::null);
    EXPECT_TRUE(std::filesystem::exists(m_project / "Saves" / "slot.m2save"));

    ok(m_commands, u"play.stop");
    window.tick();
    EXPECT_EQ(m_world.snapshot().value(), before);
    EXPECT_FALSE(m_world.playing());
    EXPECT_EQ(m_document->scenePath(), u"Scenes/Level1.m2scene"_s);
    std::size_t meshes = 0;
    for (const auto [entity, mesh] : m_world.scene().registry().view<Meow2::Renderer::MeshRenderer>().each())
    {
        EXPECT_FALSE(m_world.meshName(mesh.mesh).empty()) << "its model is loaded again";
        ++meshes;
    }
    EXPECT_GT(meshes, 0U);
    ok(m_commands, u"edit.undo");
    EXPECT_NE(m_world.snapshot().value(), before) << "the edits from before Play can still be undone";
}

// #347 T13: game.quit is a Stop: the scene is back and Play is on offer again.
TEST_F(PlayModeTest, QuitStopsPlaying)
{
    if (!Meow2::Physics::physicsAvailable() ||
        !Meow2::Scripting::scriptLanguageAvailable(Meow2::Scripting::ScriptLanguage::Lua))
    {
        GTEST_SKIP() << "built without physics or Lua";
    }
    Meow2::Physics::PhysicsLibrary physics{m_log};
    Meow2::Editor::EditorMainWindowDeps deps = windowDeps();
    deps.physics = &physics;
    Meow2::Editor::AssetCommands assets{{.commands = m_commands,
                                         .document = *m_document,
                                         .assets = m_assets,
                                         .world = m_world,
                                         .jobs = m_jobs,
                                         .log = m_log}};
    Meow2::Editor::EditorMainWindow window{deps};
    ok(m_commands, u"project.setScriptLanguage", {{u"language"_s, u"lua"_s}});
    addScripted(m_commands, m_project, u"Quitter"_s, R"(local S = {}
function S:onUpdate(dt)
    self.entity:setName("played")
    game.quit()
end
return S
)");
    const std::string before = m_world.snapshot().value();
    ok(m_commands, u"play.start");
    window.playMode().update(1.0F / 60.0F);
    EXPECT_FALSE(window.playMode().playing());
    EXPECT_TRUE(m_commands.isEnabled(u"play.start"));
    EXPECT_EQ(m_world.snapshot().value(), before);
}

TEST_F(PlayModeTest, ToolbarButtons)
{
    Meow2::Physics::PhysicsLibrary physics{m_log};
    Meow2::Editor::EditorMainWindowDeps deps = windowDeps();
    deps.physics = &physics;
    Meow2::Editor::EditorMainWindow window{deps};
    window.tick();
    auto* toolbar = window.findChild<QToolBar*>(u"MainToolbar"_s);
    ASSERT_NE(toolbar, nullptr);
    const auto action = [toolbar](const QString& text) -> QAction*
    {
        for (QAction* candidate : toolbar->actions())
        {
            if (candidate->text() == text)
            {
                return candidate;
            }
        }
        return nullptr;
    };
    QAction* play = action(u"Play"_s);
    QAction* pause = action(u"Pause"_s);
    ASSERT_NE(play, nullptr);
    ASSERT_NE(pause, nullptr);
    EXPECT_FALSE(play->icon().isNull()) << "a play icon, not the word";
    EXPECT_FALSE(pause->icon().isNull());
    EXPECT_FALSE(pause->isEnabled()) << "Pause only while playing";

    play->trigger();
    window.tick();
    if (!window.playMode().playing())
    {
        GTEST_SKIP() << "built without physics (MEOW2_PHYSICS_BACKEND=None)";
    }
    EXPECT_TRUE(play->isChecked()) << "shows Stop while playing";
    EXPECT_EQ(play->text(), u"Stop"_s);
    EXPECT_TRUE(pause->isEnabled());
    pause->trigger();
    window.tick();
    EXPECT_TRUE(window.playMode().paused());
    EXPECT_TRUE(pause->isChecked());
    pause->trigger();
    window.tick();
    EXPECT_FALSE(window.playMode().paused());
    play->trigger();
    window.tick();
    EXPECT_FALSE(window.playMode().playing());
    EXPECT_FALSE(pause->isEnabled());
}

// T7 (#248): in Play, W walks a playerInput character where the main camera looks (on the ground) and Space makes
// it jump; a Space pressed before Play doesn't; a character without playerInput stays put.
TEST_F(PlayModeTest, PlayerInputMovesTheCharacter)
{
    using Meow2::Input::Key;
    using Meow2::Input::KeyInput;
    Meow2::Physics::PhysicsLibrary physics{m_log};
    Meow2::Editor::PlayMode play{{.commands = m_commands,
                                  .history = m_history,
                                  .world = m_world,
                                  .jobs = m_jobs,
                                  .physics = &physics,
                                  .log = m_log,
                                  .input = &m_input}};
    const BoxOnFloor scene = makeBoxOnFloor(m_commands);
    const QString player = ok(m_commands, u"entity.create", {{u"name"_s, u"Player"_s}}).value(u"id").toString();
    ok(m_commands, u"component.add", {{u"id"_s, player}, {u"component"_s, u"CharacterController"_s}});
    setField(m_commands, player, u"CharacterController"_s, u"playerInput"_s, true);
    setField(m_commands, player, u"LocalTransform"_s, u"position"_s, QJsonArray{-5.0, 0.0, 0.0});
    const QString npc = ok(m_commands, u"entity.create", {{u"name"_s, u"Npc"_s}}).value(u"id").toString();
    ok(m_commands, u"component.add", {{u"id"_s, npc}, {u"component"_s, u"CharacterController"_s}});
    setField(m_commands, npc, u"LocalTransform"_s, u"position"_s, QJsonArray{5.0, 0.0, 5.0});
    // The main camera looks along +X, tilted down: W walks along +X, level.
    const QString camera = ok(m_commands, u"entity.create", {{u"name"_s, u"Camera"_s}}).value(u"id").toString();
    ok(m_commands, u"component.add", {{u"id"_s, camera}, {u"component"_s, u"Camera"_s}});
    setField(m_commands, camera, u"Camera"_s, u"main"_s, true);
    m_world.update(nullptr);
    const entt::entity cameraEntity = entityOf(m_world, camera);
    const DirectX::XMVECTOR yawPitch =
        DirectX::XMQuaternionRotationRollPitchYaw(Meow2::Math::toRadians(30.0F), Meow2::Math::toRadians(90.0F), 0.0F);
    Meow2::Math::Transform look{.position = {0.0F, 3.0F, 0.0F}, .rotation = {}, .scale = {1.0F, 1.0F, 1.0F}};
    DirectX::XMStoreFloat4(&look.rotation, yawPitch);
    m_world.hierarchy().setLocal(cameraEntity, look);
    m_world.update(nullptr);
    static_cast<void>(scene);

    // Space before Play: used up by the editor's fixed steps, so it doesn't jump at Play's start.
    m_input.submit(KeyInput{.key = Key::Space, .down = true});
    m_input.beginFrame();
    play.fixedUpdate(1.0F / 60.0F);
    m_input.submit(KeyInput{.key = Key::Space, .down = false});
    m_input.beginFrame();

    const Meow2::Result<QJsonValue> started = m_commands.execute(u"play.start");
    if (!started && started.error().code == Meow2::ErrorCode::Unsupported)
    {
        GTEST_SKIP() << "built without physics (MEOW2_PHYSICS_BACKEND=None)";
    }
    ASSERT_TRUE(started) << started.error().message;
    EXPECT_TRUE(started->toObject().value(u"warnings").toArray().isEmpty());
    const entt::entity playerEntity = entityOf(m_world, player);
    const entt::entity npcEntity = entityOf(m_world, npc);
    const auto at = [this](entt::entity entity)
    {
        return m_world.scene().registry().get<Meow2::Scene::LocalTransform>(entity).value.position;
    };
    const auto steps = [&play](int count)
    {
        for (int i = 0; i < count; ++i)
        {
            play.fixedUpdate(1.0F / 60.0F);
        }
    };
    steps(10);
    EXPECT_NEAR(at(playerEntity).y, 0.0F, 0.05F) << "no jump from the Space pressed before Play";

    m_input.submit(KeyInput{.key = Key::W, .down = true});
    m_input.beginFrame();
    steps(30); // half a second at its 4 m/s
    m_input.submit(KeyInput{.key = Key::W, .down = false});
    m_input.beginFrame();
    steps(5);
    EXPECT_NEAR(at(playerEntity).x, -5.0F + 2.0F, 0.3F) << "along the camera's forward";
    EXPECT_NEAR(at(playerEntity).z, 0.0F, 0.05F);
    EXPECT_NEAR(at(playerEntity).y, 0.0F, 0.05F) << "level, though the camera looks down";

    m_input.submit(KeyInput{.key = Key::Space, .down = true});
    m_input.beginFrame();
    steps(1);
    m_input.submit(KeyInput{.key = Key::Space, .down = false});
    m_input.beginFrame();
    steps(15);
    EXPECT_GT(at(playerEntity).y, 0.5F) << "jumped";
    steps(90);
    EXPECT_NEAR(at(playerEntity).y, 0.0F, 0.05F) << "landed";
    EXPECT_NEAR(at(npcEntity).x, 5.0F, 0.01F) << "no playerInput: it stays";
    EXPECT_NEAR(at(npcEntity).z, 5.0F, 0.01F);
    ok(m_commands, u"play.stop");
}

// T8 (#248): a selected character shows its capsule standing on its origin; a selected joint shows its anchor, its
// axis and a line to the entity it's connected to.
TEST_F(PlayModeTest, JointAndCharacterLines)
{
    const BoxOnFloor scene = makeBoxOnFloor(m_commands);
    const QString player = ok(m_commands, u"entity.create", {{u"name"_s, u"Player"_s}}).value(u"id").toString();
    ok(m_commands, u"component.add", {{u"id"_s, player}, {u"component"_s, u"CharacterController"_s}});
    setField(m_commands, player, u"LocalTransform"_s, u"position"_s, QJsonArray{2.0, 0.0, 0.0});
    ok(m_commands, u"component.add", {{u"id"_s, scene.box}, {u"component"_s, u"Joint"_s}});
    setField(m_commands, scene.box, u"Joint"_s, u"type"_s, u"hinge"_s);
    setField(m_commands, scene.box, u"Joint"_s, u"anchor"_s, QJsonArray{0.0, 1.0, 0.0});
    setField(m_commands, scene.box, u"Joint"_s, u"connected"_s, scene.floor);
    m_world.update(nullptr);
    const auto meshOf = [](entt::entity) -> std::optional<Meow2::AssetId>
    {
        return std::nullopt;
    };
    const auto isJoint = [](const Meow2::Renderer::DebugLine& line)
    {
        return line.color.r == Meow2::Editor::c_jointColor.r && line.color.g == Meow2::Editor::c_jointColor.g &&
               line.color.b == Meow2::Editor::c_jointColor.b;
    };

    const std::vector<entt::entity> character{entityOf(m_world, player)};
    const std::vector<Meow2::Renderer::DebugLine> capsule =
        Meow2::Editor::colliderLines(m_world.scene(), character, m_world.collisionMeshes(), meshOf);
    ASSERT_FALSE(capsule.empty());
    float lowest = 1e9F;
    float highest = -1e9F;
    for (const Meow2::Renderer::DebugLine& line : capsule)
    {
        lowest = std::min({lowest, line.from.y, line.to.y});
        highest = std::max({highest, line.from.y, line.to.y});
        EXPECT_NEAR(line.from.x, 2.0F, 0.31F) << "within its 0.3 m radius";
    }
    EXPECT_NEAR(lowest, 0.0F, 1e-3F) << "standing on its origin";
    EXPECT_NEAR(highest, 1.8F, 1e-3F) << "its height";

    const std::vector<entt::entity> box{entityOf(m_world, scene.box)};
    const std::vector<Meow2::Renderer::DebugLine> lines =
        Meow2::Editor::colliderLines(m_world.scene(), box, m_world.collisionMeshes(), meshOf);
    const auto jointLines = std::ranges::count_if(lines, isJoint);
    EXPECT_EQ(jointLines, 5) << "a cross (3), the hinge axis (1) and the line to the floor (1)";
    const auto toFloor = std::ranges::find_if(lines, [&](const Meow2::Renderer::DebugLine& line)
                                              { return isJoint(line) && std::abs(line.to.y + 0.5F) < 1e-4F; });
    ASSERT_NE(toFloor, lines.end()) << "ends at the floor's origin";
    EXPECT_NEAR(toFloor->from.y, 4.0F, 1e-4F) << "from the anchor, 1 m above the box at 3 m";
}

// #256 T7: a new 2D scene (scene.new mode 2d) has a 2D Environment and an orthographic main camera; a RigidBody2D
// with a Collider2D falls onto a static Collider2D in Play, and Stop puts it back.
TEST_F(PlayModeTest, TwoDSceneAndPhysics)
{
    ok(m_commands, u"scene.new", {{u"discard"_s, true}, {u"mode"_s, u"2d"_s}});
    ASSERT_TRUE(Meow2::Scene::is2D(m_world.scene()));
    bool orthographic = false;
    for (const auto [entity, camera] : m_world.scene().registry().view<Meow2::Scene::Camera>().each())
    {
        orthographic = camera.main && camera.lens.type == Meow2::Math::ProjectionType::Orthographic;
    }
    EXPECT_TRUE(orthographic) << "the main camera looks at the plane, orthographic";
    EXPECT_FALSE(m_commands.execute(u"scene.new", {{u"discard"_s, true}, {u"mode"_s, u"4d"_s}})) << "3d or 2d only";

    Meow2::Physics::PhysicsLibrary physics{m_log};
    Meow2::Physics2D::PhysicsLibrary2D physics2D{m_log};
    Meow2::Editor::PlayMode play{{.commands = m_commands,
                                  .history = m_history,
                                  .world = m_world,
                                  .jobs = m_jobs,
                                  .physics = &physics,
                                  .log = m_log,
                                  .physics2D = &physics2D}};
    const QString ground = ok(m_commands, u"entity.create", {{u"name"_s, u"Ground"_s}}).value(u"id").toString();
    ok(m_commands, u"component.add", {{u"id"_s, ground}, {u"component"_s, u"Collider2D"_s}});
    setField(m_commands, ground, u"Collider2D"_s, u"width"_s, 20.0);
    setField(m_commands, ground, u"LocalTransform"_s, u"position"_s, QJsonArray{0.0, -0.5, 0.0});
    const QString crate = ok(m_commands, u"entity.create", {{u"name"_s, u"Crate"_s}}).value(u"id").toString();
    ok(m_commands, u"component.add", {{u"id"_s, crate}, {u"component"_s, u"Collider2D"_s}});
    ok(m_commands, u"component.add", {{u"id"_s, crate}, {u"component"_s, u"RigidBody2D"_s}});
    setField(m_commands, crate, u"LocalTransform"_s, u"position"_s, QJsonArray{0.0, 3.0, 0.0});
    m_world.update(nullptr);

    const Meow2::Result<QJsonValue> started = m_commands.execute(u"play.start");
    if (!started && started.error().code == Meow2::ErrorCode::Unsupported)
    {
        GTEST_SKIP() << "built without physics";
    }
    ASSERT_TRUE(started) << started.error().message;
    if (!Meow2::Physics2D::physicsAvailable())
    {
        EXPECT_EQ(started->toObject().value(u"bodies2D").toInt(), 0);
        GTEST_SKIP() << "built without 2D physics";
    }
    EXPECT_EQ(started->toObject().value(u"bodies2D").toInt(), 2);
    for (int i = 0; i < 120; ++i)
    {
        play.fixedUpdate(1.0F / 60.0F);
    }
    const entt::entity fallen = entityOf(m_world, crate);
    EXPECT_NEAR(m_world.scene().registry().get<Meow2::Scene::LocalTransform>(fallen).value.position.y, 0.5F, 0.05F);
    EXPECT_EQ(ok(m_commands, u"play.state").value(u"bodies2D").toInt(), 2);
    ok(m_commands, u"play.stop");
    EXPECT_FLOAT_EQ(
        m_world.scene().registry().get<Meow2::Scene::LocalTransform>(entityOf(m_world, crate)).value.position.y, 3.0F)
        << "Stop puts it back";
    EXPECT_TRUE(Meow2::Scene::is2D(m_world.scene())) << "and the scene is still 2D";
}

// #270 T13: in Play, holding D walks a playerInput CharacterController2D right and Space makes it jump; a selected one
// shows its capsule in the plane.
TEST_F(PlayModeTest, KeysDriveA2DCharacter)
{
    using Meow2::Input::Key;
    using Meow2::Input::KeyInput;
    ok(m_commands, u"scene.new", {{u"discard"_s, true}, {u"mode"_s, u"2d"_s}});
    Meow2::Physics::PhysicsLibrary physics{m_log};
    Meow2::Physics2D::PhysicsLibrary2D physics2D{m_log};
    Meow2::Editor::PlayMode play{{.commands = m_commands,
                                  .history = m_history,
                                  .world = m_world,
                                  .jobs = m_jobs,
                                  .physics = &physics,
                                  .log = m_log,
                                  .input = &m_input,
                                  .physics2D = &physics2D}};
    const QString ground = ok(m_commands, u"entity.create", {{u"name"_s, u"Ground"_s}}).value(u"id").toString();
    ok(m_commands, u"component.add", {{u"id"_s, ground}, {u"component"_s, u"Collider2D"_s}});
    setField(m_commands, ground, u"Collider2D"_s, u"width"_s, 40.0);
    setField(m_commands, ground, u"LocalTransform"_s, u"position"_s, QJsonArray{0.0, -0.5, 0.0});
    const QString hero = ok(m_commands, u"entity.create", {{u"name"_s, u"Hero"_s}}).value(u"id").toString();
    ok(m_commands, u"component.add", {{u"id"_s, hero}, {u"component"_s, u"CharacterController2D"_s}});
    setField(m_commands, hero, u"CharacterController2D"_s, u"playerInput"_s, true);
    setField(m_commands, hero, u"CharacterController2D"_s, u"moveSpeed"_s, 4.0);
    setField(m_commands, hero, u"LocalTransform"_s, u"position"_s, QJsonArray{-5.0, 0.0, 0.0});
    m_world.update(nullptr);

    const std::vector<entt::entity> selected{entityOf(m_world, hero)};
    const auto meshOf = [](entt::entity) -> std::optional<Meow2::AssetId>
    {
        return std::nullopt;
    };
    const std::vector<Meow2::Renderer::DebugLine> capsule =
        Meow2::Editor::colliderLines(m_world.scene(), selected, m_world.collisionMeshes(), meshOf);
    ASSERT_FALSE(capsule.empty());
    float highest = -1e9F;
    for (const Meow2::Renderer::DebugLine& line : capsule)
    {
        highest = std::max({highest, line.from.y, line.to.y});
        EXPECT_NEAR(line.from.z, 0.0F, 1e-4F) << "in the plane";
    }
    EXPECT_NEAR(highest, 1.8F, 1e-3F) << "its height, standing on its origin";

    const Meow2::Result<QJsonValue> started = m_commands.execute(u"play.start");
    if (!started && started.error().code == Meow2::ErrorCode::Unsupported)
    {
        GTEST_SKIP() << "built without physics";
    }
    ASSERT_TRUE(started) << started.error().message;
    if (!Meow2::Physics2D::physicsAvailable())
    {
        GTEST_SKIP() << "built without 2D physics";
    }
    EXPECT_TRUE(started->toObject().value(u"warnings").toArray().isEmpty());
    const entt::entity entity = entityOf(m_world, hero);
    const auto at = [this, entity]
    {
        return m_world.scene().registry().get<Meow2::Scene::LocalTransform>(entity).value.position;
    };
    const auto steps = [&play](int count)
    {
        for (int i = 0; i < count; ++i)
        {
            play.fixedUpdate(1.0F / 60.0F);
        }
    };
    steps(10);
    EXPECT_NEAR(at().y, 0.0F, 0.02F) << "standing";

    m_input.submit(KeyInput{.key = Key::D, .down = true});
    m_input.beginFrame();
    steps(30); // half a second at 4 m/s
    m_input.submit(KeyInput{.key = Key::D, .down = false});
    m_input.beginFrame();
    steps(5);
    EXPECT_NEAR(at().x, -5.0F + 2.0F, 0.15F) << "D walks right";
    EXPECT_NEAR(at().y, 0.0F, 0.02F);

    m_input.submit(KeyInput{.key = Key::Space, .down = true});
    m_input.beginFrame();
    steps(1);
    m_input.submit(KeyInput{.key = Key::Space, .down = false});
    m_input.beginFrame();
    steps(15);
    EXPECT_GT(at().y, 0.5F) << "jumped";
    steps(90);
    EXPECT_NEAR(at().y, 0.0F, 0.02F) << "landed";
    ok(m_commands, u"play.stop");
    EXPECT_FLOAT_EQ(at().x, -5.0F) << "Stop puts it back";
}

// #276 T13: Play runs an entity's Lua script (onStart, then onFixedUpdate before the physics and onUpdate every
//           frame), reloads it when the file changes, keeping its state, lists its errors in play.state, and Stop
//           puts the scene back.
TEST_F(PlayModeTest, RunsScripts)
{
    if (!Meow2::Scripting::scriptLanguageAvailable(Meow2::Scripting::ScriptLanguage::Lua))
    {
        GTEST_SKIP() << "built without Lua (MEOW2_SCRIPTING_LUA)";
    }
    Meow2::Physics::PhysicsLibrary physics{m_log};
    Meow2::Editor::PlayMode play{{.commands = m_commands,
                                  .history = m_history,
                                  .world = m_world,
                                  .jobs = m_jobs,
                                  .physics = &physics,
                                  .log = m_log,
                                  .input = &m_input,
                                  .physics2D = nullptr}};
    Meow2::Editor::AssetCommands assets{{.commands = m_commands,
                                         .document = *m_document,
                                         .assets = m_assets,
                                         .world = m_world,
                                         .jobs = m_jobs,
                                         .log = m_log}};
    std::filesystem::create_directories(m_project / "Assets");
    ok(m_commands, u"project.setScriptLanguage", {{u"language"_s, u"lua"_s}});
    const QString script =
        ok(m_commands, u"script.create", {{u"path"_s, u"Assets/Mover.lua"_s}}).value(u"id").toString();
    ASSERT_FALSE(script.isEmpty());
    const auto writeScript = [this](std::string_view text)
    {
        std::ofstream file(m_project / "Assets" / "Mover.lua", std::ios::binary | std::ios::trunc);
        file << text;
    };
    writeScript(R"(
local Mover = {}
function Mover:onStart() self.steps = 0 end
function Mover:onFixedUpdate(dt) self.steps = self.steps + 1 end
function Mover:onUpdate(dt) self.entity:setPosition(self.steps, 0, 0) end
return Mover
)");
    const QString mover = ok(m_commands, u"entity.create", {{u"name"_s, u"Mover"_s}}).value(u"id").toString();
    ok(m_commands, u"component.add", {{u"id"_s, mover}, {u"component"_s, u"Script"_s}});
    setField(m_commands, mover, u"Script"_s, u"scripts"_s, QJsonArray{script});

    const Meow2::Result<QJsonValue> started = m_commands.execute(u"play.start");
    if (!started && started.error().code == Meow2::ErrorCode::Unsupported)
    {
        GTEST_SKIP() << "built without physics (MEOW2_PHYSICS_BACKEND=None)";
    }
    ASSERT_TRUE(started) << started.error().message;
    EXPECT_TRUE(started->toObject().value(u"warnings").toArray().isEmpty())
        << QJsonDocument(started->toObject()).toJson().toStdString();
    const entt::entity entity = entityOf(m_world, mover);
    const auto x = [&]
    {
        return m_world.scene().registry().get<Meow2::Scene::LocalTransform>(entity).value.position.x;
    };
    for (int i = 0; i < 3; ++i)
    {
        play.fixedUpdate(1.0F / 60.0F);
    }
    play.update(1.0F / 60.0F);
    EXPECT_FLOAT_EQ(x(), 3.0F);
    QJsonObject state = ok(m_commands, u"play.state");
    EXPECT_EQ(state.value(u"scripts").toInt(), 1);
    EXPECT_EQ(state.value(u"scriptsStopped").toInt(), 0);

    // Saved while playing: the next check (twice a second) reloads it, and the instance keeps its steps.
    writeScript(R"(
local Mover = {}
function Mover:onFixedUpdate(dt) self.steps = self.steps + 10 end
function Mover:onUpdate(dt)
    self.entity:setPosition(self.steps, 0, 0)
    if self.steps > 20 then error("too far") end
end
return Mover
)");
    play.update(0.6F);
    play.fixedUpdate(1.0F / 60.0F);
    play.update(1.0F / 60.0F);
    EXPECT_FLOAT_EQ(x(), 13.0F) << "3 steps kept, then one of the new version's";
    play.fixedUpdate(1.0F / 60.0F);
    play.update(1.0F / 60.0F);
    state = ok(m_commands, u"play.state");
    EXPECT_EQ(state.value(u"scriptsStopped").toInt(), 1);
    const QJsonArray errors = state.value(u"scriptErrors").toArray();
    ASSERT_EQ(errors.size(), 1);
    EXPECT_TRUE(errors[0].toString().contains(u"Assets/Mover.lua:6:"_s)) << errors[0].toString().toStdString();

    ok(m_commands, u"play.stop");
    EXPECT_FLOAT_EQ(
        m_world.scene().registry().get<Meow2::Scene::LocalTransform>(entityOf(m_world, mover)).value.position.x, 0.0F)
        << "Stop puts the scene back";
}

// #278 T12: on Play, scripts start with their entity's property overrides, require project files, and hear the
//           physics: a box lands on the floor and its script names it after what it hit.
TEST_F(PlayModeTest, ScriptsHearCollisions)
{
    if (!Meow2::Scripting::scriptLanguageAvailable(Meow2::Scripting::ScriptLanguage::Lua))
    {
        GTEST_SKIP() << "built without Lua (MEOW2_SCRIPTING_LUA)";
    }
    Meow2::Physics::PhysicsLibrary physics{m_log};
    Meow2::Editor::PlayMode play{{.commands = m_commands,
                                  .history = m_history,
                                  .world = m_world,
                                  .jobs = m_jobs,
                                  .physics = &physics,
                                  .log = m_log,
                                  .input = &m_input,
                                  .physics2D = nullptr}};
    Meow2::Editor::AssetCommands assets{{.commands = m_commands,
                                         .document = *m_document,
                                         .assets = m_assets,
                                         .world = m_world,
                                         .jobs = m_jobs,
                                         .log = m_log}};
    std::filesystem::create_directories(m_project / "Assets" / "Scripts");
    ok(m_commands, u"project.setScriptLanguage", {{u"language"_s, u"lua"_s}});
    const QString script =
        ok(m_commands, u"script.create", {{u"path"_s, u"Assets/Scripts/Lander.lua"_s}}).value(u"id").toString();
    {
        std::ofstream file(m_project / "Assets" / "Scripts" / "Lander.lua", std::ios::binary | std::ios::trunc);
        file << R"(
local words = require("words")
local Lander = { label = "unset" }
function Lander:onCollisionEnter(other) self.entity:setName(words.join(self.label, other:name())) end
return Lander
)";
    }
    {
        std::ofstream file(m_project / "Assets" / "Scripts" / "words.lua", std::ios::binary | std::ios::trunc);
        file << "return { join = function(a, b) return a .. ':' .. b end }";
    }
    const BoxOnFloor made = makeBoxOnFloor(m_commands);
    ok(m_commands, u"component.add", {{u"id"_s, made.box}, {u"component"_s, u"Script"_s}});
    setField(m_commands, made.box, u"Script"_s, u"scripts"_s, QJsonArray{script});
    setField(m_commands, made.box, u"Script"_s, u"properties"_s, QJsonArray{u"label=landed"_s});

    const Meow2::Result<QJsonValue> started = m_commands.execute(u"play.start");
    if (!started && started.error().code == Meow2::ErrorCode::Unsupported)
    {
        GTEST_SKIP() << "built without physics (MEOW2_PHYSICS_BACKEND=None)";
    }
    ASSERT_TRUE(started) << started.error().message;
    EXPECT_TRUE(started->toObject().value(u"warnings").toArray().isEmpty())
        << QJsonDocument(started->toObject()).toJson().toStdString();
    for (int i = 0; i < 120; ++i)
    {
        play.fixedUpdate(1.0F / 60.0F);
    }
    EXPECT_EQ(m_world.scene().registry().get<Meow2::Scene::NameComponent>(entityOf(m_world, made.box)).name,
              "landed:Floor");
    const QJsonObject state = ok(m_commands, u"play.state");
    EXPECT_TRUE(state.value(u"scriptErrors").toArray().isEmpty())
        << QJsonDocument(state.value(u"scriptErrors").toArray()).toJson().toStdString();
    ok(m_commands, u"play.stop");
    EXPECT_EQ(m_world.scene().registry().get<Meow2::Scene::NameComponent>(entityOf(m_world, made.box)).name, "Box");
}

// #282 T14: Play starts the scene's AudioSources marked play-on-start (a voice in play.state and audio.state), Pause
//           pauses the sound, and Stop stops every voice.
TEST_F(PlayModeTest, PlaysAudio)
{
    if (!m_audio)
    {
        GTEST_SKIP() << "built without sound (MEOW2_AUDIO_BACKEND=None)";
    }
    Meow2::Physics::PhysicsLibrary physics{m_log};
    Meow2::Editor::PlayMode play{{.commands = m_commands,
                                  .history = m_history,
                                  .world = m_world,
                                  .jobs = m_jobs,
                                  .physics = &physics,
                                  .log = m_log,
                                  .audio = m_audio.get(),
                                  .sounds = m_sounds.get()}};
    Meow2::Editor::AssetCommands assets{{.commands = m_commands,
                                         .document = *m_document,
                                         .assets = m_assets,
                                         .world = m_world,
                                         .jobs = m_jobs,
                                         .log = m_log,
                                         .audio = m_audio.get(),
                                         .sounds = m_sounds.get()}};
    std::filesystem::create_directories(m_project / "Assets");
    Meow2::Tests::writeTestWav(m_project / "Assets" / "Hum.wav", 48000);
    const QString sound = ok(m_commands, u"sound.info", {{u"sound"_s, u"Assets/Hum.wav"_s}}).value(u"id").toString();
    ASSERT_FALSE(sound.isEmpty());
    const QString speaker = ok(m_commands, u"entity.create", {{u"name"_s, u"Speaker"_s}}).value(u"id").toString();
    ok(m_commands, u"component.add", {{u"id"_s, speaker}, {u"component"_s, u"AudioSource"_s}});
    setField(m_commands, speaker, u"AudioSource"_s, u"sound"_s, sound);
    setField(m_commands, speaker, u"AudioSource"_s, u"loop"_s, true);

    const Meow2::Result<QJsonValue> started = m_commands.execute(u"play.start");
    if (!started && started.error().code == Meow2::ErrorCode::Unsupported)
    {
        GTEST_SKIP() << "built without physics (MEOW2_PHYSICS_BACKEND=None)";
    }
    ASSERT_TRUE(started) << started.error().message;
    play.fixedUpdate(1.0F / 60.0F);
    play.update(1.0F / 60.0F);
    EXPECT_EQ(ok(m_commands, u"play.state").value(u"voices").toInt(), 1) << "the speaker plays on start";
    EXPECT_EQ(ok(m_commands, u"audio.state").value(u"voices").toInt(), 1);

    ok(m_commands, u"play.pause");
    EXPECT_TRUE(ok(m_commands, u"audio.state").value(u"paused").toBool()) << "Pause pauses the sound too";
    ok(m_commands, u"play.resume");
    EXPECT_FALSE(ok(m_commands, u"audio.state").value(u"paused").toBool());

    ok(m_commands, u"play.stop");
    m_audio->update(); // stopped voices are reclaimed at the next update, as the editor's loop does every frame
    EXPECT_EQ(ok(m_commands, u"audio.state").value(u"voices").toInt(), 0) << "Stop silences the scene";
    EXPECT_FALSE(ok(m_commands, u"audio.state").value(u"paused").toBool());
}

// #288 T16: in Play, ui.press and a click in the game view's UI reach the button's script (onClick), a toggle's
//           value its onValueChanged; paused, clicks are dropped; ui.press is refused after Stop.
TEST_F(PlayModeTest, UiPressReachesScripts)
{
    if (!Meow2::Scripting::scriptLanguageAvailable(Meow2::Scripting::ScriptLanguage::Lua))
    {
        GTEST_SKIP() << "built without Lua (MEOW2_SCRIPTING_LUA)";
    }
    Meow2::Physics::PhysicsLibrary physics{m_log};
    Meow2::Editor::PlayMode play{{.commands = m_commands,
                                  .history = m_history,
                                  .world = m_world,
                                  .jobs = m_jobs,
                                  .physics = &physics,
                                  .log = m_log,
                                  .input = &m_input,
                                  .physics2D = nullptr}};
    Meow2::Editor::AssetCommands assets{{.commands = m_commands,
                                         .document = *m_document,
                                         .assets = m_assets,
                                         .world = m_world,
                                         .jobs = m_jobs,
                                         .log = m_log}};
    std::filesystem::create_directories(m_project / "Assets");
    ok(m_commands, u"project.setScriptLanguage", {{u"language"_s, u"lua"_s}});
    const QString script =
        ok(m_commands, u"script.create", {{u"path"_s, u"Assets/Counter.lua"_s}}).value(u"id").toString();
    {
        std::ofstream file(m_project / "Assets" / "Counter.lua", std::ios::binary | std::ios::trunc);
        file << R"(
local Counter = {}
function Counter:onStart() self.clicks = 0 end
function Counter:onClick()
    self.clicks = self.clicks + 1
    self.entity:setName("clicks " .. self.clicks)
end
function Counter:onValueChanged(value) self.entity:setName("value " .. value) end
return Counter
)";
    }
    const QString button = ok(m_commands, u"ui.create", {{u"kind"_s, u"button"_s}}).value(u"id").toString();
    const QString toggle = ok(m_commands, u"ui.create", {{u"kind"_s, u"toggle"_s}}).value(u"id").toString();
    for (const QString& id : {button, toggle})
    {
        ok(m_commands, u"component.add", {{u"id"_s, id}, {u"component"_s, u"Script"_s}});
        setField(m_commands, id, u"Script"_s, u"scripts"_s, QJsonArray{script});
    }
    setField(m_commands, toggle, u"UiRect"_s, u"y"_s, 200.0); // out of the button's way

    const Meow2::Result<QJsonValue> started = m_commands.execute(u"play.start");
    if (!started && started.error().code == Meow2::ErrorCode::Unsupported)
    {
        GTEST_SKIP() << "built without physics (MEOW2_PHYSICS_BACKEND=None)";
    }
    ASSERT_TRUE(started) << started.error().message;
    const auto name = [this](const QString& id)
    {
        return m_world.scene().registry().get<Meow2::Scene::NameComponent>(entityOf(m_world, id)).name;
    };

    ok(m_commands, u"ui.press", {{u"id"_s, button}});
    play.update(1.0F / 60.0F);
    EXPECT_EQ(name(button), "clicks 1");
    const QJsonObject pressed = ok(m_commands, u"ui.press", {{u"id"_s, toggle}});
    EXPECT_EQ(pressed.value(u"value").toDouble(), 1.0);
    play.update(1.0F / 60.0F);
    EXPECT_EQ(name(toggle), "value 1.0");

    // A click in the game view: the button sits at the middle of a 1920 × 1080 view.
    static_cast<void>(m_world.buildUi(1920, 1080));
    m_world.interactUi({.inside = true, .x = 960.0F, .y = 540.0F, .down = true, .pressed = true}, {});
    m_world.interactUi({.inside = true, .x = 960.0F, .y = 540.0F, .released = true}, {});
    play.update(1.0F / 60.0F);
    EXPECT_EQ(name(button), "clicks 2");

    ok(m_commands, u"play.pause");
    ok(m_commands, u"ui.press", {{u"id"_s, button}});
    play.update(1.0F / 60.0F);
    ok(m_commands, u"play.resume");
    play.update(1.0F / 60.0F);
    EXPECT_EQ(name(button), "clicks 2") << "the paused click was dropped";

    ok(m_commands, u"play.stop");
    EXPECT_FALSE(m_commands.execute(u"ui.press", {{u"id"_s, button}}));
}

// #290 T19: in Play, typing into an input field in the game view calls its script's onTextChanged, Enter its
//           onSubmit, both with the text; Ctrl+C puts the selection on the clipboard.
TEST_F(PlayModeTest, InputFieldReachesScripts)
{
    if (!Meow2::Scripting::scriptLanguageAvailable(Meow2::Scripting::ScriptLanguage::Lua))
    {
        GTEST_SKIP() << "built without Lua (MEOW2_SCRIPTING_LUA)";
    }
    Meow2::Physics::PhysicsLibrary physics{m_log};
    Meow2::Editor::PlayMode play{{.commands = m_commands,
                                  .history = m_history,
                                  .world = m_world,
                                  .jobs = m_jobs,
                                  .physics = &physics,
                                  .log = m_log,
                                  .input = &m_input,
                                  .physics2D = nullptr}};
    Meow2::Editor::AssetCommands assets{{.commands = m_commands,
                                         .document = *m_document,
                                         .assets = m_assets,
                                         .world = m_world,
                                         .jobs = m_jobs,
                                         .log = m_log}};
    std::filesystem::create_directories(m_project / "Assets");
    ok(m_commands, u"project.setScriptLanguage", {{u"language"_s, u"lua"_s}});
    const QString script =
        ok(m_commands, u"script.create", {{u"path"_s, u"Assets/Form.lua"_s}}).value(u"id").toString();
    {
        std::ofstream file(m_project / "Assets" / "Form.lua", std::ios::binary | std::ios::trunc);
        file << R"lua(
local Form = {}
function Form:onTextChanged(text) self.entity:setName("typed " .. text) end
function Form:onSubmit(text)
    self.entity:setName("sent " .. text .. " " .. tostring(regex.test("^\\w+$", text)))
end
return Form
)lua";
    }
    const QString field = ok(m_commands, u"ui.create", {{u"kind"_s, u"inputField"_s}}).value(u"id").toString();
    ok(m_commands, u"component.add", {{u"id"_s, field}, {u"component"_s, u"Script"_s}});
    setField(m_commands, field, u"Script"_s, u"scripts"_s, QJsonArray{script});

    const Meow2::Result<QJsonValue> started = m_commands.execute(u"play.start");
    if (!started && started.error().code == Meow2::ErrorCode::Unsupported)
    {
        GTEST_SKIP() << "built without physics (MEOW2_PHYSICS_BACKEND=None)";
    }
    ASSERT_TRUE(started) << started.error().message;
    const auto name = [this](const QString& id)
    {
        return m_world.scene().registry().get<Meow2::Scene::NameComponent>(entityOf(m_world, id)).name;
    };

    // The field sits at the middle of a 1920 × 1080 view: a click there starts the edit.
    static_cast<void>(m_world.buildUi(1920, 1080));
    m_world.interactUi({.inside = true, .x = 960.0F, .y = 540.0F, .down = true, .pressed = true}, {});
    m_world.interactUi({.inside = true, .x = 960.0F, .y = 540.0F, .released = true}, {});
    m_world.interactUi({}, {.text = "hello"});
    play.update(1.0F / 60.0F);
    EXPECT_EQ(name(field), "typed hello");
    m_world.interactUi({}, {.submit = true});
    play.update(1.0F / 60.0F);
    EXPECT_EQ(name(field), "sent hello true");
    EXPECT_EQ(m_world.scene().registry().get<Meow2::GameUi::UiInputField>(entityOf(m_world, field)).text, "hello");

    m_world.interactUi({}, {.selectAll = true, .copy = true});
    play.update(1.0F / 60.0F);
    EXPECT_EQ(QGuiApplication::clipboard()->text(), u"hello"_s);

    ok(m_commands, u"play.stop");
    EXPECT_EQ(m_world.scene().registry().get<Meow2::GameUi::UiInputField>(entityOf(m_world, field)).text, "")
        << "Stop puts the scene back";
}

// #325 T17: behaviorTree.state shows a playing character's blackboard and which nodes ran; not without playing, and not
//           for an entity without a tree.
TEST_F(PlayModeTest, BehaviorTreeState)
{
    std::filesystem::create_directories(m_project / "Assets");
    std::ofstream(m_project / "Assets" / "Idle.m2tree", std::ios::binary) << R"(format = "meow2.behaviortree"
version = 1
root = 1

[[key]]
name = "tired"
type = "bool"

[[key]]
name = "friend"
type = "entity"

[[node]]
id = 1
kind = "selector"
children = [2, 3]

[[node]]
id = 2
kind = "condition"
key = "tired"
compare = "isSet"

[[node]]
id = 3
kind = "wait"
seconds = 100
)";
    const Meow2::Result<std::string> source = m_document->virtualPath(u"Assets/Idle.m2tree"_s, {".m2tree"});
    ASSERT_TRUE(source) << source.error().message;
    const Meow2::Result<Meow2::AssetId> tree = m_assets.importSource(*source);
    ASSERT_TRUE(tree) << tree.error().message;
    Meow2::Physics::PhysicsLibrary physics{m_log};
    Meow2::Editor::PlayMode play{{.commands = m_commands,
                                  .history = m_history,
                                  .world = m_world,
                                  .jobs = m_jobs,
                                  .physics = &physics,
                                  .log = m_log}};
    const QString guard = ok(m_commands, u"entity.create", {{u"name"_s, u"Guard"_s}}).value(u"id").toString();
    const QString plain = ok(m_commands, u"entity.create", {{u"name"_s, u"Plain"_s}}).value(u"id").toString();
    ok(m_commands, u"component.add", {{u"id"_s, guard}, {u"component"_s, u"BehaviorTree"_s}});
    setField(m_commands, guard, u"BehaviorTree"_s, u"tree"_s, QString::fromStdString(tree->uuid().toString()));
    EXPECT_FALSE(m_commands.execute(u"behaviorTree.state", {{u"id"_s, guard}})) << "not playing";

    const Meow2::Result<void> started = play.start();
    if (!started && started.error().code == Meow2::ErrorCode::Unsupported)
    {
        GTEST_SKIP() << "built without physics (MEOW2_PHYSICS_BACKEND=None)";
    }
    ASSERT_TRUE(started) << started.error().message;
    play.fixedUpdate(0.5F);
    EXPECT_EQ(ok(m_commands, u"play.state").value(u"behaviorTrees").toInt(), 1);
    const QJsonObject state = ok(m_commands, u"behaviorTree.state", {{u"id"_s, guard}});
    EXPECT_DOUBLE_EQ(state.value(u"seconds").toDouble(), 0.5);
    EXPECT_EQ(state.value(u"blackboard").toObject().value(u"tired"), QJsonValue{false});
    EXPECT_TRUE(state.value(u"blackboard").toObject().value(u"friend").isNull());
    const QJsonArray nodes = state.value(u"nodes").toArray();
    ASSERT_EQ(nodes.size(), 3);
    EXPECT_EQ(nodes[0].toObject().value(u"children").toArray(), (QJsonArray{1, 2}));
    EXPECT_EQ(nodes[0].toObject().value(u"status").toString(), u"running"_s);
    EXPECT_EQ(nodes[1].toObject().value(u"status").toString(), u"failure"_s);
    EXPECT_EQ(nodes[2].toObject().value(u"status").toString(), u"running"_s);
    EXPECT_EQ(nodes[2].toObject().value(u"node").toInt(), 3);
    EXPECT_FALSE(state.value(u"events").toArray().isEmpty());
    EXPECT_FALSE(m_commands.execute(u"behaviorTree.state", {{u"id"_s, plain}})) << "it has no tree";
    ok(m_commands, u"play.stop");
}

// #327 T10: behaviorTree.characters lists who runs a tree while playing, also as a sub-tree of theirs.
TEST_F(PlayModeTest, BehaviorTreeCharacters)
{
    std::filesystem::create_directories(m_project / "Assets");
    const auto treeOf = [&](const char* name, const std::string& node)
    {
        std::ofstream(m_project / "Assets" / name, std::ios::binary)
            << "format = \"meow2.behaviortree\"\nversion = 1\nroot = 1\n\n[[node]]\nid = 1\n"
            << node;
        const auto source = m_document->virtualPath(u"Assets/"_s + QString::fromUtf8(name), {".m2tree"});
        const auto id = m_assets.importSource(source.value());
        return QString::fromStdString(id.value().uuid().toString());
    };
    const QString idle = treeOf("Idle.m2tree", "kind = \"wait\"\nseconds = 100\n");
    const QString guardTree = treeOf("Guard.m2tree", "kind = \"subtree\"\ntree = \"" + idle.toStdString() + "\"\n");
    const auto addTo = [&](const QString& name, const QString& tree)
    {
        const QString id = ok(m_commands, u"entity.create", {{u"name"_s, name}}).value(u"id").toString();
        ok(m_commands, u"component.add", {{u"id"_s, id}, {u"component"_s, u"BehaviorTree"_s}});
        setField(m_commands, id, u"BehaviorTree"_s, u"tree"_s, tree);
        return id;
    };
    const QString zoe = addTo(u"Zoe"_s, idle);
    const QString abe = addTo(u"Abe"_s, guardTree);
    const auto listed = [&](const QJsonObject& parameters)
    {
        return ok(m_commands, u"behaviorTree.characters", parameters).value(u"characters").toArray();
    };
    Meow2::Physics::PhysicsLibrary physics{m_log};
    Meow2::Editor::PlayMode play{{.commands = m_commands,
                                  .history = m_history,
                                  .world = m_world,
                                  .jobs = m_jobs,
                                  .physics = &physics,
                                  .log = m_log}};
    EXPECT_TRUE(listed({}).isEmpty()) << "not playing";
    const Meow2::Result<void> started = play.start();
    if (!started && started.error().code == Meow2::ErrorCode::Unsupported)
    {
        GTEST_SKIP() << "built without physics (MEOW2_PHYSICS_BACKEND=None)";
    }
    ASSERT_TRUE(started) << started.error().message;
    play.fixedUpdate(0.1F);
    const QJsonObject abeEntry{{u"id"_s, abe}, {u"name"_s, u"Abe"_s}};
    const QJsonObject zoeEntry{{u"id"_s, zoe}, {u"name"_s, u"Zoe"_s}};
    EXPECT_EQ(listed({}), (QJsonArray{abeEntry, zoeEntry}));
    EXPECT_EQ(listed({{u"behaviorTree"_s, idle}}), (QJsonArray{abeEntry, zoeEntry}));
    EXPECT_EQ(listed({{u"behaviorTree"_s, guardTree}}), (QJsonArray{abeEntry}));
    EXPECT_FALSE(m_commands.execute(u"behaviorTree.characters", {{u"behaviorTree"_s, u"nonsense"_s}}));
    ok(m_commands, u"play.stop");
}
