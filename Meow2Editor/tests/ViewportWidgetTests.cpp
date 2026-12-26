/// @file
/// @brief Tests for ViewportWidget, the editor's native viewport.

#include "EditorTestRig.h"
#include "ViewportWidget.h"

#include <array>
#include <QApplication>
#include <QDockWidget>
#include <QGuiApplication>

namespace
{
using ViewportTest = Meow2::Tests::EditorTest;
} // namespace

TEST_F(ViewportTest, IsInTheSceneDock)
{
    Meow2::Editor::EditorMainWindow window{windowDeps()};
    const auto* dock = window.findChild<QDockWidget*>(u"SceneDock");
    ASSERT_NE(dock, nullptr);
    EXPECT_EQ(dock->widget(), &window.viewport());
    ASSERT_NE(window.centralWidget(), nullptr) << "without one the bottom docks can't be made shorter";
    EXPECT_EQ(window.centralWidget()->maximumWidth(), 0) << "the docks fill the window";
    EXPECT_TRUE(window.viewport().testAttribute(Qt::WA_NativeWindow));
    EXPECT_EQ(window.viewport().paintEngine(), nullptr) << "Qt never paints over the swapchain";
}

TEST_F(ViewportTest, NativeHandleOffscreen)
{
    Meow2::Editor::EditorMainWindow window{windowDeps()};
    window.show();
    EXPECT_EQ(window.viewport().nativeHandle().type, Meow2::Platform::NativeWindowType::None)
        << "the offscreen platform has no OS window to present to";
}

#if defined(_WIN32)
TEST(ViewportWin32, NativeHandle)
{
    // The real Windows platform (no -platform argument), with a window that's never shown.
    std::array<char, 5> program{"test"};
    std::array<char*, 2> arguments{program.data(), nullptr};
    int argumentCount = 1;
    QApplication application{argumentCount, arguments.data()};
    ASSERT_EQ(QGuiApplication::platformName().toStdString(), "windows");

    QWidget window; // the viewport inside a top-level window, as in the editor
    auto* viewport = new Meow2::Editor::ViewportWidget(&window); // owned by the window
    const Meow2::Platform::NativeWindowHandle handle = viewport->nativeHandle();
    EXPECT_EQ(handle.type, Meow2::Platform::NativeWindowType::Win32);
    EXPECT_NE(handle.window, nullptr);
    EXPECT_NE(handle.window, reinterpret_cast<void*>(window.winId())) << "the viewport has its own OS window";
}
#endif
