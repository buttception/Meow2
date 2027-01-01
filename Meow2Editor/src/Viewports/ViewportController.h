#pragma once

/// @file
/// @brief ViewportController: drives the editor and game viewports each frame, and their commands.

#include "Commands/EditorCommandRegistry.h"
#include "Commands/EditorSettings.h"
#include "Editing/ClickSelection.h"
#include "Editing/EntityIcons.h"
#include "Editing/Gizmo.h"
#include "Editing/RectTool.h"
#include "Editing/SceneEditor.h"
#include "Editing/TilePainter.h"
#include "Viewports/CaptureTools.h"
#include "Viewports/DebugTools.h"
#include "Viewports/EditorCamera.h"
#include "Viewports/GameTypes.h"
#include "ViewportWidget.h"

#include <Meow2/Core/Log/Logger.h>
#include <Meow2/GameUi/UiLayout.h>
#include <Meow2/GameUi/UiWidgets.h>
#include <Meow2/Graphics/Renderer/AntiAliasing.h>
#include <Meow2/Graphics/Renderer/Upscaling.h>
#include <Meow2/Platform/Input/InputSystem.h>

#include <cstdint>
#include <optional>
#include <QJsonObject>
#include <string>
#include <utility>
#include <vector>

namespace Meow2::Editor
{
class NavigationCommands;
class QtInputSource;

/// @brief `editor.gameRenderScale`: the game viewport's render scale in percent.
inline constexpr const char* c_gameRenderScaleKey = "editor.gameRenderScale";

/// @brief What a ViewportController works with. Plain data (references); everything must outlive it.
struct ViewportControllerDeps
{
    EditorCommandRegistry& commands; ///< Where its commands are registered.
    EditorSettings& settings;        ///< The game view's render scale (`editor.gameRenderScale`).
    GameWorld& world;                ///< The scene both viewports show.
    SceneEditor& sceneEditor;        ///< The selection: outlined, and set by clicking in the editor viewport.
    Input::InputSystem& input;       ///< Keyboard and mouse, fed by the QtInputSource.
    QtInputSource& inputSource;      ///< Says which viewport has focus.
    GameRenderer* renderer;          ///< Draws the viewports; null without a GPU (offscreen platform, tests).
    ViewportWidget& editorViewport;  ///< The editor viewport's widget.
    ViewportWidget& gameViewport;    ///< The game viewport's widget.
    Log::Logger& log;                ///< Receives drawing failures.
    /// Headless (`--headless`): no native windows, so both viewports draw into offscreen textures of this size in
    /// pixels, always visible (agents see them through `viewport.screenshot`). Unset: the widgets' windows.
    std::optional<std::pair<std::uint32_t, std::uint32_t>> headlessSize = std::nullopt;
    /// The Tile palette's painter: while it has a tool and a Tilemap, a press on the map paints instead of picking
    /// (TilePainter::update()), and the map's outline and the hovered cell are drawn. Null: no painting.
    TilePainter* tilePainter = nullptr;
    /// Draws the navigation mesh in the editor viewport when it's shown; null: never.
    NavigationCommands* navigation = nullptr;
};

/// @brief Runs the two viewports: the editor camera from the input, each viewport's size and visibility, the scene's
///        transforms, and one frame of both through the GameRenderer.
///
/// The editor viewport shows the EditorCamera; the game viewport shows the scene's main camera (`Scene::Camera`).
/// A left click (without Alt, which orbits) in the editor viewport picks what's under the cursor on the GPU and
/// runs `selection.set` with it when the result comes back (ClickSelection: the nearest, the next one behind on a
/// second click at the same spot, Ctrl to add or remove, nothing to clear); the selection is outlined there.
/// The last selected entity gets a gizmo there (Gizmo): hovering highlights a handle, and dragging one runs
/// `entity.setTransform` previews while the button is held and one recorded step on release, so a drag is one undo
/// step; a gizmo under the cursor wins over picking. Snapping is on with `viewport.setGizmo {snap}` or while Ctrl is
/// held, in the steps of `editor.snap.*`.
/// A viewport whose widget isn't visible (a hidden or tabbed-away dock) isn't drawn. Its commands:
/// - `viewport.focus {id}`: frames an entity and everything under it, or the selection, or the whole scene (F);
/// - `viewport.follow {id, enabled}`: frames an entity and moves along with it (a double-click on it, in the Hierarchy
///   or the editor viewport), until the user moves the camera, something else is framed or the entity is gone;
/// - `viewport.setCameraMode {mode}`: `orbit` or `fly`;
/// - `viewport.setRenderScale {percent}`: the game viewport's render scale, 25..100, saved as
///   `editor.gameRenderScale`;
/// - `viewport.setAspectRatio {ratio}`: the game viewport's shape (`free`, `16:9`, …), saved as
///   `editor.gameAspectRatio`;
/// - `viewport.setAntiAliasing {mode, viewport}`: smooth edges within each frame, in the game viewport or the editor's
///   own, saved as `editor.gameAntiAliasing` and `editor.viewAntiAliasing`;
/// - `viewport.setUpscaling {method, quality, sharpness}`: the game viewport's temporal anti-aliasing and upscaling
///   (each optional), saved as `editor.gameUpscaling*`; it replaces the render scale while it's on;
/// - `viewport.viewFrom {side}`: looks from +x, -x, +y, -y, +z or -z (the view-axis gizmo in the top-right corner);
/// - `viewport.setGizmo {mode, space, snap}`: the gizmo's mode (`translate`, `rotate`, `scale`), axes (`world`,
///   `local`) and snapping (each optional);
/// - `viewport.set2DView {enabled}`: in a 2D scene, the 2D view (front, orthographic, planar gizmo) or the 3D camera
///   and full gizmo, to see and change depth; it keeps the framing either way;
/// - `viewport.setUiView {enabled}`: the UI view (below), or back to the scene;
/// - query `viewport.info` (with `following`, `uiView` and the UI view's `page`): each viewport's size, visibility,
/// whether it drew, the camera mode and the render scale.
/// - query `viewport.screenshot {viewport, maxSize}`: a PNG of a viewport, deferred (an MCP call waits for it):
///   the renderer copies the next frame of it back (GameRenderer::requestScreenshot()), and the query
///   `viewport.screenshotResult {serial}` answers `{waiting: true}` until it has come back and been encoded.
/// **UI view** (Unity's 2D view of a canvas): the editor viewport shows the game screen as a page, the size the game
/// viewport has (1920 × 1080 without one), with the game UI laid out on it and nothing of the scene. The wheel zooms
/// about the cursor; the middle or right button, or Alt with the left, pans. A click selects the topmost element
/// under the cursor (Ctrl adds or removes it); the selected element gets the Rect tool (RectTool): drag inside to move
/// it, an edge or corner to resize it (Alt about its centre, Shift keeping its proportions), the pivot to move it, an
/// anchor to re-anchor it; Ctrl snaps. A drag runs `ui.setRect` previews and one recorded step on release.
/// `viewport.focus` on a UI element (F, or a double-click in the Hierarchy) turns the UI view on and frames the page;
/// on anything else it turns it off.
/// Headless (ViewportControllerDeps::headlessSize), both viewports are offscreen textures of a fixed size, always
/// drawn.
/// @par Thread safety
/// Not thread-safe; GUI thread only.
class ViewportController
{
public:
    /// @brief Registers the viewport commands and adds the two viewports to the renderer (if there is one).
    /// @param deps What it works with.
    explicit ViewportController(const ViewportControllerDeps& deps);

    /// @brief Removes its commands.
    ~ViewportController();

    ViewportController(const ViewportController&) = delete;            ///< Holds references and registered commands.
    ViewportController& operator=(const ViewportController&) = delete; ///< Holds references and registered commands.

    /// @brief One frame: input → camera (only while the editor viewport has focus), sizes and visibility, the scene's
    ///        transforms and instances, then drawing.
    /// @param deltaSeconds The frame's length.
    void tick(float deltaSeconds);

    /// @brief The editor viewport's camera.
    /// @return It.
    [[nodiscard]] EditorCamera& camera()
    {
        return m_camera;
    }

    /// @brief The editor viewport's gizmo (its mode and space).
    /// @return It.
    [[nodiscard]] const Gizmo& gizmo() const
    {
        return m_gizmo;
    }

    /// @brief Whether the last tick() drew a viewport. Drawing waits for the display (vsync), so the editor's frame
    ///        timer can run as fast as it likes then; without it, the timer must pace frames itself.
    /// @return True if a viewport was drawn.
    [[nodiscard]] bool drewLastFrame() const
    {
        return m_drew;
    }

    /// @brief Whether snapping is switched on (Ctrl snaps while held either way).
    /// @return True if it is.
    [[nodiscard]] bool snapping() const
    {
        return m_snap;
    }

    /// @brief Whether a 2D scene is seen in the 2D view (`viewport.set2DView`); on again for each 2D scene entered.
    /// @return True for the 2D view (the default), false for the 3D camera.
    [[nodiscard]] bool view2D() const
    {
        return m_view2D;
    }

    /// @brief What the main loop's last turn took, for the performance overlay's CPU time.
    /// @param milliseconds Its length, waiting for the display included.
    void setWorkMilliseconds(float milliseconds)
    {
        m_workMilliseconds = milliseconds;
    }

    /// @brief Whether the editor viewport shows the UI view (`viewport.setUiView`).
    /// @return True in the UI view.
    [[nodiscard]] bool uiView() const
    {
        return m_uiView;
    }

    /// @brief How the UI view shows the page (its zoom and position), for tests.
    /// @return The view.
    [[nodiscard]] const UiPageView& pageView() const
    {
        return m_page;
    }

    /// @brief Whether the scene was 2D at the last tick (the 2D view toggle applies only then).
    /// @return True for a 2D scene.
    [[nodiscard]] bool scene2D() const
    {
        return m_scene2D;
    }

    /// @brief The game viewport's aspect ratio, from the settings.
    /// @return `free`, or a name like `16:9` (c_gameAspectRatios).
    [[nodiscard]] QString aspectRatio() const;

    /// @brief The game viewport's render scale, from the settings.
    /// @return 25 to 100.
    [[nodiscard]] int renderScalePercent() const;

    /// @brief How a viewport's edges are smoothed, from the settings.
    /// @param game The game viewport; false: the editor's own.
    /// @return The setting.
    [[nodiscard]] Renderer::AntiAliasing antiAliasing(bool game) const;

    /// @brief The game viewport's upscaling, from the settings.
    /// @return It.
    [[nodiscard]] Renderer::UpscalingSettings upscaling() const;

    /// @brief The editor viewport's debug tools and the Stats dock's figures (their commands are registered).
    /// @return Them.
    [[nodiscard]] const DebugTools& debugTools() const
    {
        return m_debugTools;
    }

private:
    /// @brief Registers `viewport.*`.
    void registerCommands();
    /// @brief Both viewports' anti-aliasing, for the commands' answers.
    [[nodiscard]] QJsonObject describeAntiAliasing() const;
    /// @brief The game viewport's upscaling and what its last frame really used, for the commands' answers.
    [[nodiscard]] QJsonObject describeUpscaling() const;
    /// @brief Adds the two viewports to the renderer, if their widgets have native windows.
    void addViewports();
    /// @brief Turns a left click (press and release without moving, no Alt) into a pick request.
    void handleClicks();
    /// @brief Applies a pick's result to the selection through `selection.set`.
    /// @param result What the pick found.
    void applyPick(const PickResult& result);

    /// @brief The canvas the UI view shows: the selection's when that's in the world, and the last one shown while
    ///        nothing of any UI is selected.
    /// @return The canvas in the world; null: the game's screen.
    [[nodiscard]] entt::entity pageCanvas();
    /// @brief Selects an entity clicked in the viewport (a camera icon), as a pick does: alone, or toggled with Ctrl.
    /// @param entity The entity.
    /// @param toggle Ctrl was held: add or remove it instead.
    void selectClicked(entt::entity entity, bool toggle);
    /// @brief The editor viewport's icons for this frame (cameras and other entities nothing draws).
    /// @return One per entity of a kind with an icon.
    [[nodiscard]] std::vector<PlacedIcon> placedIcons() const;
    /// @brief The game viewport's width / height, the shape the cameras are seen at (16:9 before it has a size).
    /// @return The aspect ratio.
    [[nodiscard]] float gameAspect() const;
    /// @brief Painting the selected Tilemap with the Tile palette's tool (TilePainter::update()), from the cursor.
    /// @return True if it took the mouse (a press on the map, or a stroke), so it isn't a click.
    bool paint();
    /// @brief Hovering and dragging the gizmo.
    /// @param editorFocused Whether the editor viewport has the keyboard and mouse.
    /// @return True if the gizmo took the mouse this frame (a press on a handle, or a drag), so it isn't a click.
    bool handleGizmo(bool editorFocused);
    /// @brief Ends a drag: one recorded `entity.setTransform` from where it began, if it moved anything.
    void finishGizmoDrag();
    /// @brief Hands this frame's gizmos to the renderer: the transform gizmo (none without a target) and the
    ///        view-axis gizmo in the corner.
    void updateGizmoLines();
    /// @brief The entity the gizmo is on: the last selected one, if it's there and has a transform.
    /// @return It, or nothing.
    [[nodiscard]] std::optional<entt::entity> gizmoTarget() const;
    /// @brief The editor camera as the gizmo sees it this frame.
    /// @return It, or nothing while the editor viewport has no size.
    [[nodiscard]] std::optional<GizmoView> gizmoView() const;
    /// @brief The UI view's frame: the page's size, zooming and panning, the Rect tool and clicks.
    /// @param editorFocused Whether the editor viewport has the keyboard and mouse.
    void tickUiView(bool editorFocused);
    /// @brief The element the Rect tool is on: the last selected one, if it's laid out on the page.
    /// @return It and its parent, or nothing.
    [[nodiscard]] std::optional<std::pair<entt::entity, RectTarget>> rectTarget() const;
    /// @brief Ends a Rect tool drag: one recorded `ui.setRect` from where it began, if it changed anything.
    void finishRectDrag();
    /// @brief Selects the topmost element under a viewport point on the page, or clears the selection.
    /// @param x      Viewport pixels.
    /// @param y      Viewport pixels.
    /// @param toggle Ctrl: add or remove it instead (and keep the selection on a miss).
    void pickUi(float x, float y, bool toggle);
    /// @brief What the editor viewport draws in the UI view: the backdrop, the page, the game UI on it, the
    ///        selection and the Rect tool.
    /// @param width  The editor viewport's width, pixels.
    /// @param height Its height.
    /// @return Quads in the viewport's pixels.
    [[nodiscard]] std::vector<GameUi::UiQuad> uiViewQuads(std::uint32_t width, std::uint32_t height);
    /// @brief Turns the UI view on or off; on, it frames the page at the next tick.
    /// @param enabled On or off.
    void setUiView(bool enabled);
    /// @brief The entity a command's `id` names, or without one the last selected.
    /// @param parameters The command's parameters.
    /// @return The entity; none without an `id` and a selection; InvalidArgument for a malformed ID.
    [[nodiscard]] Result<std::optional<EntityId>> targetOf(const QJsonObject& parameters) const;
    /// @brief Frames an entity with everything under it, or the whole scene. A UI element is framed in the UI view;
    ///        anything else leaves that view. Stops following.
    /// @param target The entity; none: the scene.
    /// @return NotFound when it isn't in the scene or has no transform.
    Result<void> frame(const std::optional<EntityId>& target);
    /// @brief Starts following the entity last clicked in the viewport, selecting it if it isn't the selection.
    void followClicked();
    /// @brief Takes the second press of a double-click in the editor viewport, before the gizmo (which the first click
    ///        put under the cursor) or a click (which would select what's behind) can.
    /// @return True when this frame's press was one.
    bool handleDoubleClick();
    /// @brief Moves the camera as far as the followed entity moved since the last frame. Call after the world's update.
    void followEntity();
    /// @brief Encodes a screenshot that came back from the renderer as m_shot (a PNG, scaled to m_shotMaxSize).
    void takeScreenshot();
    /// @brief A viewport widget's size in pixels; the fixed size when headless.
    /// @param widget The widget.
    /// @return Width and height.
    [[nodiscard]] std::pair<std::uint32_t, std::uint32_t> sizeOf(const QWidget& widget) const;
    /// @brief Whether a viewport can be seen (and so is drawn); always when headless.
    /// @param widget The widget.
    /// @return True if it's drawn.
    [[nodiscard]] bool shown(const QWidget& widget) const;
    /// @brief The cursor in the editor viewport's pixels.
    /// @return x and y.
    [[nodiscard]] std::pair<float, float> cursorPixels() const;
    /// @brief The pointer over the game viewport for its game UI: the left button while the game viewport has focus.
    /// @param width  The game viewport's width in pixels.
    /// @param height Its height.
    /// @return The pointer, with every press and release of the frame in order (they point into a member, valid
    ///         until the next call); not inside without focus.
    [[nodiscard]] GameUi::UiPointerInput gameUiPointer(std::uint32_t width, std::uint32_t height);
    /// @brief The game UI's navigation and text editing while the game viewport has focus: the arrows and the D-pad
    ///        move, Enter and the gamepad's South button submit, Escape and East cancel; typed text, the editing keys
    ///        and Ctrl+A/C/X/V, with the clipboard's text on a paste.
    /// @return This frame's input (its text points into the InputSystem and a member, valid until the next frame);
    ///         none without focus.
    [[nodiscard]] GameUi::UiNavigationInput gameUiNavigation();

    ViewportControllerDeps m_deps;
    DebugTools m_debugTools;     ///< The debug.* and stats.frame commands; applied to the renderer each frame.
    CaptureTools m_captureTools; ///< The capture.* commands (F9, the Render graph dock).
    EntityIcons m_icons;         ///< Which entities get an icon in the editor viewport (registerDefaultIcons()).
    EditorCamera m_camera;
    std::optional<ViewportId> m_editorViewport; ///< In the renderer; unset without one (or without native windows).
    std::optional<ViewportId> m_gameViewport;
    ClickSelection m_clicks;            ///< Steps through the surfaces under repeated clicks.
    std::optional<Input::Vec2> m_press; ///< Where the left button went down (logical pixels), for a click.
    bool m_pressToggle = false;         ///< Ctrl was held at that press.
    bool m_pickToggle = false;          ///< Ctrl was held for the pick in flight.
    /// @brief A click, to notice a second one.
    struct Click
    {
        Input::Vec2 at;       ///< Where (logical pixels).
        double seconds = 0.0; ///< When (m_seconds).
    };
    /// @brief What the editor camera moves along with.
    struct Followed
    {
        EntityId entity; ///< By its saved ID, so Stop, which restores the scene, doesn't end it.
        Math::Vec3 at;   ///< Where it was last frame, world space.
    };
    double m_seconds = 0.0;             ///< Time so far: the sum of the ticks'.
    std::optional<Click> m_lastClick;   ///< The last plain click in the editor viewport.
    std::optional<EntityId> m_clicked;  ///< The nearest entity under it; none: nothing, or its pick isn't back yet.
    bool m_pickPending = false;         ///< A click's pick isn't back yet.
    bool m_followPicked = false;        ///< Double-clicked before it was: follow what it finds.
    std::optional<Followed> m_followed; ///< `viewport.follow`.
    Gizmo m_gizmo;                      ///< The editor viewport's gizmo.
    bool m_drew = false;                ///< drewLastFrame().
    bool m_snap = false;                ///< `viewport.setGizmo {snap}`.
    bool m_view2D = true;               ///< `viewport.set2DView`: a 2D scene seen in the 2D view.
    bool m_scene2D = false;             ///< The scene was 2D last frame (to notice one being entered).
    bool m_frameAfterUpdate = false;    ///< A 2D scene was entered: frame it once the world has updated.
    GizmoHandle m_hover = GizmoHandle::None;       ///< The handle under the cursor this frame.
    std::optional<Math::Vec3> m_axisHover;         ///< The view-axis gizmo's ball under the cursor.
    EntityId m_dragEntity{};                       ///< What the drag moves.
    Math::Transform m_dragFrom{};                  ///< Its local transform when the drag began.
    std::optional<Math::Transform> m_dragLast;     ///< The last local transform the drag previewed.
    bool m_uiView = false;                         ///< `viewport.setUiView`.
    float m_workMilliseconds = 0.0F;               ///< setWorkMilliseconds().
    bool m_frameUi = false;                        ///< Frame the page at the next tick (entered, or its size changed).
    UiPageView m_page;                             ///< How the UI view shows the page.
    EntityId m_pageCanvas{};                       ///< The canvas in the world on the page; none: the game's screen.
    std::vector<GameUi::UiElement> m_pageElements; ///< The UI laid out on the page this frame.
    RectTool m_rectTool;                           ///< The UI view's Rect tool.
    RectHandle m_rectHover = RectHandle::None;     ///< Its handle under the cursor.
    EntityId m_rectEntity{};                       ///< What its drag edits.
    std::optional<GameUi::UiRect> m_rectLast;      ///< The last settings the drag previewed.
    std::vector<GameUi::UiPointerEdge>
        m_gameUiEdges;                    ///< gameUiPointer()'s edges, this frame's left presses and releases.
    std::string m_gameUiClipboard;        ///< gameUiNavigation()'s clipboard text on a paste, this frame.
    std::optional<Input::Vec2> m_uiPress; ///< Where a press that may be a click went down (logical pixels).
    bool m_uiPressToggle = false;         ///< Ctrl was held at it.
    std::uint64_t m_shotSerial = 0;       ///< Screenshots asked for (`viewport.screenshot`).
    std::uint64_t m_shotReady = 0;        ///< The serial m_shot answers; 0: none yet.
    int m_shotMaxSize = 1024;             ///< The asked-for picture's longest side.
    QJsonObject m_shot;                   ///< The last screenshot, as `viewport.screenshotResult` answers.
};
} // namespace Meow2::Editor
