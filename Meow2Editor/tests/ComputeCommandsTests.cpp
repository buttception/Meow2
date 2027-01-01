/// @file
/// @brief Tests for a project's compute shaders in the editor: creating, describing and compiling them, what the
///        Inspector shows of them, and packing a project that has one.

#include "Editing/AssetCommands.h"
#include "EditorTestRig.h"
#include "Panels/InspectorDock.h"
#include "Project/ProjectShaders.h"

#include <Meow2/Assets/Shader/ComputeProgram.h>
#include <Meow2/Assets/Shader/ShaderAsset.h>
#include <Meow2/Effects/ComputeScene.h>

#include <filesystem>
#include <fstream>
#include <memory>
#include <QJsonArray>
#include <QJsonObject>
#include <QLineEdit>
#include <QToolButton>
#include <string>

namespace
{
using namespace Qt::StringLiterals;

/// @brief The editor rig with a shader compiler for the open project.
class ComputeCommandsTest : public Meow2::Tests::EditorTest
{
protected:
    void SetUp() override
    {
        if (!m_shaders.unavailable().empty())
        {
            GTEST_SKIP() << m_shaders.unavailable();
        }
        m_shaders.openProject(m_project, m_document->mount());
    }

    QJsonObject ok(const QString& command, const QJsonObject& parameters = {})
    {
        const Meow2::Result<QJsonValue> result = m_commands.execute(command, parameters);
        EXPECT_TRUE(result) << command.toStdString() << ": " << result.error().message;
        return result ? result->toObject() : QJsonObject{};
    }

    /// @brief Writes a file of the project.
    void write(const std::string& path, const std::string& text) const
    {
        std::ofstream{m_project / path, std::ios::binary | std::ios::trunc} << text;
    }

    Meow2::Editor::ProjectShaders m_shaders{
        {.files = m_files, .assets = m_assets, .jobs = m_jobs, .events = m_events, .log = m_log}};
    Meow2::Editor::AssetCommands m_assetCommands{{.commands = m_commands,
                                                  .document = *m_document,
                                                  .assets = m_assets,
                                                  .world = m_world,
                                                  .jobs = m_jobs,
                                                  .log = m_log,
                                                  .dotnet = nullptr,
                                                  .audio = nullptr,
                                                  .sounds = nullptr,
                                                  .shaders = &m_shaders}};
    const QJsonObject m_program{{u"program"_s, u"Assets/Ring.m2compute"_s}}; ///< The parameters naming it.
};
} // namespace

// #366 T14: a new compute shader compiles as it is, says what it has, and isn't written over another one.
TEST_F(ComputeCommandsTest, CreatesOneThatCompiles)
{
    const QJsonObject made = ok(u"compute.create"_s, {{u"path"_s, u"Assets/Ring.m2compute"_s}});
    EXPECT_EQ(made.value(u"shader"), u"Assets/Ring.hlsl"_s);
    EXPECT_TRUE(std::filesystem::exists(m_project / "Assets/Ring.hlsl"));
    EXPECT_FALSE(m_commands.execute(u"compute.create"_s, {{u"path"_s, u"Assets/Ring.m2compute"_s}}));
    EXPECT_FALSE(m_commands.execute(u"compute.create"_s, {{u"path"_s, u"Assets/Ring.hlsl"_s}})) << "wrong extension";

    EXPECT_FALSE(ok(u"compute.info"_s, m_program).value(u"compiled").toBool()) << "nothing was polled yet";
    const QJsonObject compiled = ok(u"compute.compile"_s, m_program);
    EXPECT_TRUE(compiled.value(u"compiled").toBool()) << compiled.value(u"error").toString().toStdString();
    const Meow2::Result<Meow2::Uuid> id = Meow2::Uuid::parse(made.value(u"id").toString().toStdString());
    ASSERT_TRUE(id);
    EXPECT_TRUE(m_files.exists(Meow2::Assets::projectShaderPath(Meow2::AssetId{*id})));
    EXPECT_TRUE(std::filesystem::exists(m_project / ".meow2/.gitignore"));

    const QJsonObject info = ok(u"compute.info"_s, m_program);
    EXPECT_TRUE(info.value(u"compiled").toBool());
    EXPECT_EQ(info.value(u"draw"), u"items"_s);
    ASSERT_EQ(info.value(u"values").toArray().size(), 2);
    EXPECT_EQ(info.value(u"values").toArray()[0].toObject().value(u"name"), u"radius"_s);
    EXPECT_EQ(info.value(u"values").toArray()[0].toObject().value(u"default"), u"10"_s);
    EXPECT_EQ(info.value(u"buffers").toArray()[0].toObject().value(u"count").toInt(), 256);
    EXPECT_EQ(info.value(u"steps").toArray(), QJsonArray{u"csMove"_s});
    EXPECT_EQ(ok(u"asset.list"_s).value(u"computeShaders").toArray(), QJsonArray{u"Assets/Ring.m2compute"_s});
}

// #366 T14: an edit that doesn't compile says where, and the last working version stays; fixing it clears the error.
TEST_F(ComputeCommandsTest, ErrorsAreReportedUntilFixed)
{
    ok(u"compute.create"_s, {{u"path"_s, u"Assets/Ring.m2compute"_s}});
    ASSERT_TRUE(ok(u"compute.compile"_s, m_program).value(u"compiled").toBool());

    write("Assets/Ring.hlsl",
          "[numthreads(64, 1, 1)]\nvoid csMove(uint3 thread : SV_DispatchThreadID)\n{\n    oops;\n}\n");
    const QJsonObject broken = ok(u"compute.compile"_s, m_program);
    EXPECT_FALSE(broken.value(u"compiled").toBool());
    EXPECT_TRUE(broken.value(u"error").toString().contains(u"Ring.hlsl:4:"_s))
        << broken.value(u"error").toString().toStdString();
    EXPECT_EQ(ok(u"compute.info"_s, m_program).value(u"error"), broken.value(u"error"));

    write("Assets/Ring.hlsl", "[numthreads(64, 1, 1)]\nvoid csMove(uint3 thread : SV_DispatchThreadID)\n{\n}\n");
    EXPECT_TRUE(ok(u"compute.compile"_s, m_program).value(u"compiled").toBool());
    EXPECT_FALSE(ok(u"compute.info"_s, m_program).contains(u"error"));

    write("Assets/Ring.m2compute", "version = 1\nshader = \"Ring.hlsl\"\n[[value]]\nname = \"x\"\ntype = \"colour\"\n");
    const QJsonObject badFile = ok(u"compute.info"_s, m_program);
    EXPECT_FALSE(badFile.value(u"compiled").toBool());
    EXPECT_TRUE(badFile.value(u"error").toString().contains(u"Ring.m2compute:5: error: type must be"_s))
        << badFile.value(u"error").toString().toStdString();
}

// #366 T14: another project's shaders don't stay behind when a project is opened.
TEST_F(ComputeCommandsTest, FollowsTheProject)
{
    const QJsonObject made = ok(u"compute.create"_s, {{u"path"_s, u"Assets/Ring.m2compute"_s}});
    ASSERT_TRUE(ok(u"compute.compile"_s, m_program).value(u"compiled").toBool());
    const Meow2::AssetId id{*Meow2::Uuid::parse(made.value(u"id").toString().toStdString())};
    const std::filesystem::path other = m_project.parent_path() / "other";
    std::filesystem::create_directories(other);
    m_shaders.openProject(other, "another");
    EXPECT_FALSE(m_shaders.state(id).done);
    EXPECT_FALSE(m_files.exists(Meow2::Assets::projectShaderPath(id)));
    EXPECT_TRUE(std::filesystem::exists(other / ".meow2"));
    m_shaders.openProject(m_project, m_document->mount());
    EXPECT_TRUE(ok(u"compute.compile"_s, m_program).value(u"compiled").toBool());
}

// #366 T14: the Inspector lists the program's values; an edit becomes an entry, and the reset button removes it.
TEST_F(ComputeCommandsTest, InspectorShowsValues)
{
    const QString program = ok(u"compute.create"_s, {{u"path"_s, u"Assets/Ring.m2compute"_s}}).value(u"id").toString();
    const QString id = ok(u"entity.create"_s, {{u"name"_s, u"Swarm"_s}}).value(u"id").toString();
    ok(u"component.add"_s, {{u"id"_s, id}, {u"component"_s, u"ComputeEffect"_s}});
    ok(u"component.setField"_s,
       {{u"id"_s, id}, {u"component"_s, u"ComputeEffect"_s}, {u"field"_s, u"program"_s}, {u"value"_s, program}});
    ok(u"selection.set"_s, {{u"ids"_s, QJsonArray{id}}});
    Meow2::Editor::EditorMainWindow window{windowDeps()};
    window.tick();
    const auto values = [this, &id]
    {
        const entt::entity entity = *m_world.scene().find(Meow2::EntityId{*Meow2::Uuid::parse(id.toStdString())});
        return m_world.scene().registry().get<Meow2::Effects::ComputeEffect>(entity).values;
    };

    auto* speed = window.inspectorDock().findChild<QLineEdit*>(u"ComputeEffect.values.speed"_s);
    ASSERT_NE(speed, nullptr);
    EXPECT_EQ(speed->text(), u"0.5"_s);
    speed->setText(u"2"_s);
    emit speed->editingFinished();
    EXPECT_EQ(values(), std::vector<std::string>{"speed=2"});

    window.tick();
    auto* reset = window.inspectorDock().findChild<QToolButton*>(u"ComputeEffect.values.speed.Reset"_s);
    ASSERT_NE(reset, nullptr);
    reset->click();
    EXPECT_TRUE(values().empty());
}
