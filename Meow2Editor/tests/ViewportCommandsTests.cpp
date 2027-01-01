/// @file
/// @brief Tests for the viewport commands and the game viewport dock (without a GPU: nothing is drawn).

#include "EditorTestRig.h"
#include "Viewports/AspectFrame.h"
#include "Viewports/GameViewportDock.h"
#include "Viewports/ViewportController.h"
#include "ViewportWidget.h"

#include <Meow2/Math/Quaternion.h>
#include <Meow2/Scene/Camera.h>

#include <QAction>
#include <QComboBox>
#include <QJsonArray>
#include <QMouseEvent>

namespace
{
using namespace Qt::StringLiterals;
using ViewportCommandsTest = Meow2::Tests::EditorTest;
} // namespace

TEST_F(ViewportCommandsTest, RenderScaleAndModes)
{
    ASSERT_TRUE(m_world.buildDefaultScene(nullptr));
    Meow2::Editor::EditorMainWindow window{windowDeps()};

    // Render scale: 25..100, saved as a preference, shown in the game dock's drop-down.
    const Meow2::Result<QJsonValue> scaled = m_commands.execute(u"viewport.setRenderScale", {{u"percent"_s, 50}});
    ASSERT_TRUE(scaled) << scaled.error().message;
    EXPECT_EQ(scaled->toInt(), 50);
    EXPECT_EQ(m_config.getInt("editor.gameRenderScale", 100), 50);
    window.tick();
    EXPECT_EQ(window.gameDock().renderScaleBox().currentData().toInt(), 50);
    EXPECT_FALSE(m_commands.execute(u"viewport.setRenderScale", {{u"percent"_s, 20}})) << "below 25";
    EXPECT_FALSE(m_commands.execute(u"viewport.setRenderScale", {{u"percent"_s, 110}})) << "above 100";
    EXPECT_FALSE(m_history.canUndo()) << "a preference, not a document change";

    // The drop-down runs the command.
    QComboBox& box = window.gameDock().renderScaleBox();
    box.setCurrentIndex(box.findData(25));
    emit box.activated(box.currentIndex());
    EXPECT_EQ(m_config.getInt("editor.gameRenderScale", 100), 25);

    // Camera mode.
    ASSERT_TRUE(m_commands.execute(u"viewport.setCameraMode", {{u"mode"_s, u"fly"_s}}));
    EXPECT_EQ(window.viewports().camera().mode(), Meow2::Editor::CameraMode::Fly);
    EXPECT_FALSE(m_commands.execute(u"viewport.setCameraMode", {{u"mode"_s, u"walk"_s}}));

    // Focus frames the scene.
    ASSERT_TRUE(m_commands.execute(u"viewport.focus"));
    const Meow2::Result<QJsonValue> info = m_commands.execute(u"viewport.info");
    ASSERT_TRUE(info) << info.error().message;
    EXPECT_EQ((*info)[u"cameraMode"].toString(), u"fly"_s);
    EXPECT_EQ((*info)[u"renderScale"].toInt(), 25);
    EXPECT_FALSE((*info)[u"game"][u"drawn"].toBool()) << "no GPU in the tests, so nothing is drawn";
    EXPECT_EQ((*info)[u"cameraPosition"].toArray().size(), 3);
}

// Owner request 2026-12-28: a double-click on an entity makes the camera follow it, until the user moves the camera.
TEST_F(ViewportCommandsTest, FollowsADoubleClickedEntity)
{
    ASSERT_TRUE(m_commands.execute(u"scene.new"));
    Meow2::Editor::EditorMainWindow window{windowDeps()};
    window.resize(1600, 900);
    window.show();
    window.activateWindow(); // focus, which the clicks need, goes only to an active window, offscreen too
    QCoreApplication::processEvents();
    const Meow2::Result<QJsonValue> made = m_commands.execute(u"entity.create", {{u"name"_s, u"Lamp"_s}});
    ASSERT_TRUE(made) << made.error().message;
    const QString id = (*made)[u"id"].toString();
    // A light: its icon can be clicked without a GPU.
    ASSERT_TRUE(m_commands.execute(u"component.add", {{u"id"_s, id}, {u"component"_s, u"Light"_s}}));
    const auto place = [&](double x)
    {
        ASSERT_TRUE(
            m_commands.execute(u"entity.setTransform", {{u"id"_s, id}, {u"position"_s, QJsonArray{x, 2.0, 3.0}}}));
    };
    const auto following = [this]
    {
        const Meow2::Result<QJsonValue> info = m_commands.execute(u"viewport.info");
        return info ? (*info)[u"following"].toString() : u"no info"_s;
    };
    const auto cameraX = [&window]
    {
        return window.viewports().camera().transform().position.x;
    };
    const auto tick = [&window](float seconds = 0.016F)
    {
        window.tick(seconds);
        QCoreApplication::processEvents();
    };
    QWidget& view = window.viewport();
    QPointF at;
    // The panels change size as the selection does, and the viewport with them: wait for that, then frame and aim.
    const auto aim = [&]
    {
        for (int i = 0; i < 4; ++i)
        {
            tick(5.0F); // and long enough that the next click doesn't belong to the last one
        }
        ASSERT_TRUE(m_commands.execute(u"viewport.focus", {{u"id"_s, id}}));
        at = view.rect().center();
    };
    const auto mouse = [&view, &at](QEvent::Type type, Qt::MouseButton button)
    {
        QMouseEvent event{
            type,          at, view.mapToGlobal(at), button, type == QEvent::MouseButtonRelease ? Qt::NoButton : button,
            Qt::NoModifier};
        QCoreApplication::sendEvent(&view, &event);
    };
    const auto click = [&](QEvent::Type press)
    {
        mouse(press, Qt::LeftButton);
        tick();
        mouse(QEvent::MouseButtonRelease, Qt::LeftButton);
        tick();
    };
    place(10.0);
    ASSERT_TRUE(m_commands.execute(u"selection.set", {{u"ids"_s, QJsonArray{}}}));
    aim();

    // Two clicks far apart in time select; two quick ones follow, though the gizmo is under the cursor by then.
    click(QEvent::MouseButtonPress);
    ASSERT_EQ(m_sceneEditor.selection().size(), 1U) << "the first click selects";
    tick(5.0F);
    click(QEvent::MouseButtonPress);
    EXPECT_TRUE(following().isEmpty()) << "too slow for a double-click";
    click(QEvent::MouseButtonDblClick);
    EXPECT_EQ(following(), id);

    const float before = cameraX();
    place(60.0);
    tick();
    EXPECT_NEAR(cameraX() - before, 50.0F, 1e-2F) << "moved along";

    // Turning the camera circles the entity (owner request); panning ends it, and the camera stays where it is.
    mouse(QEvent::MouseButtonPress, Qt::RightButton);
    tick();
    mouse(QEvent::MouseButtonRelease, Qt::RightButton);
    tick();
    EXPECT_EQ(following(), id);
    mouse(QEvent::MouseButtonPress, Qt::MiddleButton);
    tick();
    mouse(QEvent::MouseButtonRelease, Qt::MiddleButton);
    tick();
    EXPECT_TRUE(following().isEmpty());
    place(10.0);
    tick();
    EXPECT_NEAR(cameraX() - before, 50.0F, 1e-2F) << "no longer moves along";

    // A selected entity's gizmo is on top of it: two quick clicks there follow it too.
    ASSERT_EQ(m_sceneEditor.selection().size(), 1U);
    aim();
    click(QEvent::MouseButtonPress);
    EXPECT_TRUE(following().isEmpty()) << "one click";
    click(QEvent::MouseButtonDblClick);
    EXPECT_EQ(following(), id);

    // As a command; something else framed, enabled false or a deleted entity end it.
    const auto follow = [&]
    {
        ASSERT_TRUE(m_commands.execute(u"viewport.follow", {{u"id"_s, id}}));
        EXPECT_EQ(following(), id);
    };
    follow();
    ASSERT_TRUE(m_commands.execute(u"viewport.focus"));
    EXPECT_TRUE(following().isEmpty());
    follow();
    ASSERT_TRUE(m_commands.execute(u"viewport.follow", {{u"enabled"_s, false}}));
    EXPECT_TRUE(following().isEmpty());
    follow();
    ASSERT_TRUE(m_commands.execute(u"entity.delete", {{u"id"_s, id}}));
    tick();
    EXPECT_TRUE(following().isEmpty());
    EXPECT_FALSE(m_commands.execute(u"viewport.follow", {{u"id"_s, id}})) << "it's gone";
    EXPECT_FALSE(m_commands.execute(u"viewport.follow")) << "nothing selected";
}

// Owner request 2026-12-26: a fixed shape for the game view, or free to follow its window.
TEST_F(ViewportCommandsTest, FixesTheAspectRatio)
{
    using Meow2::Editor::fitAspectRatio;
    using Meow2::Editor::parseAspectRatio;
    EXPECT_DOUBLE_EQ(parseAspectRatio(u"16:9"_s), 16.0 / 9.0);
    for (const QString& name : {u"free"_s, u""_s, u"16"_s, u"16:0"_s, u"-4:3"_s, u"a:b"_s, u"1:2:3"_s})
    {
        EXPECT_EQ(parseAspectRatio(name), 0.0) << name.toStdString();
    }
    EXPECT_EQ(fitAspectRatio({1000, 300}, 1.0), QSize(300, 300)) << "bars left and right";
    EXPECT_EQ(fitAspectRatio({300, 1000}, 1.5), QSize(300, 200)) << "bars above and below";
    EXPECT_EQ(fitAspectRatio({300, 1000}, 0.0), QSize(300, 1000));
    EXPECT_EQ(fitAspectRatio({0, 0}, 1.0), QSize(1, 1));

    ASSERT_TRUE(m_world.buildDefaultScene(nullptr));
    Meow2::Editor::EditorMainWindow window{windowDeps()};
    window.resize(1600, 900);
    window.show();
    Meow2::Editor::GameViewportDock& dock = window.gameDock();
    dock.raise();
    const auto settle = [&window]
    {
        window.tick();
        QCoreApplication::processEvents();
        window.tick();
    };
    settle();
    const QWidget& view = dock.viewport();
    const QWidget& frame = *view.parentWidget();
    EXPECT_EQ(view.size(), frame.size()) << "free by default";
    for (const char* const name : Meow2::Editor::c_gameAspectRatios)
    {
        const QString ratio = QString::fromLatin1(name);
        const Meow2::Result<QJsonValue> set = m_commands.execute(u"viewport.setAspectRatio", {{u"ratio"_s, ratio}});
        ASSERT_TRUE(set) << set.error().message;
        settle();
        EXPECT_EQ(dock.aspectRatioBox().currentData().toString(), ratio);
        const double wanted = parseAspectRatio(ratio);
        EXPECT_EQ(view.size(), fitAspectRatio(frame.size(), wanted)) << name;
        if (wanted > 0.0)
        {
            EXPECT_NEAR(static_cast<double>(view.width()) / view.height(), wanted, 0.02) << name;
        }
        EXPECT_NEAR(view.geometry().center().x(), frame.rect().center().x(), 1) << name;
        EXPECT_NEAR(view.geometry().center().y(), frame.rect().center().y(), 1) << name;
    }
    EXPECT_FALSE(m_commands.execute(u"viewport.setAspectRatio", {{u"ratio"_s, u"7:3"_s}}));
    EXPECT_FALSE(m_history.canUndo()) << "a preference, not a document change";

    // The drop-down runs the command, and the shape stays as the window changes size.
    QComboBox& box = dock.aspectRatioBox();
    box.setCurrentIndex(box.findData(u"4:3"_s));
    emit box.activated(box.currentIndex());
    EXPECT_EQ(m_config.getString("editor.gameAspectRatio", ""), "4:3");
    window.resize(1200, 800);
    settle();
    EXPECT_EQ(view.size(), fitAspectRatio(frame.size(), 4.0 / 3.0));
    const Meow2::Result<QJsonValue> info = m_commands.execute(u"viewport.info");
    ASSERT_TRUE(info);
    EXPECT_EQ((*info)[u"aspectRatio"].toString(), u"4:3"_s);

    // Behind another tab, the UI view's page still has the shape.
    ASSERT_TRUE(m_commands.execute(u"viewport.setUiView", {{u"enabled"_s, true}}));
    window.viewport().parentWidget()->raise();
    settle();
    const Meow2::Result<QJsonValue> hidden = m_commands.execute(u"viewport.info");
    ASSERT_TRUE(hidden);
    const QJsonValue page = (*hidden)[u"page"];
    EXPECT_NEAR(page[u"width"].toDouble() / page[u"height"].toDouble(), 4.0 / 3.0, 0.02);
}

TEST_F(ViewportCommandsTest, SetsUpscaling)
{
    ASSERT_TRUE(m_world.buildDefaultScene(nullptr));
    Meow2::Editor::EditorMainWindow window{windowDeps()};
    EXPECT_EQ(window.viewports().upscaling().method, Meow2::Renderer::UpscalingMethod::Off) << "off unless asked for";

    const Meow2::Result<QJsonValue> set = m_commands.execute(
        u"viewport.setUpscaling", {{u"method"_s, u"fsr"_s}, {u"quality"_s, u"performance"_s}, {u"sharpness"_s, 40}});
    ASSERT_TRUE(set) << set.error().message;
    EXPECT_EQ((*set)[u"method"].toString(), u"fsr"_s);
    EXPECT_EQ((*set)[u"running"].toString(), QString{}) << "nothing is drawn without a GPU";
    EXPECT_EQ(m_config.getString("editor.gameUpscaling", ""), "fsr");
    const Meow2::Renderer::UpscalingSettings settings = window.viewports().upscaling();
    EXPECT_EQ(settings.method, Meow2::Renderer::UpscalingMethod::Fsr);
    EXPECT_EQ(settings.quality, Meow2::Renderer::UpscalingQuality::Performance);
    EXPECT_FLOAT_EQ(settings.sharpness, 0.4F);

    // One parameter leaves the others; unknown names are refused, here and through the settings.
    ASSERT_TRUE(m_commands.execute(u"viewport.setUpscaling", {{u"method"_s, u"taa"_s}}));
    EXPECT_EQ(window.viewports().upscaling().quality, Meow2::Renderer::UpscalingQuality::Performance);
    EXPECT_FALSE(m_commands.execute(u"viewport.setUpscaling", {{u"method"_s, u"dlss"_s}}));
    EXPECT_FALSE(m_commands.execute(u"settings.set", {{u"key"_s, u"editor.gameUpscaling"_s}, {u"value"_s, u"dlss"_s}}));
    EXPECT_FALSE(m_history.canUndo()) << "a preference, not a document change";
    const Meow2::Result<QJsonValue> info = m_commands.execute(u"viewport.info");
    ASSERT_TRUE(info) << info.error().message;
    EXPECT_EQ((*info)[u"upscaling"][u"method"].toString(), u"taa"_s);

    // The Game window's drop-downs show it and run the command; what doesn't count is greyed out.
    window.tick();
    Meow2::Editor::GameViewportDock& dock = window.gameDock();
    EXPECT_EQ(dock.upscalingBox().currentData().toString(), u"taa"_s);
    EXPECT_EQ(dock.upscalingQualityBox().currentData().toString(), u"performance"_s);
    EXPECT_FALSE(dock.renderScaleBox().isEnabled()) << "the quality decides the size";
    dock.upscalingQualityBox().setCurrentIndex(dock.upscalingQualityBox().findData(u"balanced"_s));
    emit dock.upscalingQualityBox().activated(dock.upscalingQualityBox().currentIndex());
    EXPECT_EQ(m_config.getString("editor.gameUpscalingQuality", ""), "balanced");
    dock.upscalingBox().setCurrentIndex(dock.upscalingBox().findData(u"off"_s));
    emit dock.upscalingBox().activated(dock.upscalingBox().currentIndex());
    window.tick();
    EXPECT_TRUE(dock.renderScaleBox().isEnabled());
    EXPECT_FALSE(dock.upscalingQualityBox().isEnabled());
}

// #376: smooth edges within a frame, for the game view and the editor's own.
TEST_F(ViewportCommandsTest, SetsAntiAliasing)
{
    using Meow2::Renderer::AntiAliasing;
    ASSERT_TRUE(m_world.buildDefaultScene(nullptr));
    Meow2::Editor::EditorMainWindow window{windowDeps()};
    EXPECT_EQ(window.viewports().antiAliasing(true), AntiAliasing::Off) << "off unless asked for";
    EXPECT_EQ(window.viewports().antiAliasing(false), AntiAliasing::Off);

    const Meow2::Result<QJsonValue> set = m_commands.execute(u"viewport.setAntiAliasing", {{u"mode"_s, u"msaa4"_s}});
    ASSERT_TRUE(set) << set.error().message;
    EXPECT_EQ((*set)[u"game"].toString(), u"msaa4"_s);
    EXPECT_EQ((*set)[u"editor"].toString(), u"off"_s) << "the game's view by default";
    EXPECT_FALSE((*set)[u"replacedByUpscaling"].toBool(true));
    EXPECT_EQ(m_config.getString("editor.gameAntiAliasing", ""), "msaa4");
    ASSERT_TRUE(
        m_commands.execute(u"viewport.setAntiAliasing", {{u"mode"_s, u"fxaa"_s}, {u"viewport"_s, u"editor"_s}}));
    EXPECT_EQ(window.viewports().antiAliasing(true), AntiAliasing::Msaa4);
    EXPECT_EQ(window.viewports().antiAliasing(false), AntiAliasing::Fxaa);
    EXPECT_FALSE(m_commands.execute(u"viewport.setAntiAliasing", {{u"mode"_s, u"msaa16"_s}}));
    EXPECT_FALSE(m_commands.execute(u"viewport.setAntiAliasing"));
    EXPECT_FALSE(m_history.canUndo()) << "a preference, not a document change";
    const Meow2::Result<QJsonValue> info = m_commands.execute(u"viewport.info");
    ASSERT_TRUE(info) << info.error().message;
    EXPECT_EQ((*info)[u"antiAliasing"][u"game"].toString(), u"msaa4"_s);

    // The Game window's drop-down shows it and runs the command; upscaling takes over.
    window.tick();
    Meow2::Editor::GameViewportDock& dock = window.gameDock();
    EXPECT_EQ(dock.antiAliasingBox().currentData().toString(), u"msaa4"_s);
    dock.antiAliasingBox().setCurrentIndex(dock.antiAliasingBox().findData(u"msaa8"_s));
    emit dock.antiAliasingBox().activated(dock.antiAliasingBox().currentIndex());
    EXPECT_EQ(m_config.getString("editor.gameAntiAliasing", ""), "msaa8");
    ASSERT_TRUE(m_commands.execute(u"viewport.setUpscaling", {{u"method"_s, u"taa"_s}}));
    window.tick();
    EXPECT_FALSE(dock.antiAliasingBox().isEnabled());
    const Meow2::Result<QJsonValue> replaced =
        m_commands.execute(u"viewport.setAntiAliasing", {{u"mode"_s, u"fxaa"_s}});
    ASSERT_TRUE(replaced) << replaced.error().message;
    EXPECT_TRUE((*replaced)[u"replacedByUpscaling"].toBool()) << "set, but not what the view shows";
}

TEST_F(ViewportCommandsTest, DefaultSceneHasAMainCamera)
{
    ASSERT_TRUE(m_world.buildDefaultScene(nullptr));
    m_world.update(nullptr);
    const std::optional<entt::entity> camera = Meow2::Scene::findMainCamera(m_world.scene());
    ASSERT_TRUE(camera);
    const std::optional<Meow2::Math::Transform> transform = Meow2::Scene::cameraTransform(m_world.scene(), *camera);
    ASSERT_TRUE(transform);
    EXPECT_LT(transform->position.z, 0.0F) << "behind the cubes, looking at them";
    EXPECT_GT(m_world.bounds().radius, 1.0F);
}

// #228: the gizmo's mode, axes and snapping through viewport.setGizmo, shown by viewport.info and the toolbar.
TEST_F(ViewportCommandsTest, GizmoCommand)
{
    Meow2::Editor::EditorMainWindow window{windowDeps()};
    const auto actionNamed = [&window](const QString& text)
    {
        for (QAction* action : window.findChildren<QAction*>())
        {
            if (action->text() == text)
            {
                return action;
            }
        }
        return static_cast<QAction*>(nullptr);
    };
    QAction* move = actionNamed(u"Move"_s);
    QAction* rotate = actionNamed(u"Rotate"_s);
    QAction* local = actionNamed(u"Local axes"_s);
    QAction* snap = actionNamed(u"Snap"_s);
    ASSERT_TRUE(move && rotate && local && snap);
    window.tick();
    EXPECT_TRUE(move->isChecked()) << "translate in world space, without snapping, at first";
    EXPECT_FALSE(local->isChecked());

    ASSERT_TRUE(m_commands.execute(u"viewport.setGizmo",
                                   {{u"mode"_s, u"rotate"_s}, {u"space"_s, u"local"_s}, {u"snap"_s, true}}));
    EXPECT_EQ(window.viewports().gizmo().mode(), Meow2::Editor::GizmoMode::Rotate);
    EXPECT_EQ(window.viewports().gizmo().space(), Meow2::Editor::GizmoSpace::Local);
    EXPECT_TRUE(window.viewports().snapping());
    const Meow2::Result<QJsonValue> info = m_commands.execute(u"viewport.info");
    ASSERT_TRUE(info);
    EXPECT_EQ((*info)[u"gizmo"][u"mode"].toString(), u"rotate"_s);
    EXPECT_EQ((*info)[u"gizmo"][u"space"].toString(), u"local"_s);
    EXPECT_TRUE((*info)[u"gizmo"][u"snap"].toBool());
    window.tick();
    EXPECT_TRUE(rotate->isChecked()) << "the toolbar follows";
    EXPECT_FALSE(move->isChecked());
    EXPECT_TRUE(local->isChecked());
    EXPECT_TRUE(snap->isChecked());

    // Only what's given changes; bad values are refused; nothing goes into the history.
    ASSERT_TRUE(m_commands.execute(u"viewport.setGizmo", {{u"snap"_s, false}}));
    EXPECT_EQ(window.viewports().gizmo().mode(), Meow2::Editor::GizmoMode::Rotate);
    EXPECT_FALSE(window.viewports().snapping());
    EXPECT_FALSE(m_commands.execute(u"viewport.setGizmo", {{u"mode"_s, u"shear"_s}}));
    EXPECT_FALSE(m_commands.execute(u"viewport.setGizmo", {{u"space"_s, u"screen"_s}}));
    EXPECT_FALSE(m_history.canUndo());

    // The toolbar runs the command.
    move->trigger();
    EXPECT_EQ(window.viewports().gizmo().mode(), Meow2::Editor::GizmoMode::Translate);
    local->trigger();
    EXPECT_EQ(window.viewports().gizmo().space(), Meow2::Editor::GizmoSpace::World);
}

// Owner report: W and E didn't reach the flying camera. The gizmo keys are viewport-only actions that step aside
// while the camera flies; the toolbar items have no shortcut that could take the keys.
TEST_F(ViewportCommandsTest, GizmoKeysStepAsideWhileFlying)
{
    Meow2::Editor::EditorMainWindow window{windowDeps()};
    auto* keyW = window.findChild<QAction*>(u"GizmoKeyW"_s);
    auto* keyE = window.findChild<QAction*>(u"GizmoKeyE"_s);
    ASSERT_TRUE(keyW && keyE);
    for (QAction* action : window.findChildren<QAction*>())
    {
        if (action->text() == u"Move"_s || action->text() == u"Rotate"_s || action->text() == u"Scale"_s)
        {
            EXPECT_TRUE(action->shortcut().isEmpty()) << action->text().toStdString() << " takes no key";
        }
    }
    window.tick();
    EXPECT_TRUE(keyW->isEnabled()) << "orbiting: W picks the move gizmo";

    ASSERT_TRUE(m_commands.execute(u"viewport.setCameraMode", {{u"mode"_s, u"fly"_s}}));
    window.tick();
    EXPECT_FALSE(keyW->isEnabled()) << "flying: W moves the camera";
    EXPECT_FALSE(keyE->isEnabled()) << "and E lifts it";

    ASSERT_TRUE(m_commands.execute(u"viewport.setCameraMode", {{u"mode"_s, u"orbit"_s}}));
    window.tick();
    EXPECT_TRUE(keyW->isEnabled());
    keyE->trigger();
    EXPECT_EQ(window.viewports().gizmo().mode(), Meow2::Editor::GizmoMode::Rotate);
}

// Owner request (#229): the view-axis gizmo's command turns the camera to look from a side.
TEST_F(ViewportCommandsTest, ViewFromASide)
{
    Meow2::Editor::EditorMainWindow window{windowDeps()};
    ASSERT_TRUE(m_commands.execute(u"viewport.viewFrom", {{u"side"_s, u"+x"_s}}));
    const Meow2::Math::Vec3 forward =
        Meow2::Math::rotate(window.viewports().camera().transform().rotation, Meow2::Math::c_forward);
    EXPECT_NEAR(forward.x, -1.0F, 1e-3F) << "from +X, looking along -X";
    ASSERT_TRUE(m_commands.execute(u"viewport.viewFrom", {{u"side"_s, u"-z"_s}}));
    EXPECT_NEAR(Meow2::Math::rotate(window.viewports().camera().transform().rotation, Meow2::Math::c_forward).z, 1.0F,
                1e-3F);
    EXPECT_FALSE(m_commands.execute(u"viewport.viewFrom", {{u"side"_s, u"top"_s}}));
    EXPECT_FALSE(m_history.canUndo()) << "how the scene is viewed, not an edit";
}

// #260 T2: viewport.set2DView turns a 2D scene's view and gizmo between the 2D view and 3D; the toolbar's 2D button
// follows and runs it; a 2D scene opened later starts in the 2D view again; in a 3D scene it changes nothing.
TEST_F(ViewportCommandsTest, Set2DView)
{
    Meow2::Editor::EditorMainWindow window{windowDeps()};
    QAction* button = window.findChild<QAction*>(u"View2DAction"_s);
    ASSERT_NE(button, nullptr);
    window.tick();
    EXPECT_FALSE(button->isEnabled()) << "a 3D scene";
    ASSERT_TRUE(m_commands.execute(u"viewport.set2DView", {{u"enabled"_s, true}}));
    EXPECT_FALSE(window.viewports().camera().is2D()) << "no 2D view in a 3D scene";

    ASSERT_TRUE(m_commands.execute(u"scene.new", {{u"discard"_s, true}, {u"mode"_s, u"2d"_s}}));
    window.tick();
    EXPECT_TRUE(button->isEnabled());
    EXPECT_TRUE(button->isChecked());
    EXPECT_TRUE(window.viewports().camera().is2D());
    EXPECT_TRUE(window.viewports().gizmo().planar());

    ASSERT_TRUE(m_commands.execute(u"viewport.set2DView", {{u"enabled"_s, false}}));
    EXPECT_FALSE(window.viewports().camera().is2D()) << "at once";
    EXPECT_FALSE(window.viewports().gizmo().planar()) << "the full gizmo, to move things in depth";
    const Meow2::Result<QJsonValue> info = m_commands.execute(u"viewport.info");
    ASSERT_TRUE(info);
    EXPECT_FALSE((*info)[u"view2D"].toBool());
    window.tick();
    EXPECT_FALSE(window.viewports().camera().is2D()) << "and it stays so";
    EXPECT_FALSE(button->isChecked());
    EXPECT_FALSE(m_history.canUndo()) << "a view setting, not a document change";

    button->trigger();
    EXPECT_TRUE(window.viewports().camera().is2D()) << "the button runs the command";
    button->trigger();
    EXPECT_FALSE(window.viewports().camera().is2D());

    // Another 2D scene starts in the 2D view.
    ASSERT_TRUE(m_commands.execute(u"scene.new", {{u"discard"_s, true}}));
    window.tick();
    ASSERT_TRUE(m_commands.execute(u"scene.new", {{u"discard"_s, true}, {u"mode"_s, u"2d"_s}}));
    window.tick();
    EXPECT_TRUE(window.viewports().camera().is2D());
    EXPECT_FALSE(m_commands.execute(u"viewport.set2DView", {})) << "enabled is required";
}
