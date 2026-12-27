/// @file
/// @brief Prefabs in the editor: making, placing, applying, reverting, unpacking, and the prefab editor.

#include "EditorTestRig.h"
#include "Panels/HierarchyDock.h"
#include "Panels/InspectorDock.h"

#include <Meow2/Scene/PrefabLink.h>

#include <gtest/gtest.h>

#include <QAction>
#include <QFile>
#include <QJsonArray>
#include <QJsonObject>
#include <QLabel>
#include <QPushButton>
#include <QTreeWidget>

namespace
{
using namespace Qt::StringLiterals;

constexpr auto c_crate = "Assets/Prefabs/Crate.m2prefab"_L1;

/// @brief A crate (a parent with a "Lid" child that has a light), made into a prefab.
class PrefabCommandsTest : public Meow2::Tests::EditorTest
{
protected:
    /// @brief Runs a command that must work.
    QJsonObject run(const QString& command, const QJsonObject& parameters = {})
    {
        const Meow2::Result<QJsonValue> ran = m_commands.execute(command, parameters);
        EXPECT_TRUE(ran) << command.toStdString() << ": " << (ran ? std::string{} : ran.error().message);
        return ran ? ran->toObject() : QJsonObject{};
    }

    QString create(const QString& name, const QString& parent = {})
    {
        return run(u"entity.create"_s, {{u"name"_s, name}, {u"parent"_s, parent}}).value(u"id").toString();
    }

    void setLight(const QString& id, double intensity)
    {
        run(u"component.setField"_s,
            {{u"id"_s, id}, {u"component"_s, u"Light"_s}, {u"field"_s, u"intensity"_s}, {u"value"_s, intensity}});
    }

    /// @brief A field of an entity.
    QJsonValue field(const QString& id, const QString& component, const QString& name)
    {
        for (const QJsonValue& entry : run(u"entity.get"_s, {{u"id"_s, id}}).value(u"components").toArray())
        {
            if (entry.toObject().value(u"name").toString() == component)
            {
                return entry.toObject().value(u"fields").toObject().value(name);
            }
        }
        return QJsonValue{QJsonValue::Undefined};
    }

    /// @brief The child of that name under an entity, from the hierarchy; empty if there's none.
    QString child(const QString& parent, const QString& name)
    {
        const std::function<QString(const QJsonArray&, bool)> look = [&](const QJsonArray& entities, bool under)
        {
            for (const QJsonValue& entry : entities)
            {
                const QJsonObject entity = entry.toObject();
                if (under && entity.value(u"name").toString() == name)
                {
                    return entity.value(u"id").toString();
                }
                const bool here = entity.value(u"id").toString() == parent;
                if (const QString found = look(entity.value(u"children").toArray(), here); !found.isEmpty())
                {
                    return found;
                }
            }
            return QString{};
        };
        return look(run(u"scene.hierarchy"_s).value(u"entities").toArray(), false);
    }

    /// @brief Makes the crate and its prefab.
    /// @return The first copy's root.
    QString makeCrate()
    {
        const QString crate = create(u"Crate"_s);
        const QString lid = create(u"Lid"_s, crate);
        run(u"component.add"_s, {{u"id"_s, lid}, {u"component"_s, u"Light"_s}});
        setLight(lid, 10.0);
        run(u"prefab.create"_s, {{u"id"_s, crate}, {u"path"_s, c_crate}});
        return crate;
    }

    QString place()
    {
        return run(u"prefab.place"_s, {{u"prefab"_s, c_crate}}).value(u"id").toString();
    }

    QJsonObject info(const QString& id)
    {
        return run(u"prefab.info"_s, {{u"id"_s, id}});
    }
};

TEST_F(PrefabCommandsTest, CreateMakesTheFirstCopy)
{
    const QString crate = makeCrate();
    EXPECT_TRUE(std::filesystem::exists(m_project / "Assets" / "Prefabs" / "Crate.m2prefab"));
    EXPECT_TRUE(std::filesystem::exists(m_project / "Assets" / "Prefabs" / "Crate.m2prefab.meta"));
    const QJsonObject about = info(crate);
    EXPECT_EQ(about.value(u"path").toString(), c_crate);
    EXPECT_EQ(about.value(u"root").toString(), crate) << "the entity keeps its ID";
    EXPECT_TRUE(about.value(u"entities").toArray().isEmpty()) << "nothing differs yet";
    const QString lid = child(crate, u"Lid"_s);
    EXPECT_EQ(info(lid).value(u"root").toString(), crate);

    EXPECT_FALSE(m_commands.execute(u"prefab.create", {{u"id"_s, crate}, {u"path"_s, c_crate}})) << "the file exists";
    EXPECT_FALSE(m_commands.execute(u"prefab.create", {{u"id"_s, lid}, {u"path"_s, u"Assets/Lid.m2prefab"_s}}))
        << "part of another prefab's copy";
    EXPECT_FALSE(m_commands.execute(u"prefab.create", {{u"id"_s, crate}, {u"path"_s, u"../Out.m2prefab"_s}}));

    m_history.undo();
    EXPECT_TRUE(info(crate).value(u"prefab").toString().isEmpty()) << "ordinary again";
    EXPECT_FALSE(child(crate, u"Lid"_s).isEmpty());
    EXPECT_TRUE(std::filesystem::exists(m_project / "Assets" / "Prefabs" / "Crate.m2prefab")) << "the file stays";
    m_history.redo();
    EXPECT_EQ(info(crate).value(u"path").toString(), c_crate);
}

TEST_F(PrefabCommandsTest, CreateAgainAfterTheFileWasDeleted)
{
    run(u"entity.delete"_s, {{u"id"_s, makeCrate()}});
    std::filesystem::remove(m_project / "Assets" / "Prefabs" / "Crate.m2prefab");
    std::filesystem::remove(m_project / "Assets" / "Prefabs" / "Crate.m2prefab.meta");

    // Another crate under the same name: its copies follow the new file, not the one the editor had read.
    const QString prefab = info(makeCrate()).value(u"prefab").toString();
    QFile meta{QString::fromStdString((m_project / "Assets" / "Prefabs" / "Crate.m2prefab.meta").generic_string())};
    ASSERT_TRUE(meta.open(QIODevice::ReadOnly));
    EXPECT_TRUE(meta.readAll().contains(prefab.toUtf8())) << "saved scenes find it in the next session too";
    const QString copy = place();
    setLight(child(copy, u"Lid"_s), 42.0);
    const Meow2::Result<std::string> scene = m_world.snapshot();
    ASSERT_TRUE(scene);
    m_world.prefabs().clear();
    ASSERT_TRUE(m_world.restore(*scene));
    EXPECT_EQ(field(child(copy, u"Lid"_s), u"Light"_s, u"intensity"_s).toDouble(), 42.0) << "its change is kept";
}

TEST_F(PrefabCommandsTest, PlaceAddsACopy)
{
    makeCrate();
    const QString parent = create(u"Shelf"_s);
    const QString copy = run(u"prefab.place"_s, {{u"prefab"_s, c_crate},
                                                 {u"parent"_s, parent},
                                                 {u"position"_s, QJsonArray{1.0, 2.0, 3.0}},
                                                 {u"name"_s, u"Second"_s}})
                             .value(u"id")
                             .toString();
    EXPECT_EQ(child(parent, u"Second"_s), copy);
    EXPECT_EQ(field(copy, u"LocalTransform"_s, u"position"_s).toArray(), (QJsonArray{1.0, 2.0, 3.0}));
    EXPECT_EQ(field(child(copy, u"Lid"_s), u"Light"_s, u"intensity"_s).toDouble(), 10.0);
    m_history.undo();
    EXPECT_TRUE(child(parent, u"Second"_s).isEmpty());
    m_history.redo();
    EXPECT_EQ(child(parent, u"Second"_s), copy) << "the same IDs again";
    EXPECT_FALSE(m_commands.execute(u"prefab.place", {{u"prefab"_s, u"Assets/None.m2prefab"_s}}));
    EXPECT_FALSE(m_commands.execute(u"prefab.place", {{u"prefab"_s, c_crate}, {u"position"_s, QJsonArray{1.0}}}));
}

TEST_F(PrefabCommandsTest, ApplyChangesTheOtherCopies)
{
    const QString first = makeCrate();
    const QString second = place();
    const QString third = place();
    setLight(child(third, u"Lid"_s), 99.0); // its own value, which must survive
    setLight(child(first, u"Lid"_s), 25.0);
    const QString handle = create(u"Handle"_s, first);
    run(u"prefab.apply"_s, {{u"id"_s, first}});
    EXPECT_EQ(field(child(second, u"Lid"_s), u"Light"_s, u"intensity"_s).toDouble(), 25.0);
    EXPECT_EQ(field(child(third, u"Lid"_s), u"Light"_s, u"intensity"_s).toDouble(), 99.0);
    EXPECT_FALSE(child(second, u"Handle"_s).isEmpty()) << "an added entity reaches the others";
    EXPECT_FALSE(child(first, u"Handle"_s).isEmpty());
    EXPECT_TRUE(info(first).value(u"entities").toArray().isEmpty()) << "nothing differs after applying";
    EXPECT_TRUE(info(first).value(u"added").toArray().isEmpty());

    m_history.undo();
    EXPECT_EQ(field(child(second, u"Lid"_s), u"Light"_s, u"intensity"_s).toDouble(), 10.0);
    EXPECT_TRUE(child(second, u"Handle"_s).isEmpty());
    EXPECT_EQ(child(first, u"Handle"_s), handle) << "the entity is as it was before";
    EXPECT_EQ(field(child(place(), u"Lid"_s), u"Light"_s, u"intensity"_s).toDouble(), 10.0) << "the file too";
    m_history.undo(); // the placed one
    m_history.redo();
    m_history.undo();
    m_history.undo(); // the handle: older steps still find their entities
    EXPECT_TRUE(child(first, u"Handle"_s).isEmpty());
}

TEST_F(PrefabCommandsTest, RevertTakesChangesBack)
{
    makeCrate();
    const QString copy = place();
    const QString lid = child(copy, u"Lid"_s);
    setLight(lid, 50.0);
    run(u"component.setField"_s,
        {{u"id"_s, lid}, {u"component"_s, u"Light"_s}, {u"field"_s, u"range"_s}, {u"value"_s, 33.0}});
    const QJsonArray differences = info(lid).value(u"differences").toArray();
    ASSERT_EQ(differences.size(), 2);
    EXPECT_EQ(differences.at(0).toObject().value(u"component").toString(), u"Light"_s);

    run(u"prefab.revert"_s, {{u"id"_s, lid}, {u"component"_s, u"Light"_s}, {u"field"_s, u"intensity"_s}});
    EXPECT_EQ(field(lid, u"Light"_s, u"intensity"_s).toDouble(), 10.0);
    EXPECT_EQ(field(lid, u"Light"_s, u"range"_s).toDouble(), 33.0) << "only the field asked for";
    m_history.undo();
    EXPECT_EQ(field(lid, u"Light"_s, u"intensity"_s).toDouble(), 50.0);

    // The whole copy: a removed entity returns, an added one goes, a moved one comes home; undo brings all back.
    const QString extra = create(u"Extra"_s, copy);
    const QString elsewhere = create(u"Elsewhere"_s);
    run(u"entity.setParent"_s, {{u"id"_s, lid}, {u"parent"_s, elsewhere}});
    run(u"prefab.revert"_s, {{u"id"_s, copy}});
    EXPECT_EQ(child(copy, u"Lid"_s), lid);
    EXPECT_EQ(field(lid, u"Light"_s, u"intensity"_s).toDouble(), 10.0);
    EXPECT_TRUE(child(copy, u"Extra"_s).isEmpty());
    m_history.undo();
    EXPECT_EQ(child(elsewhere, u"Lid"_s), lid);
    EXPECT_EQ(child(copy, u"Extra"_s), extra);
    EXPECT_EQ(field(lid, u"Light"_s, u"intensity"_s).toDouble(), 50.0);

    run(u"entity.delete"_s, {{u"id"_s, lid}});
    EXPECT_EQ(info(copy).value(u"removed").toArray(), QJsonArray{u"Lid"_s});
    run(u"prefab.revert"_s, {{u"id"_s, copy}});
    EXPECT_EQ(child(copy, u"Lid"_s), lid);
    EXPECT_FALSE(m_commands.execute(u"prefab.revert", {{u"id"_s, elsewhere}})) << "not a copy";
}

TEST_F(PrefabCommandsTest, UnpackMakesOrdinaryEntities)
{
    const QString first = makeCrate();
    const QString copy = place();
    run(u"prefab.unpack"_s, {{u"id"_s, child(copy, u"Lid"_s)}});
    EXPECT_TRUE(info(copy).value(u"prefab").toString().isEmpty());
    setLight(child(first, u"Lid"_s), 77.0);
    run(u"prefab.apply"_s, {{u"id"_s, first}});
    EXPECT_EQ(field(child(copy, u"Lid"_s), u"Light"_s, u"intensity"_s).toDouble(), 10.0) << "it doesn't follow";
    m_history.undo();
    m_history.undo();
    m_history.undo();
    EXPECT_EQ(info(copy).value(u"path").toString(), c_crate);
}

TEST_F(PrefabCommandsTest, PrefabEditor)
{
    const QString first = makeCrate();
    run(u"scene.saveAs"_s, {{u"path"_s, u"Scenes/Main.m2scene"_s}});
    run(u"prefab.open"_s, {{u"path"_s, c_crate}});
    EXPECT_TRUE(m_document->editingPrefab());
    EXPECT_TRUE(run(u"scene.info"_s).value(u"prefab").toBool());
    EXPECT_FALSE(m_document->hasUnsavedChanges());
    EXPECT_TRUE(m_world.environment().has_value()) << "it's lit";
    const QJsonArray roots = run(u"scene.hierarchy"_s).value(u"entities").toArray();
    ASSERT_EQ(roots.size(), 1);
    const QString root = roots.at(0).toObject().value(u"id").toString();
    setLight(child(root, u"Lid"_s), 42.0);

    // It can't hold itself, or a second root.
    EXPECT_FALSE(m_commands.execute(u"prefab.place", {{u"prefab"_s, c_crate}}));
    const QString stray = create(u"Stray"_s);
    EXPECT_FALSE(m_commands.execute(u"scene.save")) << "everything must be under one root";
    run(u"entity.delete"_s, {{u"id"_s, stray}});
    EXPECT_FALSE(m_commands.execute(u"prefab.close")) << "unsaved changes";
    EXPECT_FALSE(m_commands.execute(u"scene.saveAs", {{u"path"_s, u"Scenes/Other.m2scene"_s}}));
    run(u"scene.save"_s);
    EXPECT_FALSE(m_document->hasUnsavedChanges());

    run(u"prefab.close"_s);
    EXPECT_FALSE(m_document->editingPrefab());
    EXPECT_EQ(m_document->scenePath(), u"Scenes/Main.m2scene"_s);
    EXPECT_EQ(field(child(first, u"Lid"_s), u"Light"_s, u"intensity"_s).toDouble(), 42.0) << "the scene's copy follows";
    EXPECT_FALSE(m_commands.execute(u"prefab.close")) << "none is open";
}

TEST_F(PrefabCommandsTest, PrefabsInPrefabs)
{
    makeCrate();
    const QString stack = create(u"Stack"_s);
    run(u"prefab.place"_s, {{u"prefab"_s, c_crate}, {u"parent"_s, stack}, {u"name"_s, u"Inner"_s}});
    run(u"prefab.create"_s, {{u"id"_s, stack}, {u"path"_s, u"Assets/Prefabs/Stack.m2prefab"_s}});
    run(u"scene.saveAs"_s, {{u"path"_s, u"Scenes/Main.m2scene"_s}});

    // From one prefab into the one inside it, and back the same way.
    run(u"prefab.open"_s, {{u"path"_s, u"Assets/Prefabs/Stack.m2prefab"_s}});
    const QString inner = child(
        run(u"scene.hierarchy"_s).value(u"entities").toArray().at(0).toObject().value(u"id").toString(), u"Inner"_s);
    EXPECT_EQ(info(inner).value(u"path").toString(), c_crate) << "a copy inside a prefab stays one";
    run(u"prefab.open"_s, {{u"path"_s, c_crate}});
    EXPECT_FALSE(m_commands.execute(u"prefab.place", {{u"prefab"_s, u"Assets/Prefabs/Stack.m2prefab"_s}}))
        << "the stack contains the crate";
    const QString root =
        run(u"scene.hierarchy"_s).value(u"entities").toArray().at(0).toObject().value(u"id").toString();
    setLight(child(root, u"Lid"_s), 5.0);
    run(u"scene.save"_s);
    run(u"prefab.close"_s);
    EXPECT_EQ(m_document->scenePath(), u"Assets/Prefabs/Stack.m2prefab"_s);
    EXPECT_EQ(field(child(inner, u"Lid"_s), u"Light"_s, u"intensity"_s).toDouble(), 5.0);
    run(u"prefab.close"_s);
    EXPECT_EQ(m_document->scenePath(), u"Scenes/Main.m2scene"_s);
    EXPECT_EQ(field(child(child(stack, u"Inner"_s), u"Lid"_s), u"Light"_s, u"intensity"_s).toDouble(), 5.0);
}

TEST_F(PrefabCommandsTest, DocksShowCopies)
{
    const QString copy = makeCrate();
    const QString lid = child(copy, u"Lid"_s);
    Meow2::Editor::HierarchyDock hierarchy{m_commands, m_sceneEditor, m_world, m_log};
    hierarchy.refresh();
    const QList<QTreeWidgetItem*> items = hierarchy.tree().findItems(u"Lid"_s, Qt::MatchExactly | Qt::MatchRecursive);
    ASSERT_EQ(items.size(), 1);
    EXPECT_FALSE(items.front()->toolTip(0).isEmpty()) << "marked as part of a copy";

    Meow2::Editor::InspectorDock inspector{m_commands, m_sceneEditor, m_world, m_log};
    run(u"selection.set"_s, {{u"ids"_s, QJsonArray{lid}}});
    inspector.refresh();
    auto* apply = inspector.findChild<QPushButton*>(u"Prefab.Apply"_s);
    ASSERT_NE(apply, nullptr);
    const auto label = [&]() -> QLabel*
    {
        for (QLabel* candidate : inspector.findChildren<QLabel*>())
        {
            if (candidate->text() == u"intensity"_s)
            {
                return candidate;
            }
        }
        return nullptr;
    };
    ASSERT_NE(label(), nullptr);
    EXPECT_FALSE(label()->styleSheet().contains(u"700"_s));
    setLight(lid, 64.0);
    inspector.refresh();
    ASSERT_NE(label(), nullptr);
    EXPECT_TRUE(label()->styleSheet().contains(u"700"_s)) << "a changed value's name is bold";
    ASSERT_FALSE(label()->actions().isEmpty());
    label()->actions().front()->trigger();
    EXPECT_EQ(field(lid, u"Light"_s, u"intensity"_s).toDouble(), 10.0);
    inspector.refresh();
    EXPECT_FALSE(label()->styleSheet().contains(u"700"_s));
}
} // namespace
