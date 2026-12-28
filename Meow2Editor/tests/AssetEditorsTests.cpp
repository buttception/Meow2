/// @file
/// @brief Tests for the material and texture commands and windows (#246, T8–T11): offscreen, no GPU.

#include "Assets/SkinnedBar.h"
#include "Editing/AssetCommands.h"
#include "Editing/TextureChannels.h"
#include "EditorTestRig.h"
#include "Panels/AnimationDock.h"
#include "Panels/AnimationTimeline.h"
#include "Panels/AssetsDock.h"
#include "Panels/AudioDock.h"
#include "Panels/BehaviorTreeDock.h"
#include "Panels/InspectorDock.h"
#include "Panels/MaterialEditorDock.h"
#include "Panels/SoundGroupEditorDock.h"
#include "Panels/TextureViewerDock.h"

#include <Meow2/Scripting/DotNetLibrary.h>
#include <Meow2/Scripting/ScriptScene.h>

#include <filesystem>
#include <fstream>
#include <iterator>
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QFileInfo>
#include <QImage>
#include <QJsonArray>
#include <QJsonObject>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMouseEvent>
#include <QPushButton>
#include <QTableWidget>
#include <QToolButton>
#include <string>
#include <string_view>

namespace
{
using namespace Qt::StringLiterals;
using Meow2::Assets::MaterialParam;

/// @brief The editor rig with the asset commands and an 8 × 4 PNG texture in the project's Assets folder.
class AssetEditorTest : public Meow2::Tests::EditorTest
{
protected:
    AssetEditorTest()
    {
        std::filesystem::create_directories(m_project / "Assets");
        QImage image(8, 4, QImage::Format_RGBA8888);
        for (int y = 0; y < image.height(); ++y)
        {
            for (int x = 0; x < image.width(); ++x)
            {
                image.setPixel(x, y, qRgba(255, 64, 0, 128)); // red, some green, no blue, half transparent
            }
        }
        EXPECT_TRUE(image.save(QString::fromStdWString((m_project / "Assets" / "Bricks.png").wstring()), "PNG"));
    }

    /// @brief Runs a command that must succeed.
    QJsonObject ok(QStringView name, const QJsonObject& parameters = {})
    {
        const Meow2::Result<QJsonValue> ran = m_commands.execute(name, parameters);
        EXPECT_TRUE(ran) << name.toString().toStdString() << ": " << (ran ? "" : ran.error().message);
        return ran ? ran->toObject() : QJsonObject{};
    }

    /// @brief The viewer's direct mip reader for Bricks.png, counting its calls in m_mipFetches.
    std::function<Meow2::Result<QImage>(int)> mipPicture()
    {
        return [this](int mip)
        {
            ++m_mipFetches;
            return m_assetCommands.textureMip(u"Assets/Bricks.png"_s, mip);
        };
    }

    int m_mipFetches = 0; ///< mipPicture()'s calls.
    /// The .NET runtime for C# scripts (script.describe), started at the first one.
    Meow2::Scripting::DotNetLibrary m_dotnet{m_log, Meow2::Scripting::DotNetLibrary::defaultFolder()};
    Meow2::Editor::AssetCommands m_assetCommands{{.commands = m_commands,
                                                  .document = *m_document,
                                                  .assets = m_assets,
                                                  .world = m_world,
                                                  .jobs = m_jobs,
                                                  .log = m_log,
                                                  .dotnet = &m_dotnet,
                                                  .audio = m_audio.get(),
                                                  .sounds = m_sounds.get()}};
};
using TextureViewer = AssetEditorTest;
using MaterialEditor = AssetEditorTest;
using AssetsDockMaterials = AssetEditorTest;
using MaterialOverrides = AssetEditorTest;
using AssetCommands = AssetEditorTest;
using FontCommands = AssetEditorTest;

/// @brief A project with a model of two animations ("Bend", 1 s, and "Grow", 2 s) in its scene.
class AnimationDockTest : public AssetEditorTest
{
protected:
    void SetUp() override
    {
        std::ofstream{m_project / "Assets" / "Bar.gltf", std::ios::binary} << Meow2::Assets::Testing::skinnedBarGltf();
        ok(u"asset.importModel", {{u"path"_s, u"Assets/Bar.gltf"_s}});
        for (const auto [entity, animator] : m_world.scene().registry().view<Meow2::Animation::Animator>().each())
        {
            m_root = entity;
        }
        ASSERT_TRUE(m_root != entt::null);
        ok(u"selection.set", {{u"ids"_s, QJsonArray{idOf(m_root)}}});
        for (const auto& [id, name] : m_world.animationNames())
        {
            (name.ends_with("Bend") ? m_bend : m_grow) = QString::fromStdString(id.uuid().toString());
        }
        m_dock.show();
        m_dock.resize(600, 200);
        m_dock.refresh(0.0F);
        m_world.update(nullptr);
    }

    /// @brief An entity's ID, as commands take it.
    QString idOf(entt::entity entity)
    {
        return QString::fromStdString(
            m_world.scene().registry().get<Meow2::Scene::IdComponent>(entity).id.uuid().toString());
    }

    /// @brief A widget of the dock.
    template <typename Widget>
    Widget& child(const QString& name)
    {
        return *m_dock.findChild<Widget*>(name);
    }

    /// @brief The "Top" joint's world rotation, which Bend turns: as its matrix' first element.
    float topX()
    {
        const auto& registry = m_world.scene().registry();
        for (const auto [entity, name] : registry.view<Meow2::Scene::NameComponent>().each())
        {
            if (name.name == "Top")
            {
                return registry.get<Meow2::Scene::WorldTransform>(entity).matrix.m[0][0];
            }
        }
        return -2.0F;
    }

    /// @brief One frame of the editor.
    void frame(float seconds)
    {
        m_dock.refresh(seconds);
        m_world.update(nullptr);
    }

    entt::entity m_root = entt::null;
    QString m_bend;
    QString m_grow;
    Meow2::Editor::AnimationDock m_dock{m_commands, m_sceneEditor, m_world, m_log};
};
} // namespace

// T8: the viewer shows the texture's size, format and mips; channels change the picture; a settings change is saved
// in the .meta and the texture is cooked again.
TEST_F(TextureViewer, ChannelsMipsAndSettings)
{
    const QJsonObject info = ok(u"texture.info", {{u"texture"_s, u"Assets/Bricks.png"_s}});
    EXPECT_EQ(info.value(u"width").toInt(), 8);
    EXPECT_EQ(info.value(u"mips").toArray().size(), 4) << "8×4, 4×2, 2×1, 1×1";
    EXPECT_EQ(info.value(u"format").toString(), u"RGBA8 sRGB"_s);
    EXPECT_EQ(info.value(u"bytes").toInt(), (32 + 8 + 2 + 1) * 4);

    std::function<std::uint64_t()> revision = [this]
    {
        return m_assetCommands.revision();
    };
    Meow2::Editor::TextureViewerDock viewer{m_commands, u"Assets/Bricks.png"_s, revision, mipPicture(), m_log};
    EXPECT_EQ(viewer.windowTitle(), u"Bricks.png"_s);
    EXPECT_TRUE(viewer.info().text().contains(u"8 × 4"_s)) << viewer.info().text().toStdString();
    EXPECT_EQ(viewer.mips().count(), 4);
    ASSERT_EQ(viewer.picture().width(), 8);
    EXPECT_EQ(qRed(viewer.picture().pixel(0, 0)), 255);
    EXPECT_EQ(qAlpha(viewer.picture().pixel(0, 0)), 128) << "alpha shown";

    // Only the green channel: grey.
    viewer.channel(0).setChecked(false);
    viewer.channel(2).setChecked(false);
    viewer.channel(3).setChecked(false);
    const QRgb green = viewer.picture().pixel(0, 0);
    EXPECT_EQ(qRed(green), 64);
    EXPECT_EQ(qGreen(green), 64);
    EXPECT_EQ(qAlpha(green), 255);

    // A smaller mip.
    viewer.mips().setCurrentIndex(1);
    EXPECT_EQ(viewer.picture().width(), 4);

    // Zoom stays within its limits.
    viewer.setZoom(1000.0);
    EXPECT_DOUBLE_EQ(viewer.zoom(), 32.0);

    // Settings: data, without mipmaps; saved in the .meta, undoable.
    ok(u"texture.setSettings", {{u"texture"_s, u"Assets/Bricks.png"_s}, {u"kind"_s, u"data"_s}, {u"mipmaps"_s, false}});
    const QJsonObject changed = ok(u"texture.info", {{u"texture"_s, u"Assets/Bricks.png"_s}});
    EXPECT_EQ(changed.value(u"settings").toObject().value(u"kind").toString(), u"data"_s);
    EXPECT_EQ(changed.value(u"mips").toArray().size(), 1);
    EXPECT_EQ(changed.value(u"format").toString(), u"RGBA8"_s);
    viewer.refresh();
    EXPECT_EQ(viewer.kind().currentData().toString(), u"data"_s) << "the viewer shows an edit made elsewhere";
    EXPECT_EQ(viewer.mips().count(), 1);
    ok(u"edit.undo");
    EXPECT_EQ(ok(u"texture.info", {{u"texture"_s, u"Assets/Bricks.png"_s}}).value(u"mips").toArray().size(), 4);

    EXPECT_FALSE(m_commands.execute(u"texture.info", {{u"texture"_s, u"../outside.png"_s}}))
        << "inside the project only";
    EXPECT_FALSE(
        m_commands.execute(u"texture.setSettings", {{u"texture"_s, u"Assets/Bricks.png"_s}, {u"kind"_s, u"albedo"_s}}));
}

// T2 (#250): the channel buttons re-mask the kept mip and fetch nothing; a different mip, or the texture cooked again,
// fetches once. Without the direct reader, the viewer still works through texture.image.
TEST_F(TextureViewer, ChannelsDontRefetch)
{
    std::function<std::uint64_t()> revision = [this]
    {
        return m_assetCommands.revision();
    };
    Meow2::Editor::TextureViewerDock viewer{m_commands, u"Assets/Bricks.png"_s, revision, mipPicture(), m_log};
    EXPECT_EQ(m_mipFetches, 1) << "the first mip, once";
    for (int c = 0; c < 4; ++c)
    {
        viewer.channel(c).setChecked(false);
        viewer.channel(c).setChecked(true);
    }
    viewer.channel(3).setChecked(false);
    EXPECT_EQ(m_mipFetches, 1) << "channels only re-mask";
    EXPECT_EQ(qAlpha(viewer.picture().pixel(0, 0)), 255) << "alpha off: opaque";
    viewer.setZoom(4.0);
    EXPECT_EQ(m_mipFetches, 1) << "zoom neither";

    viewer.mips().setCurrentIndex(2);
    EXPECT_EQ(m_mipFetches, 2);
    EXPECT_EQ(viewer.picture().width(), 2);
    viewer.channel(1).setChecked(false);
    EXPECT_EQ(m_mipFetches, 2);

    viewer.refresh();
    EXPECT_EQ(m_mipFetches, 2) << "nothing changed: nothing fetched";
    ok(u"texture.setSettings", {{u"texture"_s, u"Assets/Bricks.png"_s}, {u"kind"_s, u"data"_s}});
    viewer.refresh();
    EXPECT_EQ(m_mipFetches, 3) << "cooked again: the mip is fetched afresh";

    // On its own (no direct reader): the same picture through the command.
    Meow2::Editor::TextureViewerDock alone{m_commands, u"Assets/Bricks.png"_s, revision, {}, m_log};
    ASSERT_EQ(alone.picture().width(), 8);
    EXPECT_EQ(qRed(alone.picture().pixel(0, 0)), 255);
    EXPECT_EQ(qAlpha(alone.picture().pixel(0, 0)), 128);
}

// T3 (#250): every channel is the picture itself; none is nothing; one is grey and opaque; some keep their colours,
// black out the others, and show alpha only when chosen.
TEST(TextureChannels, MasksChannels)
{
    QImage picture(3, 2, QImage::Format_RGBA8888);
    picture.fill(QColor(200, 100, 50, 25));
    const QImage all = Meow2::Editor::showChannels(picture, {true, true, true, true});
    EXPECT_EQ(all.constBits(), picture.constBits()) << "shared, not copied";
    EXPECT_TRUE(Meow2::Editor::showChannels(picture, {false, false, false, false}).isNull());
    EXPECT_TRUE(Meow2::Editor::showChannels(QImage{}, {true, false, false, false}).isNull());

    const QRgb blue = Meow2::Editor::showChannels(picture, {false, false, true, false}).pixel(2, 1);
    EXPECT_EQ(qRed(blue), 50);
    EXPECT_EQ(qGreen(blue), 50);
    EXPECT_EQ(qBlue(blue), 50);
    EXPECT_EQ(qAlpha(blue), 255);
    const QRgb alpha = Meow2::Editor::showChannels(picture, {false, false, false, true}).pixel(0, 0);
    EXPECT_EQ(qRed(alpha), 25) << "alpha alone as grey";
    EXPECT_EQ(qAlpha(alpha), 255);

    const QRgb redAlpha = Meow2::Editor::showChannels(picture, {true, false, false, true}).pixel(1, 0);
    EXPECT_EQ(qRed(redAlpha), 200);
    EXPECT_EQ(qGreen(redAlpha), 0);
    EXPECT_EQ(qBlue(redAlpha), 0);
    EXPECT_EQ(qAlpha(redAlpha), 25);
    const QRgb redGreen = Meow2::Editor::showChannels(picture, {true, true, false, false}).pixel(1, 1);
    EXPECT_EQ(qRed(redGreen), 200);
    EXPECT_EQ(qGreen(redGreen), 100);
    EXPECT_EQ(qBlue(redGreen), 0);
    EXPECT_EQ(qAlpha(redGreen), 255);

    // Another format is converted first.
    const QImage argb = picture.convertToFormat(QImage::Format_ARGB32);
    EXPECT_EQ(qGreen(Meow2::Editor::showChannels(argb, {false, true, false, false}).pixel(0, 0)), 100);
}

// T9: edits are saved in the file and can be undone; the preview follows; an instance shows its parent's values and
// only saves what it overrides.
TEST_F(MaterialEditor, EditsSaveAndUndo)
{
    const QString id = ok(u"material.create", {{u"path"_s, u"Assets/Rock.m2material"_s}}).value(u"id").toString();
    ASSERT_FALSE(id.isEmpty());
    EXPECT_FALSE(m_commands.execute(u"material.create", {{u"path"_s, u"Assets/Rock.m2material"_s}})) << "exists";

    std::function<std::uint64_t()> revision = [this]
    {
        return m_assetCommands.revision();
    };
    Meow2::Editor::MaterialEditorDock editor{m_commands, u"Assets/Rock.m2material"_s, revision, m_log};
    EXPECT_EQ(editor.windowTitle(), u"Rock.m2material"_s);
    EXPECT_FALSE(editor.overrideOf(MaterialParam::Roughness).isVisibleTo(&editor)) << "a material sets everything";
    const QImage before = editor.preview();
    ASSERT_FALSE(before.isNull());

    editor.setValue(MaterialParam::BaseColor, QJsonArray{0.0, 0.0, 1.0, 1.0});
    editor.setValue(MaterialParam::Roughness, 0.1);
    EXPECT_DOUBLE_EQ(static_cast<QDoubleSpinBox&>(editor.editorOf(MaterialParam::Roughness)).value(), 0.1);
    const QJsonObject values = ok(u"material.get", {{u"material"_s, id}}).value(u"values").toObject();
    EXPECT_DOUBLE_EQ(values.value(u"roughness").toDouble(), 0.1);
    const QImage blue = editor.preview();
    const QRgb centre = blue.pixel(blue.width() / 2, blue.height() / 2);
    EXPECT_GT(qBlue(centre), qRed(centre)) << "the preview is blue now";
    EXPECT_NE(blue, before);

    // Dragging a value's name: the preview follows, the file changes once at the release.
    QLabel* name = nullptr;
    for (QLabel* label : editor.findChildren<QLabel*>())
    {
        name = label->text() == u"Roughness"_s ? label : name;
    }
    ASSERT_NE(name, nullptr);
    EXPECT_EQ(name->cursor().shape(), Qt::SizeHorCursor);
    const auto roughness = [&]
    {
        return ok(u"material.get", {{u"material"_s, id}}).value(u"values").toObject().value(u"roughness").toDouble();
    };
    const auto mouse = [name](QEvent::Type type, double x)
    {
        QMouseEvent event{type,
                          QPointF(x, 5.0),
                          name->mapToGlobal(QPointF(x, 5.0)),
                          Qt::LeftButton,
                          type == QEvent::MouseButtonRelease ? Qt::NoButton : Qt::LeftButton,
                          Qt::NoModifier};
        QCoreApplication::sendEvent(name, &event);
    };
    mouse(QEvent::MouseButtonPress, 10.0);
    mouse(QEvent::MouseMove, 110.0);
    EXPECT_NE(editor.preview(), blue) << "live";
    EXPECT_NEAR(roughness(), 0.1, 1e-6) << "not saved yet";
    mouse(QEvent::MouseButtonRelease, 110.0);
    EXPECT_NEAR(roughness(), 0.6, 1e-6) << "100 pixels × 0.005";
    ASSERT_TRUE(m_commands.execute(u"edit.undo"));
    EXPECT_NEAR(roughness(), 0.1, 1e-6);
    editor.refresh();

    ok(u"edit.undo");
    editor.refresh();
    EXPECT_DOUBLE_EQ(static_cast<QDoubleSpinBox&>(editor.editorOf(MaterialParam::Roughness)).value(), 0.5)
        << "undo writes the file back";
    ok(u"edit.redo");

    // A texture by path.
    editor.setValue(MaterialParam::BaseColorTexture, u"Assets/Bricks.png"_s);
    const QJsonObject withTexture = ok(u"material.get", {{u"material"_s, id}});
    EXPECT_EQ(withTexture.value(u"texturePaths").toObject().value(u"baseColorTexture").toString(),
              u"Assets/Bricks.png"_s);
    // The preview as a picture agents can see: a white material shows a lit sphere on a dark background.
    ok(u"material.create", {{u"path"_s, u"Assets/White.m2material"_s}});
    const QJsonObject preview =
        ok(u"material.preview", {{u"material"_s, u"Assets/White.m2material"_s}, {u"size"_s, 64}});
    const QImage picture = QImage::fromData(QByteArray::fromBase64(preview.value(u"png").toString().toLatin1()), "PNG");
    ASSERT_EQ(picture.width(), 64);
    const QRgb lit = picture.pixel(24, 24); // upper left, towards the sun
    const QRgb corner = picture.pixel(0, 0);
    EXPECT_GT(qGray(lit), 150) << "a white sphere, lit";
    EXPECT_LT(qGray(corner), 80) << "the background";

    // An instance: inherits until it overrides.
    const QString instance = ok(u"material.createInstance",
                                {{u"parent"_s, u"Assets/Rock.m2material"_s}, {u"path"_s, u"Assets/Mossy.m2material"_s}})
                                 .value(u"id")
                                 .toString();
    Meow2::Editor::MaterialEditorDock instanceEditor{m_commands, u"Assets/Mossy.m2material"_s, revision, m_log};
    EXPECT_TRUE(instanceEditor.overrideOf(MaterialParam::Roughness).isVisibleTo(&instanceEditor));
    EXPECT_FALSE(instanceEditor.overrideOf(MaterialParam::Roughness).isChecked());
    EXPECT_FALSE(instanceEditor.editorOf(MaterialParam::Roughness).isEnabled()) << "inherited values are greyed";
    EXPECT_DOUBLE_EQ(static_cast<QDoubleSpinBox&>(instanceEditor.editorOf(MaterialParam::Roughness)).value(), 0.1)
        << "the parent's";
    instanceEditor.setValue(MaterialParam::Roughness, 0.8);
    const QJsonObject own = ok(u"material.get", {{u"material"_s, instance}});
    EXPECT_EQ(own.value(u"overridden").toArray(), QJsonArray{u"roughness"_s});
    ok(u"material.set", {{u"material"_s, id}, {u"param"_s, u"metallic"_s}, {u"value"_s, 1.0}});
    instanceEditor.refresh();
    EXPECT_DOUBLE_EQ(static_cast<QDoubleSpinBox&>(instanceEditor.editorOf(MaterialParam::Metallic)).value(), 1.0)
        << "a parent's edit shows in its instance";
    instanceEditor.overrideOf(MaterialParam::Roughness).setChecked(false); // inherit again
    EXPECT_TRUE(ok(u"material.get", {{u"material"_s, instance}}).value(u"overridden").toArray().isEmpty());
    EXPECT_FALSE(m_commands.execute(u"material.inherit", {{u"material"_s, id}, {u"param"_s, u"roughness"_s}}))
        << "a material without a parent has nothing to inherit";

    // Bad values.
    EXPECT_FALSE(
        m_commands.execute(u"material.set", {{u"material"_s, id}, {u"param"_s, u"roughness"_s}, {u"value"_s, 2.0}}));
    EXPECT_FALSE(
        m_commands.execute(u"material.set", {{u"material"_s, id}, {u"param"_s, u"shine"_s}, {u"value"_s, 1.0}}));
    EXPECT_FALSE(
        m_commands.execute(u"material.set", {{u"material"_s, id}, {u"param"_s, u"alpha"_s}, {u"value"_s, u"glass"_s}}));
}

// #331, T8: the window shows and edits coatings; the preview shows them; out-of-range values are refused.
TEST_F(MaterialEditor, EditsCoatings)
{
    const QString id = ok(u"material.create", {{u"path"_s, u"Assets/Paint.m2material"_s}}).value(u"id").toString();
    Meow2::Editor::MaterialEditorDock editor{m_commands, u"Assets/Paint.m2material"_s,
                                             [this] { return m_assetCommands.revision(); }, m_log};
    const auto numberOf = [&editor](MaterialParam param)
    {
        return static_cast<QDoubleSpinBox&>(editor.editorOf(param)).value();
    };
    EXPECT_DOUBLE_EQ(numberOf(MaterialParam::ClearCoat), 0.0);
    EXPECT_DOUBLE_EQ(numberOf(MaterialParam::Specular), 1.0);
    EXPECT_DOUBLE_EQ(numberOf(MaterialParam::Ior), 1.5);
    const auto preview = [&]
    {
        return ok(u"material.preview", {{u"material"_s, id}, {u"size"_s, 64}});
    };
    editor.setValue(MaterialParam::BaseColor, QJsonArray{0.05, 0.05, 0.05, 1.0});
    QJsonObject before = preview();

    const std::array<std::pair<MaterialParam, QJsonValue>, 4> edits{
        {{MaterialParam::ClearCoat, 1.0},
         {MaterialParam::SheenColor, QJsonArray{0.0, 0.0, 1.0, 1.0}},
         {MaterialParam::Specular, 0.0},
         {MaterialParam::Ior, 2.4}}};
    for (const auto& [param, value] : edits)
    {
        const QString name = QString::fromUtf8(Meow2::Assets::materialParams()[static_cast<std::size_t>(param)].name);
        if (param == MaterialParam::Ior)
        {
            editor.setValue(MaterialParam::Specular, 1.0); // or there'd be nothing for it to change
            before = preview();
        }
        editor.setValue(param, value);
        EXPECT_EQ(ok(u"material.get", {{u"material"_s, id}}).value(u"values").toObject().value(name).isUndefined(),
                  false);
        EXPECT_NE(preview(), before) << name.toStdString() << " shows in the preview";
        before = preview();
    }
    EXPECT_DOUBLE_EQ(numberOf(MaterialParam::ClearCoat), 1.0);
    EXPECT_NEAR(numberOf(MaterialParam::Ior), 2.4, 1e-6);
    ok(u"edit.undo");
    editor.refresh();
    EXPECT_DOUBLE_EQ(numberOf(MaterialParam::Ior), 1.5);

    EXPECT_FALSE(m_commands.execute(u"material.set", {{u"material"_s, id}, {u"param"_s, u"ior"_s}, {u"value"_s, 0.5}}));
    EXPECT_FALSE(
        m_commands.execute(u"material.set", {{u"material"_s, id}, {u"param"_s, u"clearCoat"_s}, {u"value"_s, 1.5}}));
}

// #335, T9: likewise glass and liquids.
TEST_F(MaterialEditor, EditsGlass)
{
    const QString id = ok(u"material.create", {{u"path"_s, u"Assets/Glass.m2material"_s}}).value(u"id").toString();
    Meow2::Editor::MaterialEditorDock editor{m_commands, u"Assets/Glass.m2material"_s,
                                             [this] { return m_assetCommands.revision(); }, m_log};
    const auto numberOf = [&editor](MaterialParam param)
    {
        return static_cast<QDoubleSpinBox&>(editor.editorOf(param)).value();
    };
    EXPECT_DOUBLE_EQ(numberOf(MaterialParam::Transmission), 0.0);
    editor.setValue(MaterialParam::Metallic, 0.0);
    editor.setValue(MaterialParam::Roughness, 0.0);
    const auto preview = [&]
    {
        return ok(u"material.preview", {{u"material"_s, id}, {u"size"_s, 64}});
    };
    QJsonObject before = preview();
    const std::array<std::pair<MaterialParam, QJsonValue>, 5> edits{
        {{MaterialParam::Transmission, 1.0},
         {MaterialParam::Thickness, 20.0},
         {MaterialParam::AttenuationColor, QJsonArray{0.1, 0.9, 0.3, 1.0}},
         {MaterialParam::AttenuationDistance, 10.0},
         {MaterialParam::Roughness, 1.0}}};
    for (const auto& [param, value] : edits)
    {
        const QString name = QString::fromUtf8(Meow2::Assets::materialParams()[static_cast<std::size_t>(param)].name);
        editor.setValue(param, value);
        EXPECT_FALSE(ok(u"material.get", {{u"material"_s, id}}).value(u"values").toObject().value(name).isUndefined());
        if (param != MaterialParam::AttenuationColor) // which needs a distance to do anything
        {
            EXPECT_NE(preview(), before) << name.toStdString() << " shows in the preview";
        }
        before = preview();
    }
    EXPECT_DOUBLE_EQ(numberOf(MaterialParam::Thickness), 20.0);
    EXPECT_DOUBLE_EQ(numberOf(MaterialParam::AttenuationDistance), 10.0);
    ok(u"edit.undo");
    ok(u"edit.undo");
    editor.refresh();
    EXPECT_DOUBLE_EQ(numberOf(MaterialParam::AttenuationDistance), 0.0);

    EXPECT_FALSE(
        m_commands.execute(u"material.set", {{u"material"_s, id}, {u"param"_s, u"transmission"_s}, {u"value"_s, 1.5}}));
    EXPECT_FALSE(
        m_commands.execute(u"material.set", {{u"material"_s, id}, {u"param"_s, u"thickness"_s}, {u"value"_s, -1.0}}));
}

// #356, T7: likewise the glowing outline and grid.
TEST_F(MaterialEditor, EditsGlow)
{
    const QString id = ok(u"material.create", {{u"path"_s, u"Assets/Shield.m2material"_s}}).value(u"id").toString();
    Meow2::Editor::MaterialEditorDock editor{m_commands, u"Assets/Shield.m2material"_s,
                                             [this] { return m_assetCommands.revision(); }, m_log};
    const auto preview = [&]
    {
        return ok(u"material.preview", {{u"material"_s, id}, {u"size"_s, 64}});
    };
    QJsonObject before = preview();
    const std::array<std::pair<MaterialParam, QJsonValue>, 5> edits{
        {{MaterialParam::EdgeColor, QJsonArray{0.0, 2.0, 4.0, 1.0}},
         {MaterialParam::EdgeWidth, 0.8},
         {MaterialParam::GridColor, QJsonArray{4.0, 0.0, 1.0, 1.0}},
         {MaterialParam::GridSize, 0.2},
         {MaterialParam::GridWidth, 0.1}}};
    for (const auto& [param, value] : edits)
    {
        const QString name = QString::fromUtf8(Meow2::Assets::materialParams()[static_cast<std::size_t>(param)].name);
        editor.setValue(param, value);
        EXPECT_FALSE(ok(u"material.get", {{u"material"_s, id}}).value(u"values").toObject().value(name).isUndefined());
        EXPECT_NE(preview(), before) << name.toStdString() << " shows in the preview";
        before = preview();
    }
    ok(u"edit.undo");
    editor.refresh();
    EXPECT_NEAR(static_cast<QDoubleSpinBox&>(editor.editorOf(MaterialParam::GridWidth)).value(), 0.03, 1e-6);

    EXPECT_FALSE(
        m_commands.execute(u"material.set", {{u"material"_s, id}, {u"param"_s, u"gridSize"_s}, {u"value"_s, 0.0}}));
    EXPECT_FALSE(
        m_commands.execute(u"material.set", {{u"material"_s, id}, {u"param"_s, u"edgeWidth"_s}, {u"value"_s, 2.0}}));
}

// T10: the window makes materials and instances in the project, and opens a window per asset, once.
TEST_F(AssetsDockMaterials, CreateMaterialAndInstance)
{
    Meow2::Editor::EditorMainWindowDeps deps = windowDeps();
    deps.assets = &m_assetCommands;
    Meow2::Editor::EditorMainWindow window{deps};
    ok(u"material.create", {{u"path"_s, u"Assets/Gold.m2material"_s}});
    EXPECT_TRUE(std::filesystem::exists(m_project / "Assets" / "Gold.m2material.meta")) << "an ID of its own";
    const QJsonObject listed = ok(u"asset.list");
    EXPECT_TRUE(listed.value(u"materials").toArray().contains(u"Assets/Gold.m2material"_s));
    EXPECT_TRUE(listed.value(u"textures").toArray().contains(u"Assets/Bricks.png"_s));
    const QJsonArray materials = ok(u"material.list").value(u"materials").toArray();
    ASSERT_EQ(materials.size(), 1);
    EXPECT_EQ(materials[0].toObject().value(u"path").toString(), u"Assets/Gold.m2material"_s);

    // Double-clicking (activate) opens the editor; a second time brings the same window forward.
    window.assetsDock().activate(QString::fromStdWString((m_project / "Assets" / "Gold.m2material").wstring()));
    QDockWidget* first = window.openAssetEditor(u"Assets/Gold.m2material"_s);
    ASSERT_NE(first, nullptr);
    EXPECT_EQ(window.openAssetEditor(u"Assets/Gold.m2material"_s), first) << "one window per asset";
    EXPECT_NE(dynamic_cast<Meow2::Editor::MaterialEditorDock*>(first), nullptr);
    EXPECT_NE(dynamic_cast<Meow2::Editor::TextureViewerDock*>(window.openAssetEditor(u"Assets/Bricks.png"_s)), nullptr);
    ok(u"asset.open", {{u"path"_s, u"Assets/Bricks.png"_s}});
    EXPECT_FALSE(m_commands.execute(u"asset.open", {{u"path"_s, u"Scenes/Nothing.m2scene"_s}})) << "no editor for it";
    window.tick(); // the open windows refresh without trouble
}

// T11: MeshRenderer.materials is an asset list in commands: set with undo, listed by component.list.
TEST_F(MaterialOverrides, MaterialOverrideCommand)
{
    const QString material = ok(u"material.create", {{u"path"_s, u"Assets/Red.m2material"_s}}).value(u"id").toString();
    const QString entity = ok(u"entity.create", {{u"name"_s, u"Wall"_s}}).value(u"id").toString();
    ok(u"component.add", {{u"id"_s, entity}, {u"component"_s, u"MeshRenderer"_s}});
    ok(u"component.setField", {{u"id"_s, entity},
                               {u"component"_s, u"MeshRenderer"_s},
                               {u"field"_s, u"materials"_s},
                               {u"value"_s, QJsonArray{QString{}, material}}});
    const Meow2::Result<Meow2::Uuid> uuid = Meow2::Uuid::parse(entity.toStdString());
    ASSERT_TRUE(uuid);
    const std::optional<entt::entity> found = m_world.scene().find(Meow2::EntityId{*uuid});
    ASSERT_TRUE(found);
    const auto& renderer = m_world.scene().registry().get<Meow2::Renderer::MeshRenderer>(*found);
    ASSERT_EQ(renderer.materials.size(), 2U);
    EXPECT_FALSE(renderer.materials[0].isValid()) << "slot 0 keeps the mesh's own";
    EXPECT_EQ(QString::fromStdString(renderer.materials[1].uuid().toString()), material);
    ok(u"edit.undo");
    EXPECT_TRUE(m_world.scene().registry().get<Meow2::Renderer::MeshRenderer>(*found).materials.empty());
    EXPECT_FALSE(m_commands.execute(u"component.setField", {{u"id"_s, entity},
                                                            {u"component"_s, u"MeshRenderer"_s},
                                                            {u"field"_s, u"materials"_s},
                                                            {u"value"_s, QJsonArray{u"not an id"_s}}}));

    // component.list describes it, so the Inspector and agents know its shape.
    const QJsonArray components = ok(u"component.list").value(u"components").toArray();
    bool listed = false;
    for (const QJsonValue& component : components)
    {
        for (const QJsonValue& field : component.toObject().value(u"fields").toArray())
        {
            listed = listed || (component.toObject().value(u"name").toString() == u"MeshRenderer"_s &&
                                field.toObject().value(u"name").toString() == u"materials"_s &&
                                field.toObject().value(u"type").toString() == u"assetList"_s);
        }
    }
    EXPECT_TRUE(listed);
}

// #276 T14: script.create writes a Lua template with every lifecycle function and a .meta (an asset ID), refuses an
//           existing file or another extension, and the Assets dock lists scripts.
TEST_F(AssetCommands, CreatesScript)
{
    // #292: one language per project, chosen before the first script.
    EXPECT_FALSE(m_commands.execute(u"script.create", {{u"path"_s, u"Assets/Scripts/Player.lua"_s}})) << "no language";
    ASSERT_TRUE(m_commands.execute(u"project.setScriptLanguage", {{u"language"_s, u"lua"_s}}));
    EXPECT_FALSE(m_commands.execute(u"script.create", {{u"path"_s, u"Assets/Scripts/Player.cs"_s}})) << "not Lua";
    const QJsonObject made = ok(u"script.create", {{u"path"_s, u"Assets/Scripts/Player.lua"_s}});
    EXPECT_FALSE(made.value(u"id").toString().isEmpty());
    const std::filesystem::path file = m_project / "Assets" / "Scripts" / "Player.lua";
    ASSERT_TRUE(std::filesystem::exists(file));
    EXPECT_TRUE(std::filesystem::exists(m_project / "Assets" / "Scripts" / "Player.lua.meta")) << "it has an ID";
    std::ifstream in(file, std::ios::binary);
    const std::string text{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    for (const char* function : {"onStart", "onFixedUpdate", "onUpdate", "onDestroy", "return Script"})
    {
        EXPECT_NE(text.find(function), std::string::npos) << function;
    }
    EXPECT_FALSE(m_commands.execute(u"script.create", {{u"path"_s, u"Assets/Scripts/Player.lua"_s}})) << "exists";
    EXPECT_FALSE(m_commands.execute(u"script.create", {{u"path"_s, u"Assets/Scripts/Player.txt"_s}})) << "not a .lua";
    EXPECT_EQ(Meow2::Editor::assetIconName(QFileInfo(QString::fromStdWString(file.wstring()))), u"Script"_s);
}

// #278 T13: script.describe lists a script's properties with their kinds and defaults, and says why a script that
//           doesn't load has none.
TEST_F(AssetCommands, DescribesScript)
{
    if (!Meow2::Scripting::scriptLanguageAvailable(Meow2::Scripting::ScriptLanguage::Lua))
    {
        GTEST_SKIP() << "built without Lua (MEOW2_SCRIPTING_LUA)";
    }
    ASSERT_TRUE(m_commands.execute(u"project.setScriptLanguage", {{u"language"_s, u"lua"_s}}));
    const QString id = ok(u"script.create", {{u"path"_s, u"Assets/Scripts/Turret.lua"_s}}).value(u"id").toString();
    const auto write = [this](std::string_view text)
    {
        std::ofstream file(m_project / "Assets" / "Scripts" / "Turret.lua", std::ios::binary | std::ios::trunc);
        file << text;
    };
    write("return { range = 12.5, shots = 3, team = 'red', armed = true, aim = { 0, 1, 0 }, _cooldown = 1 }");
    const QJsonObject described = ok(u"script.describe", {{u"script"_s, id}});
    EXPECT_EQ(described.value(u"path").toString(), u"Assets/Scripts/Turret.lua"_s);
    EXPECT_FALSE(described.contains(u"error"));
    const QJsonArray properties = described.value(u"properties").toArray();
    ASSERT_EQ(properties.size(), 5);
    const auto row = [&](qsizetype i)
    {
        const QJsonObject property = properties[i].toObject();
        return property.value(u"name").toString() + u'/' + property.value(u"kind").toString() + u'/' +
               property.value(u"default").toString();
    };
    EXPECT_EQ(row(0), u"aim/numbers/0, 1, 0"_s);
    EXPECT_EQ(row(1), u"armed/bool/true"_s);
    EXPECT_EQ(row(2), u"range/number/12.5"_s);
    EXPECT_EQ(row(3), u"shots/int/3"_s);
    EXPECT_EQ(row(4), u"team/string/red"_s);

    write("return {\n  range = \n");
    const QJsonObject broken = ok(u"script.describe", {{u"script"_s, u"Assets/Scripts/Turret.lua"_s}});
    EXPECT_TRUE(broken.value(u"properties").toArray().isEmpty());
    EXPECT_TRUE(broken.value(u"error").toString().contains(u"Turret.lua:3:"_s))
        << broken.value(u"error").toString().toStdString();
    EXPECT_FALSE(m_commands.execute(u"script.describe", {{u"script"_s, u"Assets/Scripts/Nope.lua"_s}}));
}

// #280 T14: script.create writes a C# template for a .cs path (a class named after the file, made a valid name), and
//           script.describe compiles it and lists its public fields; the Assets dock lists C# scripts.
TEST_F(AssetCommands, CreatesCSharpScript)
{
    ASSERT_TRUE(m_commands.execute(u"project.setScriptLanguage", {{u"language"_s, u"csharp"_s}}));
    const QString id = ok(u"script.create", {{u"path"_s, u"Assets/Scripts/2-Fast.cs"_s}}).value(u"id").toString();
    EXPECT_FALSE(id.isEmpty());
    const std::filesystem::path file = m_project / "Assets" / "Scripts" / "2-Fast.cs";
    ASSERT_TRUE(std::filesystem::exists(file));
    EXPECT_TRUE(std::filesystem::exists(m_project / "Assets" / "Scripts" / "2-Fast.cs.meta")) << "it has an ID";
    std::ifstream in(file, std::ios::binary);
    const std::string text{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    for (const char* part :
         {"public class _2_Fast : Script", "OnStart()", "OnFixedUpdate(float dt)", "OnUpdate(float dt)", "OnDestroy()"})
    {
        EXPECT_NE(text.find(part), std::string::npos) << part;
    }
    EXPECT_EQ(Meow2::Editor::assetIconName(QFileInfo(QString::fromStdWString(file.wstring()))), u"Script"_s);
    if (!Meow2::Scripting::scriptLanguageAvailable(Meow2::Scripting::ScriptLanguage::CSharp))
    {
        GTEST_SKIP() << "built without C# (MEOW2_SCRIPTING_DOTNET)";
    }
    const QJsonObject described = ok(u"script.describe", {{u"script"_s, id}});
    EXPECT_FALSE(described.contains(u"error")) << described.value(u"error").toString().toStdString();
    const QJsonArray properties = described.value(u"properties").toArray();
    ASSERT_EQ(properties.size(), 1) << "the template compiles, with its one property";
    EXPECT_EQ(properties[0].toObject().value(u"name").toString(), u"Speed"_s);
    EXPECT_EQ(properties[0].toObject().value(u"default").toString(), u"1"_s);
}

// #282 T15: sound.info reads a sound's length and settings, sound.setSettings writes its .meta (undoable), and
//           sound.preview plays it on the UI bus until sound.stopPreview; the Assets dock shows sounds with their icon.
TEST_F(AssetCommands, SoundCommands)
{
    const std::filesystem::path file = m_project / "Assets" / "Hum.wav";
    Meow2::Tests::writeTestWav(file, 24000); // half a second
    EXPECT_EQ(Meow2::Editor::assetIconName(QFileInfo(QString::fromStdWString(file.wstring()))), u"Audio"_s);

    const QJsonObject info = ok(u"sound.info", {{u"sound"_s, u"Assets/Hum.wav"_s}});
    EXPECT_EQ(info.value(u"path").toString(), u"Assets/Hum.wav"_s);
    EXPECT_EQ(info.value(u"loading").toString(), u"auto"_s);
    EXPECT_EQ(info.value(u"bytes").toInt(), 44 + 24000 * 2);
    const QString id = info.value(u"id").toString();
    EXPECT_FALSE(id.isEmpty());
    EXPECT_TRUE(std::filesystem::exists(m_project / "Assets" / "Hum.wav.meta")) << "it has an ID";
    if (m_audio)
    {
        EXPECT_NEAR(info.value(u"seconds").toDouble(), 0.5, 1e-3);
        EXPECT_EQ(info.value(u"channels").toInt(), 1);
        EXPECT_EQ(info.value(u"sampleRate").toInt(), 48000);
        EXPECT_FALSE(info.value(u"streamed").toBool()) << "small sounds are decoded";
    }

    const auto metaText = [this]
    {
        std::ifstream in(m_project / "Assets" / "Hum.wav.meta", std::ios::binary);
        return std::string{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    };
    ok(u"sound.setSettings", {{u"sound"_s, id}, {u"loading"_s, u"stream"_s}});
    EXPECT_NE(metaText().find("stream"), std::string::npos) << metaText();
    EXPECT_EQ(ok(u"sound.info", {{u"sound"_s, id}}).value(u"loading").toString(), u"stream"_s);
    if (m_audio)
    {
        EXPECT_TRUE(ok(u"sound.info", {{u"sound"_s, id}}).value(u"streamed").toBool()) << "loaded again, streamed";
    }
    ok(u"edit.undo");
    EXPECT_EQ(ok(u"sound.info", {{u"sound"_s, id}}).value(u"loading").toString(), u"auto"_s);
    EXPECT_FALSE(m_commands.execute(u"sound.setSettings", {{u"sound"_s, id}, {u"loading"_s, u"later"_s}}));
    EXPECT_FALSE(m_commands.execute(u"sound.info", {{u"sound"_s, u"Assets/Missing.wav"_s}}));

    if (!m_audio)
    {
        EXPECT_FALSE(m_commands.execute(u"sound.preview", {{u"sound"_s, id}})) << "no sound in this build";
        return;
    }
    const QJsonObject preview = ok(u"sound.preview", {{u"sound"_s, id}, {u"volume"_s, 0.5}});
    EXPECT_NEAR(preview.value(u"seconds").toDouble(), 0.5, 1e-3);
    QJsonObject state = ok(u"audio.state");
    EXPECT_EQ(state.value(u"output").toString(), u"manual"_s);
    EXPECT_TRUE(state.value(u"previewing").toBool());
    EXPECT_EQ(state.value(u"voices").toInt(), 1);
    ok(u"sound.preview", {{u"sound"_s, id}});
    m_audio->update();
    EXPECT_EQ(ok(u"audio.state").value(u"voices").toInt(), 1) << "a new preview stops the previous one";
    ok(u"sound.stopPreview");
    m_audio->update();
    state = ok(u"audio.state");
    EXPECT_FALSE(state.value(u"previewing").toBool());
    EXPECT_EQ(state.value(u"voices").toInt(), 0);
    EXPECT_DOUBLE_EQ(state.value(u"buses").toObject().value(u"music").toDouble(), 1.0);
}

// #325 T16: behaviorTree.create, .info and .set: what's written is read back, a tree that can't run is saved with its
//           problems, bad input is refused, and undo and redo restore the file.
TEST_F(AssetCommands, BehaviorTreeCommands)
{
    const QString path = u"Assets/Guard.m2tree"_s;
    const QJsonObject made = ok(u"behaviorTree.create", {{u"path"_s, path}});
    EXPECT_TRUE(std::filesystem::exists(m_project / "Assets" / "Guard.m2tree"));
    EXPECT_EQ(made.value(u"problems").toArray().size(), 1) << "a selector without children can't run";
    EXPECT_FALSE(m_commands.execute(u"behaviorTree.create", {{u"path"_s, path}})) << "it exists already";
    EXPECT_FALSE(m_commands.execute(u"behaviorTree.create", {{u"path"_s, u"Assets/Guard.txt"_s}}));

    const QJsonArray keys{
        QJsonObject{{u"name"_s, u"home"_s}, {u"type"_s, u"vector"_s}, {u"value"_s, QJsonArray{1, 2.5, 3}}},
        QJsonObject{{u"name"_s, u"enemy"_s}, {u"type"_s, u"entity"_s}}};
    const QJsonArray nodes{QJsonObject{{u"id"_s, 1}, {u"kind"_s, u"selector"_s}, {u"children"_s, QJsonArray{2, 3}}},
                           QJsonObject{{u"id"_s, 2},
                                       {u"kind"_s, u"action"_s},
                                       {u"function"_s, u"walk"_s},
                                       {u"arguments"_s, QJsonObject{{u"to"_s, u"$home"_s}, {u"speed"_s, 2}}},
                                       {u"comment"_s, u"say \"hi\"\nthen go"_s},
                                       {u"position"_s, QJsonArray{10.5, -20}}},
                           QJsonObject{{u"id"_s, 3}, {u"kind"_s, u"wait"_s}, {u"seconds"_s, 1.5}}};
    const QJsonObject set =
        ok(u"behaviorTree.set", {{u"behaviorTree"_s, path}, {u"keys"_s, keys}, {u"nodes"_s, nodes}});
    EXPECT_TRUE(set.value(u"problems").toArray().isEmpty());
    QJsonObject info = ok(u"behaviorTree.info", {{u"behaviorTree"_s, made.value(u"id").toString()}});
    EXPECT_EQ(info.value(u"path").toString(), path);
    EXPECT_EQ(info.value(u"root").toInt(), 1);
    EXPECT_EQ(info.value(u"keys").toArray(), keys);
    EXPECT_EQ(info.value(u"nodes").toArray(), nodes);

    const auto refused = [&](const QJsonObject& node, std::string_view message)
    {
        const auto ran =
            m_commands.execute(u"behaviorTree.set", {{u"behaviorTree"_s, path}, {u"nodes"_s, QJsonArray{node}}});
        ASSERT_FALSE(ran);
        EXPECT_NE(ran.error().message.find(message), std::string::npos) << ran.error().message;
    };
    refused({{u"id"_s, 1}, {u"kind"_s, u"dance"_s}}, "kind");
    refused({{u"id"_s, 1}, {u"kind"_s, u"wait"_s}, {u"secnds"_s, 2}}, "secnds");
    refused({{u"id"_s, 1}, {u"kind"_s, u"subtree"_s}, {u"tree"_s, u"Assets/None.m2tree"_s}}, "None.m2tree");
    EXPECT_EQ(ok(u"behaviorTree.info", {{u"behaviorTree"_s, path}}).value(u"nodes").toArray(), nodes) << "unchanged";

    ok(u"edit.undo");
    EXPECT_EQ(ok(u"behaviorTree.info", {{u"behaviorTree"_s, path}}).value(u"nodes").toArray().size(), 1);
    ok(u"edit.redo");
    EXPECT_EQ(ok(u"behaviorTree.info", {{u"behaviorTree"_s, path}}).value(u"nodes").toArray(), nodes);
}

// #327 T5: the small edits of a tree, as an agent uses them: each is one undo step, and bad input changes nothing.
TEST_F(AssetCommands, BehaviorTreeEditCommands)
{
    const QString path = u"Assets/Guard.m2tree"_s;
    ok(u"behaviorTree.create", {{u"path"_s, path}}); // a selector, 1
    const auto edit = [&](const QString& command, QJsonObject parameters)
    {
        parameters.insert(u"behaviorTree"_s, path);
        return ok(u"behaviorTree."_s + command, parameters);
    };
    const auto info = [&]
    {
        return ok(u"behaviorTree.info", {{u"behaviorTree"_s, path}});
    };
    const auto nodeOf = [&](int id)
    {
        for (const QJsonValue& node : info().value(u"nodes").toArray())
        {
            if (node[u"id"].toInt() == id)
            {
                return node.toObject();
            }
        }
        return QJsonObject{};
    };
    std::vector<QJsonObject> steps{info()};
    const auto step = [&](const QString& command, const QJsonObject& parameters)
    {
        QJsonObject result = edit(command, parameters);
        steps.push_back(info());
        EXPECT_NE(steps.back(), steps[steps.size() - 2]) << command.toStdString() << " changed nothing";
        EXPECT_EQ(result.value(u"problems"), steps.back().value(u"problems"));
        return result;
    };

    step(u"setKey"_s, {{u"name"_s, u"home"_s}, {u"type"_s, u"vector"_s}, {u"value"_s, QJsonArray{1, 2, 3}}});
    EXPECT_EQ(step(u"addNode"_s, {{u"kind"_s, u"action"_s},
                                  {u"parent"_s, 1},
                                  {u"fields"_s, QJsonObject{{u"function"_s, u"walk"_s},
                                                            {u"arguments"_s, QJsonObject{{u"to"_s, u"$home"_s}}}}}})
                  .value(u"node")
                  .toInt(),
              2);
    EXPECT_TRUE(info().value(u"problems").toArray().isEmpty());
    step(u"addNode"_s, {{u"kind"_s, u"wait"_s}, {u"parent"_s, 1}, {u"index"_s, 0}});
    EXPECT_EQ(nodeOf(1).value(u"children").toArray(), (QJsonArray{3, 2}));
    EXPECT_EQ(info().value(u"positions").toObject().size(), 3);
    step(u"addNode"_s, {{u"kind"_s, u"invert"_s}, {u"child"_s, 3}, {u"position"_s, QJsonArray{-100, 300}}});
    EXPECT_EQ(nodeOf(4).value(u"children").toArray(), (QJsonArray{3}));
    step(u"disconnect"_s, {{u"parent"_s, 1}, {u"child"_s, 3}});
    step(u"connect"_s, {{u"parent"_s, 1}, {u"child"_s, 4}, {u"index"_s, 0}});
    EXPECT_EQ(nodeOf(1).value(u"children").toArray(), (QJsonArray{4, 2}));
    step(u"arrange"_s, {}); // 4 above 2, as they're tried
    step(u"moveNodes"_s, {{u"positions"_s, QJsonObject{{u"4"_s, QJsonArray{-260, 900}}}}});
    EXPECT_EQ(nodeOf(1).value(u"children").toArray(), (QJsonArray{2, 4})) << "it's below now";
    step(u"arrange"_s, {});
    step(u"setNode"_s, {{u"node"_s, 3}, {u"fields"_s, QJsonObject{{u"seconds"_s, 4}, {u"comment"_s, u"Rest"_s}}}});
    EXPECT_EQ(nodeOf(3).value(u"seconds").toDouble(), 4.0);
    step(u"setNode"_s, {{u"node"_s, 3}, {u"fields"_s, QJsonObject{{u"comment"_s, QJsonValue::Null}}}});
    EXPECT_FALSE(nodeOf(3).contains(u"comment"));
    EXPECT_EQ(nodeOf(3).value(u"seconds").toDouble(), 4.0) << "only what's given";
    step(u"setKey"_s, {{u"name"_s, u"home"_s}, {u"newName"_s, u"base"_s}});
    EXPECT_EQ(nodeOf(2).value(u"arguments").toObject().value(u"to").toString(), u"$base"_s);
    EXPECT_EQ(info().value(u"keys").toArray().at(0)[u"value"].toArray(), (QJsonArray{1, 2, 3})) << "kept";
    step(u"setRoot"_s, {{u"node"_s, 4}});
    step(u"removeNodes"_s, {{u"nodes"_s, QJsonArray{1, 2}}});
    step(u"removeKey"_s, {{u"name"_s, u"base"_s}});

    const QJsonObject last = info();
    const auto refused = [&](const QString& command, QJsonObject parameters, std::string_view message)
    {
        parameters.insert(u"behaviorTree"_s, path);
        const auto ran = m_commands.execute(u"behaviorTree."_s + command, parameters);
        ASSERT_FALSE(ran) << command.toStdString();
        EXPECT_NE(ran.error().message.find(message), std::string::npos) << ran.error().message;
    };
    refused(u"addNode"_s, {{u"kind"_s, u"wait"_s}, {u"parent"_s, 3}}, "can't have children");
    refused(u"addNode"_s, {{u"kind"_s, u"wait"_s}, {u"position"_s, QJsonArray{1}}}, "[x, y]");
    refused(u"connect"_s, {{u"parent"_s, 4}, {u"child"_s, 4}}, "");
    refused(u"setNode"_s, {{u"node"_s, 3}, {u"fields"_s, QJsonObject{{u"children"_s, QJsonArray{4}}}}}, "children");
    refused(u"setNode"_s, {{u"node"_s, 3}, {u"fields"_s, QJsonObject{{u"secnds"_s, 4}}}}, "secnds");
    refused(u"setNode"_s, {{u"node"_s, 9}, {u"fields"_s, QJsonObject{}}}, "9");
    refused(u"moveNodes"_s, {{u"positions"_s, QJsonObject{{u"x"_s, QJsonArray{1, 2}}}}}, "ID");
    refused(u"setKey"_s, {{u"name"_s, u"a b"_s}}, "name");
    refused(u"removeKey"_s, {{u"name"_s, u"none"_s}}, "none");
    EXPECT_EQ(info(), last);

    // Back through every step, and forward again.
    for (std::size_t i = steps.size() - 1; i-- > 0;)
    {
        ok(u"edit.undo");
        EXPECT_EQ(info(), steps[i]) << "undo to step " << i;
    }
    for (std::size_t i = 1; i < steps.size(); ++i)
    {
        ok(u"edit.redo");
    }
    EXPECT_EQ(info(), last);
}

// #327 T11: a behaviour tree is listed, and double-clicking it opens its graph, once.
TEST_F(AssetsDockMaterials, OpensBehaviorTrees)
{
    Meow2::Editor::EditorMainWindowDeps deps = windowDeps();
    deps.assets = &m_assetCommands;
    Meow2::Editor::EditorMainWindow window{deps};
    const QString path = u"Assets/Guard.m2tree"_s;
    ok(u"behaviorTree.create", {{u"path"_s, path}});
    EXPECT_EQ(ok(u"asset.list").value(u"behaviorTrees").toArray(), (QJsonArray{path}));
    window.assetsDock().activate(QString::fromStdWString((m_project / "Assets" / "Guard.m2tree").wstring()));
    std::vector<Meow2::Editor::BehaviorTreeDock*> windows;
    for (QDockWidget* dock : window.findChildren<QDockWidget*>())
    {
        if (auto* tree = dynamic_cast<Meow2::Editor::BehaviorTreeDock*>(dock))
        {
            windows.push_back(tree);
        }
    }
    ASSERT_EQ(windows.size(), 1U);
    EXPECT_EQ(window.openAssetEditor(path), windows.front()) << "one window per asset";
    EXPECT_EQ(windows.front()->graph().nodes().size(), 1U);
    window.tick();
}

// #284 T14: soundGroup.create makes a group, soundGroup.set changes its sounds and pick mode (one undo step each),
//           soundGroup.info reports it, sound.preview plays a pick, and its editor window shows and edits it.
TEST_F(AssetCommands, SoundGroupCommands)
{
    Meow2::Tests::writeTestWav(m_project / "Assets" / "StepA.wav", 4800);
    Meow2::Tests::writeTestWav(m_project / "Assets" / "StepB.wav", 4800);
    ok(u"soundGroup.create", {{u"path"_s, u"Assets/Steps.m2soundgroup"_s},
                              {u"sounds"_s, QJsonArray{u"Assets/StepA.wav"_s}},
                              {u"pick"_s, u"sequence"_s}});
    EXPECT_TRUE(std::filesystem::exists(m_project / "Assets" / "Steps.m2soundgroup"));
    EXPECT_EQ(Meow2::Editor::assetIconName(
                  QFileInfo(QString::fromStdWString((m_project / "Assets" / "Steps.m2soundgroup").wstring()))),
              u"Audio"_s);
    QJsonObject info = ok(u"soundGroup.info", {{u"soundGroup"_s, u"Assets/Steps.m2soundgroup"_s}});
    ASSERT_EQ(info.value(u"sounds").toArray().size(), 1);
    EXPECT_EQ(info.value(u"sounds").toArray()[0].toObject().value(u"path").toString(), u"Assets/StepA.wav"_s);
    EXPECT_EQ(info.value(u"pick").toString(), u"sequence"_s);
    EXPECT_FALSE(m_commands.execute(u"soundGroup.create", {{u"path"_s, u"Assets/Steps.m2soundgroup"_s}}))
        << "it exists already";

    ok(u"soundGroup.set", {{u"soundGroup"_s, u"Assets/Steps.m2soundgroup"_s},
                           {u"sounds"_s, QJsonArray{u"Assets/StepA.wav"_s, u"Assets/StepB.wav"_s}},
                           {u"pick"_s, u"shuffle"_s},
                           {u"pitchVariation"_s, 0.1}});
    info = ok(u"soundGroup.info", {{u"soundGroup"_s, u"Assets/Steps.m2soundgroup"_s}});
    EXPECT_EQ(info.value(u"sounds").toArray().size(), 2);
    EXPECT_EQ(info.value(u"pick").toString(), u"shuffle"_s);
    EXPECT_NEAR(info.value(u"pitchVariation").toDouble(), 0.1, 1e-6);
    ok(u"edit.undo");
    info = ok(u"soundGroup.info", {{u"soundGroup"_s, u"Assets/Steps.m2soundgroup"_s}});
    EXPECT_EQ(info.value(u"sounds").toArray().size(), 1);
    EXPECT_EQ(info.value(u"pick").toString(), u"sequence"_s);
    ok(u"edit.redo");
    for (const QJsonObject& bad : {QJsonObject{{u"pick"_s, u"loud"_s}}, QJsonObject{{u"volumeVariation"_s, 3.0}},
                                   QJsonObject{{u"sounds"_s, QJsonArray{u"Assets/Missing.wav"_s}}}})
    {
        QJsonObject parameters = bad;
        parameters.insert(u"soundGroup"_s, u"Assets/Steps.m2soundgroup"_s);
        EXPECT_FALSE(m_commands.execute(u"soundGroup.set", parameters));
    }

    // The editor window: the list, the mode and the variations, edited through soundGroup.set.
    Meow2::Editor::SoundGroupEditorDock window{m_commands, u"Assets/Steps.m2soundgroup"_s,
                                               [this] { return m_assetCommands.revision(); },
                                               [] { return QStringList{u"Assets/StepB.wav"_s}; }, m_log};
    auto* list = window.findChild<QListWidget*>(u"SoundList"_s);
    auto* pick = window.findChild<QComboBox*>(u"Pick"_s);
    auto* pitch = window.findChild<QDoubleSpinBox*>(u"PitchVariation"_s);
    ASSERT_TRUE(list != nullptr && pick != nullptr && pitch != nullptr);
    EXPECT_EQ(list->count(), 2);
    EXPECT_EQ(pick->currentText(), u"shuffle"_s);
    EXPECT_NEAR(pitch->value(), 0.1, 1e-6);
    list->item(0)->setSelected(true);
    window.findChild<QPushButton*>(u"RemoveSounds"_s)->click();
    EXPECT_EQ(list->count(), 1);
    EXPECT_EQ(list->item(0)->text(), u"Assets/StepB.wav"_s);
    window.findChild<QPushButton*>(u"AddSounds"_s)->click(); // the chooser gives StepB again: allowed twice
    EXPECT_EQ(
        ok(u"soundGroup.info", {{u"soundGroup"_s, u"Assets/Steps.m2soundgroup"_s}}).value(u"sounds").toArray().size(),
        2);
    ok(u"edit.undo");
    window.refresh();
    EXPECT_EQ(list->count(), 1) << "an undo shows in the window";

    if (m_audio)
    {
        const QJsonObject preview = ok(u"sound.preview", {{u"sound"_s, u"Assets/Steps.m2soundgroup"_s}});
        EXPECT_NEAR(preview.value(u"seconds").toDouble(), 0.1, 1e-3) << "one of its sounds";
        ok(u"sound.stopPreview");
    }
}

// #284 T16: the Audio dock lists every bus with its volume, level, ducking and effects, and the voices playing, as
//           audio.state reports them.
TEST_F(AssetCommands, AudioDockShowsVoicesAndBuses)
{
    Meow2::Editor::AudioDock dock{m_commands};
    if (!m_audio)
    {
        dock.refresh(true);
        EXPECT_EQ(dock.busTable().rowCount(), 0) << "no sound in this build";
        return;
    }
    Meow2::Audio::BusMix mix;
    mix.duckedBy = Meow2::Audio::DuckBy::Voice;
    mix.reverb = true;
    m_audio->setBusMix(Meow2::Audio::Bus::Music, mix);
    Meow2::Tests::writeTestWav(m_project / "Assets" / "Hum.wav", 24000);
    ok(u"sound.preview", {{u"sound"_s, u"Assets/Hum.wav"_s}});

    const QJsonObject state = ok(u"audio.state");
    ASSERT_EQ(state.value(u"mix").toArray().size(), static_cast<qsizetype>(Meow2::Audio::c_busCount));
    const QJsonObject music = state.value(u"mix").toArray()[1].toObject();
    EXPECT_EQ(music.value(u"name").toString(), u"music"_s);
    EXPECT_EQ(music.value(u"duckedBy").toString(), u"voice"_s);
    EXPECT_EQ(music.value(u"effects").toArray(), QJsonArray{u"reverb"_s});
    ASSERT_EQ(state.value(u"playing").toArray().size(), 1);
    EXPECT_EQ(state.value(u"playing").toArray()[0].toObject().value(u"bus").toString(), u"ui"_s);

    dock.refresh(true);
    const QTableWidget& buses = dock.busTable();
    ASSERT_EQ(buses.rowCount(), static_cast<int>(Meow2::Audio::c_busCount));
    EXPECT_EQ(buses.item(1, 0)->text(), u"music"_s);
    EXPECT_EQ(buses.item(1, 3)->text(), u"no (voice)"_s);
    EXPECT_EQ(buses.item(1, 4)->text(), u"reverb"_s);
    EXPECT_EQ(buses.item(4, 0)->text(), u"voice"_s);
    const QTableWidget& voices = dock.voiceTable();
    ASSERT_EQ(voices.rowCount(), 1);
    EXPECT_TRUE(voices.item(0, 0)->text().contains(u"Hum.wav"_s));
    EXPECT_EQ(voices.item(0, 1)->text(), u"ui"_s);

    ok(u"sound.stopPreview");
    m_audio->update();
    dock.refresh(true);
    EXPECT_EQ(voices.rowCount(), 0);
    m_audio->setBusMix(Meow2::Audio::Bus::Music, {});
}

// #286 T13: font.info gives a font file an ID and reports its cooked atlas: family, characters, kerning, sizes; a
//           missing or broken font is an error; the Assets dock shows fonts with their icon.
TEST_F(FontCommands, Info)
{
    const std::filesystem::path file = m_project / "Assets" / "Ui.ttf";
    std::filesystem::copy_file(
        std::filesystem::path{MEOW2_FONTS_DIR} / "BarlowSemiCondensed" / "BarlowSemiCondensed-Regular.ttf", file);
    EXPECT_EQ(Meow2::Editor::assetIconName(QFileInfo(QString::fromStdWString(file.wstring()))), u"Font"_s);

    const QJsonObject info = ok(u"font.info", {{u"font"_s, u"Assets/Ui.ttf"_s}});
    EXPECT_FALSE(info.value(u"id").toString().isEmpty());
    EXPECT_TRUE(std::filesystem::exists(m_project / "Assets" / "Ui.ttf.meta")) << "it has an ID";
    EXPECT_TRUE(info.value(u"family").toString().contains(u"Barlow"_s))
        << info.value(u"family").toString().toStdString();
    EXPECT_GE(info.value(u"glyphs").toInt(), 95) << "printable ASCII at least";
    EXPECT_GT(info.value(u"kerningPairs").toInt(), 0);
    EXPECT_GT(info.value(u"atlasWidth").toInt(), 0);
    EXPECT_GT(info.value(u"atlasHeight").toInt(), 0);
    EXPECT_DOUBLE_EQ(info.value(u"sdfSize").toDouble(), 48.0);
    EXPECT_GT(info.value(u"lineHeight").toDouble(), 0.0);
    EXPECT_EQ(ok(u"font.info", {{u"font"_s, info.value(u"id").toString()}}).value(u"glyphs"), info.value(u"glyphs"))
        << "by ID too";

    EXPECT_FALSE(m_commands.execute(u"font.info", {{u"font"_s, u"Assets/Missing.ttf"_s}}));
    {
        std::ofstream broken(m_project / "Assets" / "Broken.ttf", std::ios::binary);
        broken << "not a font";
    }
    EXPECT_FALSE(m_commands.execute(u"font.info", {{u"font"_s, u"Assets/Broken.ttf"_s}}));
}

// #314 T10: the dock lists the selected model's animations and previews them in the scene view, without changing the
//           scene.
TEST_F(AnimationDockTest, PreviewsWithoutChangingTheScene)
{
    auto& animations = child<QComboBox>(u"AnimationChoice"_s);
    ASSERT_EQ(animations.count(), 2);
    EXPECT_EQ(animations.currentText(), u"Bend"_s) << "the Animator's own";
    EXPECT_EQ(child<QLabel>(u"AnimationClock"_s).text(), u"0.00 / 1.00 s"_s);
    const float rest = topX();
    EXPECT_NEAR(rest, 1.0F, 1e-4F);
    const auto stateId = m_document->hasUnsavedChanges();

    m_dock.scrub(1.0F);
    frame(0.0F);
    EXPECT_NEAR(topX(), 0.0F, 1e-3F) << "turned by 90 degrees";
    EXPECT_TRUE(m_dock.previewing());
    EXPECT_FLOAT_EQ(m_world.scene().registry().get<Meow2::Animation::Animator>(m_root).time, 0.0F);
    EXPECT_EQ(m_document->hasUnsavedChanges(), stateId);
    child<QPushButton>(u"AnimationStop"_s).click();
    frame(0.0F);
    EXPECT_NEAR(topX(), rest, 1e-4F);

    // Playing: its time passes; without Loop it stays at the end.
    child<QCheckBox>(u"AnimationLoop"_s).setChecked(false);
    m_dock.showAnimation(m_dock.animation());
    child<QPushButton>(u"AnimationPlay"_s).click();
    frame(0.75F);
    EXPECT_FLOAT_EQ(m_dock.time(), 0.75F);
    frame(0.75F);
    EXPECT_FLOAT_EQ(m_dock.time(), 1.0F);
    EXPECT_NEAR(topX(), 0.0F, 1e-3F);
    child<QCheckBox>(u"AnimationLoop"_s).setChecked(true);
    child<QPushButton>(u"AnimationPlay"_s).click();
    EXPECT_FLOAT_EQ(m_dock.time(), 0.0F) << "from the start again";
    frame(1.25F);
    EXPECT_FLOAT_EQ(m_dock.time(), 0.25F);

    // A joint selects its model; nothing selected ends the preview, and so does closing the window.
    ok(u"selection.set", {{u"ids"_s, QJsonArray{}}});
    frame(0.1F);
    EXPECT_FALSE(m_dock.previewing());
    EXPECT_NEAR(topX(), rest, 1e-4F);
    EXPECT_EQ(animations.count(), 0);
    for (const auto [entity, name] : m_world.scene().registry().view<Meow2::Scene::NameComponent>().each())
    {
        if (name.name == "Top")
        {
            ok(u"selection.set", {{u"ids"_s, QJsonArray{idOf(entity)}}});
        }
    }
    frame(0.0F);
    EXPECT_EQ(animations.count(), 2);
    m_dock.scrub(1.0F);
    m_dock.hide();
    frame(0.0F);
    EXPECT_FALSE(m_dock.previewing());
    EXPECT_NEAR(topX(), rest, 1e-4F);

    EXPECT_FALSE(m_commands.execute(u"animation.preview", {{u"entity"_s, idOf(m_root)}, {u"animation"_s, u"x"_s}}));
}

// #314 T11: events are added, moved, renamed and removed on the timeline, each one step to undo, and saved in the
// .meta.
TEST_F(AnimationDockTest, EditsEvents)
{
    const auto events = [this]
    {
        QStringList list;
        for (const QJsonValue& event : ok(u"animation.info", {{u"animation"_s, m_bend}}).value(u"events").toArray())
        {
            list << u"%1@%2"_s.arg(event[u"name"].toString()).arg(event[u"time"].toDouble(), 0, 'f', 2);
        }
        return list.join(u' ');
    };
    Meow2::Editor::AnimationTimeline& timeline = m_dock.timeline();
    const auto mouse = [&timeline](QEvent::Type type, float time, int y)
    {
        const QPointF at{timeline.xOf(time), static_cast<double>(y)};
        QMouseEvent event{type, at, timeline.mapToGlobal(at), Qt::LeftButton, Qt::LeftButton, Qt::NoModifier};
        QApplication::sendEvent(&timeline, &event);
    };
    const int row = timeline.eventRow();

    mouse(QEvent::MouseButtonDblClick, 0.5F, row);
    EXPECT_EQ(events(), u"event@0.50"_s);
    auto& name = child<QLineEdit>(u"AnimationEventName"_s);
    EXPECT_EQ(name.text(), u"event"_s) << "selected, ready for its name";
    name.setText(u"step"_s);
    emit name.editingFinished();
    EXPECT_EQ(events(), u"step@0.50"_s);

    // A click alone moves nothing; a drag does, at its end.
    mouse(QEvent::MouseButtonPress, 0.5F, row);
    mouse(QEvent::MouseButtonRelease, 0.5F, row);
    EXPECT_EQ(events(), u"step@0.50"_s);
    mouse(QEvent::MouseButtonPress, 0.5F, row);
    mouse(QEvent::MouseMove, 0.75F, row);
    EXPECT_EQ(events(), u"step@0.50"_s);
    mouse(QEvent::MouseButtonRelease, 0.75F, row);
    EXPECT_EQ(events(), u"step@0.75"_s);
    EXPECT_EQ(timeline.selected(), 0);

    // The playhead, and an event there before the first: the list is by time, and the new one selected.
    mouse(QEvent::MouseButtonPress, 0.25F, 5);
    mouse(QEvent::MouseButtonRelease, 0.25F, 5);
    EXPECT_NEAR(m_dock.time(), 0.25F, 1e-3F);
    child<QPushButton>(u"AnimationAddEvent"_s).click();
    EXPECT_EQ(events(), u"event@0.25 step@0.75"_s);
    EXPECT_EQ(timeline.selected(), 0);
    QKeyEvent press{QEvent::KeyPress, Qt::Key_Delete, Qt::NoModifier};
    QApplication::sendEvent(&timeline, &press);
    EXPECT_EQ(events(), u"step@0.75"_s);

    ok(u"edit.undo");
    ok(u"edit.undo");
    EXPECT_EQ(events(), u"step@0.75"_s);
    ok(u"edit.undo");
    EXPECT_EQ(events(), u"step@0.50"_s);
    frame(0.0F);
    ASSERT_EQ(timeline.events().size(), 1U) << "an undo shows in the timeline";
    EXPECT_FLOAT_EQ(timeline.events()[0].time, 0.5F);
    std::ifstream meta{m_project / "Assets" / "Bar.gltf.meta"};
    const std::string text{std::istreambuf_iterator<char>{meta}, {}};
    EXPECT_NE(text.find("step"), std::string::npos) << text;

    const auto refused = [this](double time, const QString& called)
    {
        const QJsonArray list{QJsonObject{{u"time"_s, time}, {u"name"_s, called}}};
        return !m_commands.execute(u"animation.setEvents", {{u"animation"_s, m_bend}, {u"events"_s, list}});
    };
    EXPECT_TRUE(refused(1.5, u"late"_s)) << "the animation is a second long";
    EXPECT_TRUE(refused(-0.5, u"early"_s));
    EXPECT_TRUE(refused(0.5, u" "_s));
}

// #314 T11: an AnimationBlend's animations are picked by name in the Inspector: one row each, and one that adds.
TEST_F(AnimationDockTest, InspectorListsBlendAnimations)
{
    ok(u"component.add", {{u"id"_s, idOf(m_root)}, {u"component"_s, u"AnimationBlend"_s}});
    Meow2::Editor::InspectorDock inspector{m_commands, m_sceneEditor, m_world, m_log};
    inspector.show();
    const auto pick = [&inspector](int row, const QString& id)
    {
        inspector.refresh();
        auto* box = inspector.findChild<QComboBox*>(u"AnimationBlend.animations.%1"_s.arg(row));
        ASSERT_NE(box, nullptr);
        emit box->activated(box->findData(id));
    };
    const auto& blend = m_world.scene().registry().get<Meow2::Animation::AnimationBlend>(m_root);
    pick(0, m_grow);
    pick(1, m_bend);
    ASSERT_EQ(blend.animations.size(), 2U);
    EXPECT_EQ(QString::fromStdString(blend.animations[1].uuid().toString()), m_bend);
    pick(0, QString{}); // removes it
    ASSERT_EQ(blend.animations.size(), 1U);
    EXPECT_EQ(QString::fromStdString(blend.animations[0].uuid().toString()), m_bend);
}
