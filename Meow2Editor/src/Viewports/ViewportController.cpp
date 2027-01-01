/// @file
/// @brief ViewportController (ViewportController.h).

#include "Viewports/ViewportController.h"

#include "Commands/CommandSchema.h"
#include "Editing/AudioLines.h"
#include "Editing/ColliderLines.h"
#include "Editing/NavigationCommands.h"
#include "Viewports/AspectFrame.h"
#include "Viewports/PanelPicks.h"
#include "Viewports/QtInputSource.h"

#include <Meow2/Game/GameInput.h>
#include <Meow2/GameUi/UiDraw.h>
#include <Meow2/GameUi/UiRectEdit.h>
#include <Meow2/GameUi/UiWorld.h>
#include <Meow2/Graphics/Renderer/SceneModel.h>
#include <Meow2/Math/Quaternion.h>
#include <Meow2/Scene/Camera.h>
#include <Meow2/Scene/TransformHierarchy.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <QBuffer>
#include <QClipboard>
#include <QGuiApplication>
#include <QImage>
#include <QJsonArray>
#include <QJsonObject>
#include <QStyleHints>
#include <QWidget>
#include <utility>
#include <vector>

namespace Meow2::Editor
{
using namespace Qt::StringLiterals;

namespace
{
/// @brief A widget's size in pixels (Qt sizes are logical; the swapchain needs pixels).
std::pair<std::uint32_t, std::uint32_t> pixelSize(const QWidget& widget)
{
    const double ratio = widget.devicePixelRatioF();
    return {static_cast<std::uint32_t>(std::lround(widget.width() * ratio)),
            static_cast<std::uint32_t>(std::lround(widget.height() * ratio))};
}

/// @brief Whether any of a widget can be seen: shown, and not covered by a tab or a collapsed dock.
bool canBeSeen(const QWidget& widget)
{
    return widget.isVisible() && !widget.visibleRegion().isEmpty();
}

/// @brief A UiRect's settings as `ui.setRect`'s `rect` (and `from`).
QJsonObject rectJson(const GameUi::UiRect& rect)
{
    return {{u"anchorMinX"_s, static_cast<double>(rect.anchorMinX)},
            {u"anchorMinY"_s, static_cast<double>(rect.anchorMinY)},
            {u"anchorMaxX"_s, static_cast<double>(rect.anchorMaxX)},
            {u"anchorMaxY"_s, static_cast<double>(rect.anchorMaxY)},
            {u"pivotX"_s, static_cast<double>(rect.pivotX)},
            {u"pivotY"_s, static_cast<double>(rect.pivotY)},
            {u"x"_s, static_cast<double>(rect.x)},
            {u"y"_s, static_cast<double>(rect.y)},
            {u"width"_s, static_cast<double>(rect.width)},
            {u"height"_s, static_cast<double>(rect.height)}};
}

/// @brief Whether two UiRects have the same settings (within a hair, so float noise from fitting isn't a change).
bool sameRect(const GameUi::UiRect& a, const GameUi::UiRect& b)
{
    constexpr float c_epsilon = 1e-4F;
    const auto same = [](float p, float q)
    {
        return std::abs(p - q) <= c_epsilon;
    };
    return same(a.anchorMinX, b.anchorMinX) && same(a.anchorMinY, b.anchorMinY) && same(a.anchorMaxX, b.anchorMaxX) &&
           same(a.anchorMaxY, b.anchorMaxY) && same(a.pivotX, b.pivotX) && same(a.pivotY, b.pivotY) && same(a.x, b.x) &&
           same(a.y, b.y) && same(a.width, b.width) && same(a.height, b.height);
}
} // namespace

ViewportController::ViewportController(const ViewportControllerDeps& deps)
    : m_deps(deps)
    , m_debugTools({.commands = deps.commands,
                    .settings = deps.settings,
                    .world = deps.world,
                    .renderer = deps.renderer,
                    .log = deps.log})
    , m_captureTools(deps.commands, deps.renderer)
{
    registerDefaultIcons(m_icons); // the camera; other invisible kinds add theirs here
    registerCommands();
    addViewports();
    m_camera.focus(m_deps.world.bounds().center, m_deps.world.bounds().radius);
}

ViewportController::~ViewportController()
{
    for (const auto* name :
         {u"viewport.focus", u"viewport.follow", u"viewport.setCameraMode", u"viewport.setRenderScale",
          u"viewport.info", u"viewport.setGizmo", u"viewport.viewFrom", u"viewport.screenshot",
          u"viewport.screenshotResult", u"viewport.set2DView", u"viewport.setUiView", u"viewport.setUpscaling",
          u"viewport.setAspectRatio", u"viewport.setAntiAliasing"})
    {
        m_deps.commands.remove(QStringView{name});
    }
}

QJsonObject ViewportController::describeAntiAliasing() const
{
    const auto text = [this](bool game)
    {
        const std::string_view name = Renderer::antiAliasingName(antiAliasing(game));
        return QString::fromUtf8(name.data(), static_cast<qsizetype>(name.size()));
    };
    return {{u"game"_s, text(true)},
            {u"editor"_s, text(false)},
            {u"replacedByUpscaling"_s, upscaling().method != Renderer::UpscalingMethod::Off}}; // the game view's
}

Renderer::AntiAliasing ViewportController::antiAliasing(bool game) const
{
    const char* const key = game ? c_gameAntiAliasingKey : c_viewAntiAliasingKey;
    return Renderer::parseAntiAliasing(m_deps.settings.value(QString::fromLatin1(key)).toString().toStdString())
        .value_or(Renderer::AntiAliasing::Off);
}

QJsonObject ViewportController::describeUpscaling() const
{
    const Renderer::UpscalingSettings settings = upscaling();
    const std::string running = m_deps.renderer != nullptr && m_gameViewport
                                    ? m_deps.renderer->upscalerRunning(*m_gameViewport)
                                    : std::string{};
    const auto text = [](std::string_view name)
    {
        return QString::fromUtf8(name.data(), static_cast<qsizetype>(name.size()));
    };
    return {{u"method"_s, text(Renderer::upscalingMethodName(settings.method))},
            {u"quality"_s, text(Renderer::upscalingQualityName(settings.quality))},
            {u"sharpness"_s, static_cast<double>(std::lround(settings.sharpness * 100.0F))},
            {u"running"_s, text(running)}}; // what the last frame really used
}

QString ViewportController::aspectRatio() const
{
    return m_deps.settings.value(QString::fromLatin1(c_gameAspectRatioKey)).toString();
}

int ViewportController::renderScalePercent() const
{
    return static_cast<int>(m_deps.settings.intValue(QString::fromLatin1(c_gameRenderScaleKey)));
}

Renderer::UpscalingSettings ViewportController::upscaling() const
{
    const auto choice = [this](const char* key)
    {
        return m_deps.settings.value(QString::fromLatin1(key)).toString().toStdString();
    };
    return {
        .method = Renderer::parseUpscalingMethod(choice(c_gameUpscalingKey)).value_or(Renderer::UpscalingMethod::Off),
        .quality = Renderer::parseUpscalingQuality(choice(c_gameUpscalingQualityKey))
                       .value_or(Renderer::UpscalingQuality::Quality),
        .sharpness =
            static_cast<float>(m_deps.settings.intValue(QString::fromLatin1(c_gameUpscalingSharpnessKey))) / 100.0F};
}

std::pair<std::uint32_t, std::uint32_t> ViewportController::sizeOf(const QWidget& widget) const
{
    return m_deps.headlessSize ? *m_deps.headlessSize : pixelSize(widget);
}

bool ViewportController::shown(const QWidget& widget) const
{
    return m_deps.headlessSize.has_value() || canBeSeen(widget);
}

void ViewportController::addViewports()
{
    if (m_deps.renderer == nullptr)
    {
        return;
    }
    const auto add = [this](ViewportWidget& widget, const char* name) -> std::optional<ViewportId>
    {
        if (m_deps.headlessSize)
        {
            // No windows to draw into: a texture each, read back only for screenshots.
            const auto [width, height] = *m_deps.headlessSize;
            Result<ViewportId> viewport = m_deps.renderer->addOffscreenViewport(width, height, name);
            if (!viewport)
            {
                MEOW2_LOG_ERROR(m_deps.log, "The {} viewport can't draw: {}", name, viewport.error());
                return std::nullopt;
            }
            return *viewport;
        }
        const Platform::NativeWindowHandle handle = widget.nativeHandle();
        if (handle.type == Platform::NativeWindowType::None)
        {
            return std::nullopt; // the offscreen platform: nothing to draw into
        }
        const auto [width, height] = sizeOf(widget);
        Result<ViewportId> viewport = m_deps.renderer->addWindowViewport(handle, width, height, name);
        if (!viewport)
        {
            MEOW2_LOG_ERROR(m_deps.log, "The {} viewport can't draw: {}", name, viewport.error());
            return std::nullopt;
        }
        return *viewport;
    };
    m_editorViewport = add(m_deps.editorViewport, "Editor");
    m_gameViewport = add(m_deps.gameViewport, "Game");
    if (m_editorViewport)
    {
        m_deps.renderer->setOutline(*m_editorViewport, true); // the game view shows the game, without editor marks
        m_deps.renderer->setCameraEffects(*m_editorViewport, false); // nor through the game's lens
        m_deps.renderer->setDebugViewport(*m_editorViewport);        // and the debug tools are for the editor view only
    }
    if (m_gameViewport)
    {
        // The game view moves parallax layers with its camera; the editor view keeps them where they were placed.
        m_deps.renderer->setParallax(*m_gameViewport, true);
    }
}

namespace
{
/// @brief How far the mouse may move between press and release, or between two clicks, and still be in one place
///        (logical pixels).
constexpr float c_clickSlop = 4.0F;
} // namespace

void ViewportController::handleClicks()
{
    using Input::Key;
    using Input::MouseButton;
    const Input::InputSystem& input = m_deps.input;
    const bool alt = input.isDown(Key::LeftAlt) || input.isDown(Key::RightAlt);
    if (input.wasPressed(MouseButton::Left) && !alt)
    {
        m_press = input.mousePosition();
        m_pressToggle = input.isDown(Key::LeftCtrl) || input.isDown(Key::RightCtrl);
    }
    if (!m_press || !input.wasReleased(MouseButton::Left))
    {
        return;
    }
    // A click, not a drag: released within a few pixels of where it went down.
    const Input::Vec2 at = input.mousePosition();
    const Input::Vec2 from = *std::exchange(m_press, std::nullopt);
    if (std::abs(at.x - from.x) > c_clickSlop || std::abs(at.y - from.y) > c_clickSlop)
    {
        return;
    }
    m_lastClick = m_pressToggle ? std::nullopt : std::optional{Click{.at = at, .seconds = m_seconds}};
    m_clicked.reset();
    m_pickPending = false;
    m_followPicked = false;
    // Qt's positions are logical; the viewport's pixels are scaled by the display.
    const double ratio = m_deps.editorViewport.devicePixelRatioF();
    // An icon first (a camera): those entities have no mesh, so the GPU pick can't find them.
    if (const std::optional<GizmoView> view = gizmoView())
    {
        const std::vector<PlacedIcon> icons = placedIcons();
        if (const std::optional<entt::entity> hit =
                pickIcon(*view, icons, static_cast<float>(static_cast<double>(at.x) * ratio),
                         static_cast<float>(static_cast<double>(at.y) * ratio)))
        {
            selectClicked(*hit, m_pressToggle);
            m_clicked = m_deps.world.scene().idOf(*hit);
            return;
        }
    }
    if (m_deps.renderer == nullptr || !m_editorViewport)
    {
        return;
    }
    const auto pixel = [ratio](float logical)
    {
        return static_cast<std::uint32_t>(std::max(0L, std::lround(static_cast<double>(logical) * ratio)));
    };
    m_deps.renderer->requestPick(*m_editorViewport, pixel(at.x), pixel(at.y));
    m_pickToggle = m_pressToggle;
    m_pickPending = true;
}

void ViewportController::applyPick(const PickResult& result)
{
    std::vector<entt::entity> entities;
    entities.reserve(result.hits.size());
    for (const PickHit& hit : result.hits)
    {
        // A sprite's hit names its entity (a tile, its Tilemap's); a mesh's, its GPU instance slot.
        entities.push_back(hit.sprite != 0 ? static_cast<entt::entity>(hit.instance)
                                           : m_deps.world.instanceEntity(hit.instance));
    }
    if (const auto [width, height] = sizeOf(m_deps.editorViewport); width > 0 && height > 0)
    {
        entities = withPanels(m_deps.world.scene(),
                              {.camera = m_camera.transform(),
                               .lens = m_camera.lens(),
                               .width = static_cast<float>(width),
                               .height = static_cast<float>(height)},
                              result, entities);
    }
    const std::vector<EntityId> hits = ClickSelection::resolve(m_deps.world.scene(), entities);
    m_clicked = hits.empty() ? std::nullopt : std::optional{hits.front()};
    m_pickPending = false;
    const std::vector<EntityId> current = m_deps.sceneEditor.selection();
    const std::vector<EntityId> next = m_clicks.click(current, hits, result.x, result.y, m_pickToggle);
    if (next == current)
    {
        return;
    }
    QJsonArray ids;
    for (const EntityId id : next)
    {
        ids.append(QString::fromStdString(id.uuid().toString()));
    }
    if (const Result<QJsonValue> set = m_deps.commands.execute(u"selection.set", {{u"ids"_s, ids}}); !set)
    {
        MEOW2_LOG_WARN(m_deps.log, "selection.set: {}", set.error());
    }
}

void ViewportController::selectClicked(entt::entity entity, bool toggle)
{
    const EntityId id = m_deps.world.scene().idOf(entity);
    std::vector<EntityId> next = m_deps.sceneEditor.selection();
    if (!toggle)
    {
        next = {id};
    }
    else if (const auto found = std::ranges::find(next, id); found != next.end())
    {
        next.erase(found); // Ctrl + click on a selected camera takes it out, as with meshes
    }
    else
    {
        next.push_back(id);
    }
    QJsonArray ids;
    for (const EntityId selected : next)
    {
        ids.append(QString::fromStdString(selected.uuid().toString()));
    }
    if (const Result<QJsonValue> set = m_deps.commands.execute(u"selection.set", {{u"ids"_s, ids}}); !set)
    {
        MEOW2_LOG_WARN(m_deps.log, "selection.set: {}", set.error());
    }
}

std::vector<PlacedIcon> ViewportController::placedIcons() const
{
    return m_icons.collect(m_deps.world.scene(), m_deps.sceneEditor.selection(), {.aspect = gameAspect()});
}

float ViewportController::gameAspect() const
{
    const auto [width, height] = sizeOf(m_deps.gameViewport);
    return width > 0 && height > 0 ? static_cast<float>(width) / static_cast<float>(height) : 16.0F / 9.0F;
}
std::pair<float, float> ViewportController::cursorPixels() const
{
    // Qt's positions are logical; the viewport's pixels are scaled by the display.
    const auto ratio = static_cast<float>(m_deps.editorViewport.devicePixelRatioF());
    const Input::Vec2 at = m_deps.input.mousePosition();
    return {at.x * ratio, at.y * ratio};
}

GameUi::UiPointerInput ViewportController::gameUiPointer(std::uint32_t width, std::uint32_t height)
{
    m_gameUiEdges.clear();
    if (m_deps.inputSource.activeViewport() != &m_deps.gameViewport)
    {
        return {};
    }
    return Game::uiPointerInput(m_deps.input, static_cast<float>(m_deps.gameViewport.devicePixelRatioF()), width,
                                height, m_gameUiEdges);
}

GameUi::UiNavigationInput ViewportController::gameUiNavigation()
{
    if (m_deps.inputSource.activeViewport() != &m_deps.gameViewport)
    {
        return {};
    }
    m_gameUiClipboard =
        Game::uiPasteRequested(m_deps.input) ? QGuiApplication::clipboard()->text().toStdString() : std::string{};
    return Game::uiNavigationInput(m_deps.input, m_gameUiClipboard);
}

std::optional<entt::entity> ViewportController::gizmoTarget() const
{
    const std::vector<EntityId> selection = m_deps.sceneEditor.selection();
    if (selection.empty())
    {
        return std::nullopt;
    }
    const Scene::Scene& scene = m_deps.world.scene();
    const std::optional<entt::entity> entity = scene.find(selection.back());
    if (!entity || !scene.registry().all_of<Scene::LocalTransform, Scene::WorldTransform>(*entity))
    {
        return std::nullopt;
    }
    return entity;
}

std::optional<GizmoView> ViewportController::gizmoView() const
{
    const auto [width, height] = sizeOf(m_deps.editorViewport);
    if (width == 0 || height == 0)
    {
        return std::nullopt;
    }
    const float aspect = static_cast<float>(width) / static_cast<float>(height);
    return GizmoView{.matrices = Math::cameraMatrices(m_camera.transform(), m_camera.lens(), aspect),
                     .viewport = {.width = static_cast<float>(width), .height = static_cast<float>(height)}};
}

namespace
{
/// @brief An entity's world transform, from its world matrix.
std::optional<Math::Transform> worldTransformOf(const Scene::Scene& scene, entt::entity entity)
{
    return Math::fromMatrix(Math::load(scene.registry().get<Scene::WorldTransform>(entity).matrix));
}

/// @brief The local transform that puts an entity at a world transform: through its parent's world matrix
///        (local = world × parent⁻¹, row vectors); exact unless the parent's scale is non-uniform and rotated.
std::optional<Math::Transform> localFromWorld(const Scene::Scene& scene, entt::entity entity,
                                              const Math::Transform& world)
{
    const auto& registry = scene.registry();
    const auto* parent = registry.try_get<Scene::Parent>(entity);
    if (parent == nullptr || parent->entity == entt::null || !registry.valid(parent->entity) ||
        !registry.all_of<Scene::WorldTransform>(parent->entity))
    {
        return world;
    }
    const DirectX::XMMATRIX parentWorld = Math::load(registry.get<Scene::WorldTransform>(parent->entity).matrix);
    DirectX::XMVECTOR determinant;
    const DirectX::XMMATRIX inverse = DirectX::XMMatrixInverse(&determinant, parentWorld);
    if (std::abs(DirectX::XMVectorGetX(determinant)) < 1e-12F)
    {
        return std::nullopt; // a parent scaled to nothing: no local transform can undo it
    }
    return Math::fromMatrix(DirectX::XMMatrixMultiply(Math::toMatrix(world), inverse));
}

/// @brief The sides the camera can view from (viewport.viewFrom), and the direction each stands for.
constexpr std::array<std::pair<const char16_t*, Math::Vec3>, 6> c_sides{{{u"+x", {1.0F, 0.0F, 0.0F}},
                                                                         {u"-x", {-1.0F, 0.0F, 0.0F}},
                                                                         {u"+y", {0.0F, 1.0F, 0.0F}},
                                                                         {u"-y", {0.0F, -1.0F, 0.0F}},
                                                                         {u"+z", {0.0F, 0.0F, 1.0F}},
                                                                         {u"-z", {0.0F, 0.0F, -1.0F}}}};

/// @brief A side's name for a direction from the view-axis gizmo.
QString sideName(const Math::Vec3& direction)
{
    for (const auto& [name, side] : c_sides)
    {
        if (direction.x * side.x + direction.y * side.y + direction.z * side.z > 0.999F)
        {
            return QString::fromUtf16(name);
        }
    }
    return u"+z"_s;
}

/// @brief A transform as `entity.setTransform` takes it.
QJsonObject transformJson(const Math::Transform& transform)
{
    const auto d = [](float value)
    {
        return static_cast<double>(value);
    };
    return {{u"position"_s, QJsonArray{d(transform.position.x), d(transform.position.y), d(transform.position.z)}},
            {u"rotation"_s, QJsonArray{d(transform.rotation.x), d(transform.rotation.y), d(transform.rotation.z),
                                       d(transform.rotation.w)}},
            {u"scale"_s, QJsonArray{d(transform.scale.x), d(transform.scale.y), d(transform.scale.z)}}};
}
} // namespace

bool ViewportController::paint()
{
    using Input::Key;
    using Input::MouseButton;
    const Input::InputSystem& input = m_deps.input;
    PaintInput paintInput{.pressed = input.wasPressed(MouseButton::Left),
                          .down = input.isDown(MouseButton::Left),
                          .ctrl = input.isDown(Key::LeftCtrl) || input.isDown(Key::RightCtrl)};
    if (const std::optional<GizmoView> view = gizmoView())
    {
        const auto [x, y] = cursorPixels();
        paintInput.ray = Math::rayFromScreen(x, y, view->matrices, view->viewport);
    }
    return m_deps.tilePainter->update(paintInput);
}

bool ViewportController::handleGizmo(bool editorFocused)
{
    using Input::Key;
    using Input::MouseButton;
    const Input::InputSystem& input = m_deps.input;
    m_hover = GizmoHandle::None;
    if (m_gizmo.dragged() != GizmoHandle::None)
    {
        const std::optional<entt::entity> target = m_deps.world.scene().find(m_dragEntity);
        const std::optional<GizmoView> view = gizmoView();
        if (!editorFocused || !input.isDown(MouseButton::Left) || !target || !view)
        {
            // Released without moving anything: a click on the selected entity, maybe the first of a double-click.
            if (editorFocused && target && !m_dragLast && input.wasReleased(MouseButton::Left))
            {
                m_lastClick = Click{.at = input.mousePosition(), .seconds = m_seconds};
                m_clicked = m_dragEntity;
                m_pickPending = false;
                m_followPicked = false;
            }
            finishGizmoDrag(); // released, focus lost, or the entity went away (an undo, an agent)
            return true;
        }
        const bool ctrl = input.isDown(Key::LeftCtrl) || input.isDown(Key::RightCtrl);
        const GizmoSnap snap{.enabled = m_snap || ctrl,
                             .translate =
                                 static_cast<float>(m_deps.settings.intValue(u"editor.snap.translate"_s)) / 100.0F,
                             .angleDegrees = static_cast<float>(m_deps.settings.intValue(u"editor.snap.angle"_s)),
                             .scale = static_cast<float>(m_deps.settings.intValue(u"editor.snap.scale"_s)) / 100.0F};
        const auto [x, y] = cursorPixels();
        if (const std::optional<Math::Transform> world = m_gizmo.drag(*view, x, y, snap))
        {
            const std::optional<Math::Transform> local = localFromWorld(m_deps.world.scene(), *target, *world);
            if (local && (!m_dragLast || !Math::nearlyEqual(*local, *m_dragLast)))
            {
                QJsonObject parameters = transformJson(*local);
                parameters.insert(u"id", QString::fromStdString(m_dragEntity.uuid().toString()));
                parameters.insert(u"preview", true);
                if (const Result<QJsonValue> set = m_deps.commands.execute(u"entity.setTransform", parameters); !set)
                {
                    MEOW2_LOG_WARN(m_deps.log, "entity.setTransform: {}", set.error());
                }
                m_dragLast = local;
            }
        }
        return true;
    }
    m_axisHover.reset();
    if (!editorFocused)
    {
        return false;
    }
    // The view-axis gizmo in the corner first: a click on one of its balls turns the camera (not in 2D: there's no
    // turning a 2D view, so it isn't shown).
    m_axisHover.reset();
    if (const std::optional<GizmoView> corner = m_camera.is2D() ? std::nullopt : gizmoView())
    {
        const auto [cornerX, cornerY] = cursorPixels();
        m_axisHover = ViewAxes::hitTest(*corner, cornerX, cornerY);
        if (m_axisHover && input.wasPressed(MouseButton::Left))
        {
            if (const Result<QJsonValue> turned =
                    m_deps.commands.execute(u"viewport.viewFrom", {{u"side"_s, sideName(*m_axisHover)}});
                !turned)
            {
                MEOW2_LOG_WARN(m_deps.log, "viewport.viewFrom: {}", turned.error());
            }
            return true;
        }
    }
    const std::optional<entt::entity> target = gizmoTarget();
    const std::optional<GizmoView> view = gizmoView();
    if (!target || !view)
    {
        return false;
    }
    const std::optional<Math::Transform> world = worldTransformOf(m_deps.world.scene(), *target);
    if (!world)
    {
        return false;
    }
    const auto [x, y] = cursorPixels();
    m_hover = m_gizmo.hitTest(*view, *world, x, y);
    const bool alt = input.isDown(Key::LeftAlt) || input.isDown(Key::RightAlt);
    if (m_hover == GizmoHandle::None || alt || !input.wasPressed(MouseButton::Left) ||
        !m_gizmo.beginDrag(*view, *world, m_hover, x, y))
    {
        return false;
    }
    const Scene::Scene& scene = m_deps.world.scene();
    m_dragEntity = scene.idOf(*target);
    m_dragFrom = scene.registry().get<Scene::LocalTransform>(*target).value;
    m_dragLast.reset();
    return true;
}

void ViewportController::finishGizmoDrag()
{
    m_gizmo.endDrag();
    if (!m_dragLast || Math::nearlyEqual(*m_dragLast, m_dragFrom) || !m_deps.world.scene().find(m_dragEntity))
    {
        return; // nothing moved, or nothing left to move
    }
    QJsonObject parameters = transformJson(*m_dragLast);
    parameters.insert(u"id", QString::fromStdString(m_dragEntity.uuid().toString()));
    parameters.insert(u"from", transformJson(m_dragFrom));
    if (const Result<QJsonValue> set = m_deps.commands.execute(u"entity.setTransform", parameters); !set)
    {
        MEOW2_LOG_WARN(m_deps.log, "entity.setTransform: {}", set.error());
    }
    m_dragLast.reset();
}

void ViewportController::updateGizmoLines()
{
    if (m_deps.renderer == nullptr || !m_editorViewport)
    {
        return;
    }
    if (m_uiView)
    {
        m_deps.renderer->setOverlay(*m_editorViewport, {}); // the page covers the scene: no gizmo or icons over it
        return;
    }
    const std::optional<entt::entity> target =
        m_gizmo.dragged() != GizmoHandle::None ? m_deps.world.scene().find(m_dragEntity) : gizmoTarget();
    const std::optional<GizmoView> view = gizmoView();
    std::optional<Math::Transform> world;
    if (target && view)
    {
        world = worldTransformOf(m_deps.world.scene(), *target);
    }
    const GizmoHandle highlight = m_gizmo.dragged() != GizmoHandle::None ? m_gizmo.dragged() : m_hover;
    ViewportOverlay overlay;
    if (view)
    {
        // The navigation mesh first: it covers the ground, so everything else goes over it.
        if (m_deps.navigation != nullptr)
        {
            NavigationShapes navigation = m_deps.navigation->shapes(m_camera.transform().position);
            overlay.lines = std::move(navigation.lines);
            overlay.triangles = std::move(navigation.triangles);
        }
        // Icons for what nothing draws (cameras), so it isn't invisible; before the gizmo, which draws over them.
        GizmoShapes icons = iconShapes(*view, placedIcons());
        overlay.lines.insert(overlay.lines.end(), icons.lines.begin(), icons.lines.end());
        overlay.triangles.insert(overlay.triangles.end(), icons.triangles.begin(), icons.triangles.end());
        // The selection's colliders, under the gizmo too.
        std::vector<entt::entity> selected;
        for (const EntityId& id : m_deps.sceneEditor.selection())
        {
            if (const std::optional<entt::entity> entity = m_deps.world.scene().find(id))
            {
                selected.push_back(*entity);
            }
        }
        const Scene::Scene& scene = m_deps.world.scene();
        std::vector<Renderer::DebugLine> colliders =
            colliderLines(scene, selected, m_deps.world.collisionMeshes(),
                          [&scene](entt::entity entity) -> std::optional<AssetId>
                          {
                              const auto* mesh = scene.registry().try_get<Renderer::MeshRenderer>(entity);
                              return mesh != nullptr ? std::optional<AssetId>{mesh->mesh} : std::nullopt;
                          });
        overlay.lines.insert(overlay.lines.end(), colliders.begin(), colliders.end());
        // And the selected sounds' ranges.
        const std::vector<Renderer::DebugLine> ranges = audioLines(scene, selected);
        overlay.lines.insert(overlay.lines.end(), ranges.begin(), ranges.end());
    }
    // Painting a Tilemap: its outline and the hovered cell instead of the gizmo (which doesn't take the mouse then).
    const bool painting = m_deps.tilePainter != nullptr && m_deps.tilePainter->target().has_value();
    if (painting)
    {
        const std::vector<Renderer::DebugLine> paintLines = m_deps.tilePainter->lines();
        overlay.lines.insert(overlay.lines.end(), paintLines.begin(), paintLines.end());
    }
    if (world && !painting)
    {
        GizmoShapes shapes = m_gizmo.shapes(*view, *world, highlight);
        overlay.lines.insert(overlay.lines.end(), shapes.lines.begin(), shapes.lines.end());
        overlay.triangles.insert(overlay.triangles.end(), shapes.triangles.begin(), shapes.triangles.end());
    }
    if (view && !m_camera.is2D())
    {
        GizmoShapes axes = ViewAxes::shapes(*view, m_axisHover);
        overlay.screenLines = std::move(axes.lines);
        overlay.screenTriangles = std::move(axes.triangles);
    }
    m_deps.renderer->setOverlay(*m_editorViewport, std::move(overlay));
}

Result<std::optional<EntityId>> ViewportController::targetOf(const QJsonObject& parameters) const
{
    if (!parameters.contains(u"id"))
    {
        const std::vector<EntityId> selection = m_deps.sceneEditor.selection();
        return selection.empty() ? std::nullopt : std::optional{selection.back()};
    }
    const Result<Uuid> uuid = Uuid::parse(parameters.value(u"id").toString().toStdString());
    if (!uuid)
    {
        return fail(ErrorCode::InvalidArgument, "id: " + uuid.error().message);
    }
    const Result<EntityId> id = EntityId::fromUuid(*uuid);
    if (!id)
    {
        return fail(ErrorCode::InvalidArgument, "id: " + id.error().message);
    }
    return std::optional{*id};
}

Result<void> ViewportController::frame(const std::optional<EntityId>& target)
{
    const Scene::Scene& scene = m_deps.world.scene();
    const std::optional<entt::entity> entity = target ? scene.find(*target) : std::nullopt;
    // A canvas in the world is a thing in the scene; its elements are edited on its page.
    if (entity && scene.registry().any_of<GameUi::UiRect, GameUi::UiCanvas>(*entity) &&
        !GameUi::worldPanel(scene, *entity))
    {
        setUiView(true);
        m_frameUi = true;
        return {};
    }
    setUiView(false);
    Math::Sphere bounds = m_deps.world.bounds();
    if (target)
    {
        const std::optional<Math::Sphere> around = entity ? m_deps.world.boundsOf(*entity) : std::nullopt;
        if (!around)
        {
            return fail(ErrorCode::NotFound, "no entity with a transform has that ID");
        }
        bounds = *around;
    }
    m_followed.reset();
    // The orbit stands far enough back for the whole sphere to fit the view (EditorCamera::focus).
    m_camera.focus(bounds.center, bounds.radius);
    return {};
}

void ViewportController::followClicked()
{
    if (!m_clicked)
    {
        return;
    }
    const QString id = QString::fromStdString(m_clicked->uuid().toString());
    const auto run = [this](const QString& command, const QJsonObject& parameters)
    {
        if (const Result<QJsonValue> ran = m_deps.commands.execute(command, parameters); !ran)
        {
            MEOW2_LOG_WARN(m_deps.log, "{}: {}", command.toStdString(), ran.error());
        }
    };
    // The first click may have selected something behind it (it steps on when clicked at the same spot again).
    if (m_deps.sceneEditor.selection() != std::vector<EntityId>{*m_clicked})
    {
        run(u"selection.set"_s, {{u"ids"_s, QJsonArray{id}}});
    }
    run(u"viewport.follow"_s, {{u"id"_s, id}});
}

bool ViewportController::handleDoubleClick()
{
    using Input::Key;
    const Input::InputSystem& input = m_deps.input;
    if (!m_lastClick || !input.wasPressed(Input::MouseButton::Left))
    {
        return false;
    }
    const Click first = *std::exchange(m_lastClick, std::nullopt);
    const Input::Vec2 at = input.mousePosition();
    const bool modified = input.isDown(Key::LeftAlt) || input.isDown(Key::RightAlt) || input.isDown(Key::LeftCtrl) ||
                          input.isDown(Key::RightCtrl);
    if (modified || std::abs(at.x - first.at.x) > c_clickSlop || std::abs(at.y - first.at.y) > c_clickSlop ||
        (m_seconds - first.seconds) * 1000.0 >
            static_cast<double>(QGuiApplication::styleHints()->mouseDoubleClickInterval()))
    {
        return false;
    }
    if (m_pickPending)
    {
        m_followPicked = true; // the GPU hasn't said yet what the first click hit
    }
    else
    {
        followClicked();
    }
    return true;
}

void ViewportController::followEntity()
{
    if (!m_followed)
    {
        return;
    }
    const Scene::Scene& scene = m_deps.world.scene();
    const std::optional<entt::entity> entity = scene.find(m_followed->entity);
    const auto* world = entity ? scene.registry().try_get<Scene::WorldTransform>(*entity) : nullptr;
    if (world == nullptr)
    {
        m_followed.reset(); // deleted, or another scene was opened
        return;
    }
    const Math::Vec3 at{world->matrix._41, world->matrix._42, world->matrix._43};
    if (!std::isfinite(at.x) || !std::isfinite(at.y) || !std::isfinite(at.z))
    {
        return; // a script's mistake mustn't lose the camera for good
    }
    m_camera.shift({at.x - m_followed->at.x, at.y - m_followed->at.y, at.z - m_followed->at.z});
    m_followed->at = at;
}

void ViewportController::setUiView(bool enabled)
{
    if (enabled)
    {
        m_followed.reset(); // the scene isn't shown
    }
    if (m_gizmo.dragged() != GizmoHandle::None)
    {
        finishGizmoDrag(); // a drag in progress keeps what it did, as one step
    }
    if (m_rectTool.dragged() != RectHandle::None)
    {
        finishRectDrag();
    }
    m_frameUi = enabled && !m_uiView; // entering: frame the page
    m_uiView = enabled;
    m_uiPress.reset();
    m_rectHover = RectHandle::None;
    if (!enabled && m_deps.renderer != nullptr && m_editorViewport)
    {
        m_deps.renderer->setUi(*m_editorViewport, {}); // back to the scene, without the page over it
    }
}

std::optional<std::pair<entt::entity, RectTarget>> ViewportController::rectTarget() const
{
    const std::vector<EntityId> selection = m_deps.sceneEditor.selection();
    if (selection.empty())
    {
        return std::nullopt;
    }
    const Scene::Scene& scene = m_deps.world.scene();
    const std::optional<entt::entity> entity = scene.find(selection.back());
    if (!entity || !scene.registry().all_of<GameUi::UiRect>(*entity))
    {
        return std::nullopt;
    }
    const std::optional<GameUi::UiParentInfo> parent =
        GameUi::uiParentOf(scene, m_pageElements, *entity, m_page.pageHeight);
    if (!parent)
    {
        return std::nullopt; // a canvas, or not laid out on the page (no canvas above it)
    }
    return std::pair{*entity, RectTarget{.rect = scene.registry().get<GameUi::UiRect>(*entity),
                                         .parent = parent->rect,
                                         .scale = parent->scale,
                                         .placedByGroup = parent->placedByGroup}};
}

void ViewportController::finishRectDrag()
{
    const GameUi::UiRect from = m_rectTool.dragStart();
    m_rectTool.endDrag();
    const std::optional<GameUi::UiRect> last = std::exchange(m_rectLast, std::nullopt);
    if (!last || sameRect(*last, from) || !m_deps.world.scene().find(m_rectEntity))
    {
        return; // nothing changed, or nothing left to change
    }
    const QJsonObject parameters{{u"id"_s, QString::fromStdString(m_rectEntity.uuid().toString())},
                                 {u"rect"_s, rectJson(*last)},
                                 {u"from"_s, rectJson(from)}};
    if (const Result<QJsonValue> set = m_deps.commands.execute(u"ui.setRect", parameters); !set)
    {
        MEOW2_LOG_WARN(m_deps.log, "ui.setRect: {}", set.error());
    }
}

void ViewportController::pickUi(float x, float y, bool toggle)
{
    const auto [pageX, pageY] = viewportToPage(m_page, x, y);
    const entt::entity hit = GameUi::elementAt(m_pageElements, pageX, pageY);
    if (hit != entt::null && m_deps.world.scene().registry().valid(hit))
    {
        selectClicked(hit, toggle);
        return;
    }
    if (toggle)
    {
        return; // Ctrl + click on nothing keeps the selection
    }
    if (const Result<QJsonValue> set = m_deps.commands.execute(u"selection.set", {{u"ids"_s, QJsonArray{}}}); !set)
    {
        MEOW2_LOG_WARN(m_deps.log, "selection.set: {}", set.error());
    }
}

entt::entity ViewportController::pageCanvas()
{
    const Scene::Scene& scene = m_deps.world.scene();
    const std::vector<EntityId> selection = m_deps.sceneEditor.selection();
    if (!selection.empty())
    {
        const std::optional<entt::entity> entity = scene.find(selection.back());
        const entt::entity canvas = entity ? GameUi::canvasOf(scene, *entity) : entt::entity{entt::null};
        if (canvas != entt::null)
        {
            m_pageCanvas = GameUi::worldPanel(scene, canvas) ? scene.idOf(canvas) : EntityId{};
        }
    }
    const std::optional<entt::entity> shown = scene.find(m_pageCanvas);
    return shown && GameUi::worldPanel(scene, *shown) ? *shown : entt::entity{entt::null};
}

void ViewportController::tickUiView(bool editorFocused)
{
    using Input::Key;
    using Input::MouseButton;
    const Input::InputSystem& input = m_deps.input;
    // The page is the game's screen: the game viewport's size, or a common one when there's none to copy.
    float pageWidth = 1920.0F;
    float pageHeight = 1080.0F;
    if (const auto [gameWidth, gameHeight] = sizeOf(m_deps.gameViewport);
        gameWidth > 0 && gameHeight > 0 && shown(m_deps.gameViewport))
    {
        pageWidth = static_cast<float>(gameWidth);
        pageHeight = static_cast<float>(gameHeight);
    }
    else if (const auto ratio = static_cast<float>(parseAspectRatio(aspectRatio())); ratio > 0.0F)
    {
        // The game view is behind another tab: a common screen of the shape chosen for it, 1080 on its short side.
        pageWidth = std::round(1080.0F * std::max(ratio, 1.0F));
        pageHeight = std::round(1080.0F / std::min(ratio, 1.0F));
    }
    m_deps.sceneEditor.setUiScreenSize(pageWidth, pageHeight); // ui.anchorPreset lays out on the same page
    if (const std::optional<GameUi::UiPanel> panel = GameUi::worldPanel(m_deps.world.scene(), pageCanvas()))
    {
        const Math::Vec2 page = GameUi::panelPage(*panel);
        pageWidth = page.x;
        pageHeight = page.y;
    }
    if (pageWidth != m_page.pageWidth || pageHeight != m_page.pageHeight)
    {
        m_page.pageWidth = pageWidth;
        m_page.pageHeight = pageHeight;
        m_frameUi = true;
    }
    const auto [viewportWidth, viewportHeight] = sizeOf(m_deps.editorViewport);
    if (m_frameUi && viewportWidth > 0 && viewportHeight > 0)
    {
        m_page = framePage(m_page, static_cast<float>(viewportWidth), static_cast<float>(viewportHeight));
        m_frameUi = false;
    }
    m_rectHover = RectHandle::None;
    const auto [x, y] = cursorPixels();
    const bool ctrl = input.isDown(Key::LeftCtrl) || input.isDown(Key::RightCtrl);
    const bool alt = input.isDown(Key::LeftAlt) || input.isDown(Key::RightAlt);
    const bool shift = input.isDown(Key::LeftShift) || input.isDown(Key::RightShift);

    if (m_rectTool.dragged() != RectHandle::None)
    {
        if (!editorFocused || !input.isDown(MouseButton::Left) || !m_deps.world.scene().find(m_rectEntity))
        {
            // Released (or focus lost, or the element went away). A press inside that didn't move it is a click:
            // it selects what's under the cursor, so an element inside the selected one can be picked.
            const bool click = m_rectTool.dragged() == RectHandle::Move && !m_rectLast && m_uiPress &&
                               input.wasReleased(MouseButton::Left);
            finishRectDrag();
            if (click)
            {
                pickUi(x, y, m_uiPressToggle);
            }
            m_uiPress.reset();
            return;
        }
        const std::optional<GameUi::UiRect> rect =
            m_rectTool.drag(m_page, x, y, {.snap = ctrl, .symmetric = alt, .keepAspect = shift});
        const Input::Vec2 at = input.mousePosition();
        const bool moved = !m_uiPress || std::abs(at.x - m_uiPress->x) > c_clickSlop ||
                           std::abs(at.y - m_uiPress->y) > c_clickSlop || m_rectLast.has_value();
        if (rect && moved && (!m_rectLast || !sameRect(*rect, *m_rectLast)) && !sameRect(*rect, m_rectTool.dragStart()))
        {
            const QJsonObject parameters{{u"id"_s, QString::fromStdString(m_rectEntity.uuid().toString())},
                                         {u"rect"_s, rectJson(*rect)},
                                         {u"preview"_s, true}};
            if (const Result<QJsonValue> set = m_deps.commands.execute(u"ui.setRect", parameters); !set)
            {
                MEOW2_LOG_WARN(m_deps.log, "ui.setRect: {}", set.error());
            }
            m_rectLast = rect;
        }
        return;
    }
    if (!editorFocused)
    {
        m_uiPress.reset();
        return;
    }
    // Zoom about the cursor; pan with the middle or right button, or Alt and the left.
    if (const float wheel = input.wheelDelta().y; wheel != 0.0F)
    {
        m_page = zoomPageAt(m_page, std::pow(1.15F, wheel), x, y);
    }
    if (input.isDown(MouseButton::Middle) || input.isDown(MouseButton::Right) ||
        (alt && input.isDown(MouseButton::Left)))
    {
        const auto ratio = static_cast<float>(m_deps.editorViewport.devicePixelRatioF());
        m_page.offsetX += input.mouseDelta().x * ratio;
        m_page.offsetY += input.mouseDelta().y * ratio;
    }
    if (alt)
    {
        m_uiPress.reset();
        return;
    }
    // The Rect tool on the selected element (not while the game runs: Play restores the scene at Stop).
    if (const auto target = m_deps.world.playing() ? std::nullopt : rectTarget())
    {
        m_rectHover = RectTool::hitTest(m_page, target->second, x, y);
        if (input.wasPressed(MouseButton::Left) && m_rectTool.beginDrag(m_page, target->second, m_rectHover, x, y))
        {
            m_rectEntity = m_deps.world.scene().idOf(target->first);
            m_rectLast.reset();
            m_uiPress = input.mousePosition();
            m_uiPressToggle = ctrl;
            return;
        }
    }
    // Otherwise a click selects.
    if (input.wasPressed(MouseButton::Left))
    {
        m_uiPress = input.mousePosition();
        m_uiPressToggle = ctrl;
    }
    if (m_uiPress && input.wasReleased(MouseButton::Left))
    {
        const Input::Vec2 at = input.mousePosition();
        const Input::Vec2 from = *std::exchange(m_uiPress, std::nullopt);
        if (std::abs(at.x - from.x) <= c_clickSlop && std::abs(at.y - from.y) <= c_clickSlop)
        {
            pickUi(x, y, m_uiPressToggle);
        }
    }
}

std::vector<GameUi::UiQuad> ViewportController::uiViewQuads(std::uint32_t width, std::uint32_t height)
{
    constexpr Math::Color c_backdrop{.r = 0.035F, .g = 0.035F, .b = 0.04F, .a = 1.0F};
    constexpr Math::Color c_pageColor{.r = 0.12F, .g = 0.12F, .b = 0.13F, .a = 1.0F};
    const GameUi::UiBox viewport{
        .x = 0.0F, .y = 0.0F, .width = static_cast<float>(width), .height = static_cast<float>(height)};
    std::vector<GameUi::UiQuad> quads;
    // An opaque backdrop: the UI view shows the page, not the scene behind it.
    quads.push_back({.box = viewport, .color = c_backdrop, .kind = GameUi::UiQuadKind::Solid, .clip = viewport});
    quads.push_back({.box = pageToViewport(m_page, {0.0F, 0.0F, m_page.pageWidth, m_page.pageHeight}),
                     .color = c_pageColor,
                     .kind = GameUi::UiQuadKind::Solid,
                     .clip = viewport});
    const bool playing = m_deps.world.playing();
    const std::vector<EntityId> selection = playing ? std::vector<EntityId>{} : m_deps.sceneEditor.selection();
    std::vector<GameUi::UiQuad> game =
        m_deps.world.buildUiPage(pageCanvas(), m_page.pageWidth, m_page.pageHeight, selection, m_pageElements);
    quadsToViewport(m_page, game);
    quads.insert(quads.end(), game.begin(), game.end());
    if (!playing)
    {
        if (const auto target = rectTarget())
        {
            const RectHandle highlight = m_rectTool.dragged() != RectHandle::None ? m_rectTool.dragged() : m_rectHover;
            std::vector<GameUi::UiQuad> shapes = RectTool::shapes(m_page, target->second, highlight, viewport);
            quads.insert(quads.end(), shapes.begin(), shapes.end());
        }
    }
    return quads;
}

void ViewportController::tick(float deltaSeconds)
{
    // The editor camera moves only while its viewport has focus: input meant for the game view or a dock stays there.
    m_deps.input.beginFrame();
    m_drew = false;
    m_seconds += static_cast<double>(deltaSeconds);
    m_debugTools.addFrame(deltaSeconds); // the Stats dock's frame times
    const bool editorFocused = m_deps.inputSource.activeViewport() == &m_deps.editorViewport;
    // A 2D scene: in the 2D view (the default), the camera looks at the XY plane from the front and the gizmo moves
    // things in it. With the 2D view off (`viewport.set2DView`), it moves as in a 3D scene, to see and change depth.
    const bool scene2D = Scene::is2D(m_deps.world.scene());
    const bool entering2D = scene2D && !m_scene2D;
    m_scene2D = scene2D;
    if (entering2D)
    {
        // Entering a 2D scene: back in the 2D view, framed on what's in it (the origin, 5 m around, in an empty one).
        // set2D() first, so the framing is the 2D view's and not converted from the 3D camera's.
        m_view2D = true;
        m_followed.reset();
        m_camera.set2D(true);
        const Math::Sphere bounds = m_deps.world.bounds();
        m_camera.focus(bounds.center, bounds.radius);
        // And again once this frame's update has gathered the sprites: a scene just opened has its bounds then, so a
        // 2D scene of sprites (no meshes) is framed on them, not on the last scene's or the default.
        m_frameAfterUpdate = true;
    }
    const bool twoD = scene2D && m_view2D;
    m_camera.set2D(twoD);
    m_gizmo.setPlanar(twoD);
    const auto [viewportWidth, viewportHeight] = sizeOf(m_deps.editorViewport);
    static_cast<void>(viewportWidth);
    m_camera.setViewportHeight(static_cast<float>(viewportHeight));
    // In the UI view the wheel and buttons are the page's: the camera stays where it was.
    const Math::CameraInput cameraInput =
        editorFocused && !m_uiView ? cameraInputFrom(m_deps.input) : Math::CameraInput{};
    if (m_camera.movedBy(cameraInput))
    {
        m_followed.reset(); // moved away by hand: it stays where it's put from here on
    }
    if (m_followed)
    {
        m_camera.circle(cameraInput, deltaSeconds); // turning keeps following (owner request)
    }
    else
    {
        m_camera.update(cameraInput, deltaSeconds);
    }
    // The cursor stays where the drag began while the camera turns (owner request), as in Unity and Unreal.
    m_deps.inputSource.holdCursor(editorFocused && !m_uiView && m_camera.turning());
    // A playing game that aims with the mouse has it while the game view has focus.
    m_deps.inputSource.lockCursor(m_deps.input.mouseLockWanted() ? &m_deps.gameViewport : nullptr);
    // Painting a Tilemap first (a Tile palette tool is on and one is selected): a press on the map paints, and the
    // gizmo steps aside. A press off the map still selects. Alt is the camera's, as everywhere.
    TilePainter* const painter = m_deps.tilePainter;
    const bool painting = painter != nullptr && painter->target().has_value();
    const bool alt = m_deps.input.isDown(Input::Key::LeftAlt) || m_deps.input.isDown(Input::Key::RightAlt);
    if (painter != nullptr && !editorFocused)
    {
        painter->finishStroke(); // focus went elsewhere mid-stroke: keep what was painted
    }
    if (m_uiView)
    {
        // The UI view: the page, the Rect tool and clicks on the game UI; no gizmo, painting or GPU pick.
        tickUiView(editorFocused);
        m_press.reset();
    }
    else if (painting && editorFocused && !alt && paint())
    {
        m_press.reset();
    }
    else if (!painting && editorFocused && handleDoubleClick())
    {
        m_press.reset();
    }
    // The gizmo next: a press on one of its handles is a drag, not a click that picks.
    else if (!painting && handleGizmo(editorFocused))
    {
        m_press.reset();
    }
    else if (editorFocused)
    {
        handleClicks();
    }
    else
    {
        m_press.reset(); // a press that started in the viewport and ended elsewhere isn't a click
    }

    GameRenderer* const renderer = m_deps.renderer;
    // Models edited on disk (a texture repainted, a model re-exported) are reloaded while the editor runs.
    m_deps.world.reloadChangedModels(renderer != nullptr ? &renderer->scene() : nullptr);
    const std::vector<EntityId> selection = m_deps.sceneEditor.selection();
    // Characters are animated for whoever's looking: the viewports on screen.
    std::optional<std::vector<Game::Viewer>> viewers;
    if (renderer != nullptr && m_debugTools.levels())
    {
        viewers.emplace();
        const auto watch = [this, &viewers](const std::optional<ViewportId>& id, const QWidget& widget, float scale,
                                            const std::optional<Math::Transform>& camera)
        {
            if (id && shown(widget))
            {
                const auto [width, height] = sizeOf(widget);
                viewers->push_back({.camera = camera,
                                    .lens = m_camera.lens(),
                                    .width = static_cast<float>(width) * scale,
                                    .height = static_cast<float>(height) * scale});
            }
        };
        watch(m_editorViewport, m_deps.editorViewport, 1.0F, m_camera.transform());
        watch(m_gameViewport, m_deps.gameViewport, static_cast<float>(renderScalePercent()) / 100.0F, std::nullopt);
    }
    m_deps.world.setViewers(std::move(viewers));
    if (!m_deps.world.playing())
    {
        m_deps.world.advanceEffects(deltaSeconds); // the preview; a game's time comes from its session
    }
    m_deps.world.update(renderer != nullptr ? &renderer->scene() : nullptr, selection);
    followEntity();
    if (std::exchange(m_frameAfterUpdate, false) && m_camera.is2D())
    {
        const Math::Sphere bounds = m_deps.world.bounds();
        m_camera.focus(bounds.center, bounds.radius);
    }
    if (renderer != nullptr)
    {
        if (const std::optional<Scene::Environment> environment = m_deps.world.environment())
        {
            renderer->setEnvironment(*environment); // the scene's sun and exposure
        }
        else
        {
            // A scene file without one gets the defaults, not the last scene's light (or its 2D mode).
            renderer->setEnvironment(Scene::Environment{});
        }
        renderer->setHasSelection(m_deps.world.anySelectedInstance());
        renderer->setSprites(m_deps.world.sprites());
        renderer->setSpriteLighting(m_deps.world.spriteLighting());
        renderer->setEffects(m_deps.world.effects().frame());
        m_deps.world.compute().setResults(renderer->takeComputeResults());
        renderer->setCompute(m_deps.world.compute().runs());
        renderer->setStars(m_deps.world.stars());
        renderer->setNebulas(m_deps.world.nebulas().volumes(), m_deps.world.nebulas().noise());
        renderer->setSelectedSprites(m_deps.world.selectedSprites()); // outlined like selected meshes
        // A pick from a frame or two ago: the instance slots still name last update's entities, or ones checked gone.
        if (const std::optional<PickResult> picked = renderer->takePickResult())
        {
            applyPick(*picked);
            if (std::exchange(m_followPicked, false))
            {
                followClicked();
            }
        }
        updateGizmoLines(); // after the update: the gizmo sits where the entity is this frame
    }
    if (renderer == nullptr)
    {
        return;
    }
    std::array<std::optional<ViewportCamera>, 2> cameras{};
    const auto prepare = [this, renderer](const std::optional<ViewportId>& id, const QWidget& widget)
    {
        if (!id)
        {
            return false;
        }
        const auto [width, height] = sizeOf(widget);
        renderer->resize(*id, width, height);
        renderer->setVisible(*id, shown(widget));
        return true;
    };
    if (prepare(m_editorViewport, m_deps.editorViewport))
    {
        cameras.at(*m_editorViewport) = ViewportCamera{.transform = m_camera.transform(), .lens = m_camera.lens()};
    }
    // The performance overlay goes over both viewports; its numbers are of the frame, which draws both.
    Renderer::PerformanceOverlay& overlay = m_debugTools.overlay();
    if (const std::optional<ViewportId> measured = shown(m_deps.gameViewport) ? m_gameViewport : m_editorViewport)
    {
        renderer->updateOverlay(overlay, *measured, deltaSeconds * 1000.0F, m_workMilliseconds);
    }
    const std::optional<GameUi::UiFont> overlayFont =
        overlay.mode() != Renderer::OverlayMode::Off ? m_deps.world.defaultUiFont() : std::nullopt;
    const auto addOverlay = [&](const QWidget& widget, std::vector<GameUi::UiQuad>& quads)
    {
        if (overlayFont)
        {
            const auto [width, height] = sizeOf(widget);
            overlay.build(*overlayFont, width, height, static_cast<float>(widget.devicePixelRatioF()),
                          Renderer::OverlayCorner::Left, quads);
        }
    };
    if (m_editorViewport)
    {
        const auto [width, height] = sizeOf(m_deps.editorViewport);
        std::vector<GameUi::UiQuad> quads = m_uiView ? uiViewQuads(width, height) : std::vector<GameUi::UiQuad>{};
        addOverlay(m_deps.editorViewport, quads);
        renderer->setUi(*m_editorViewport, std::move(quads));
        renderer->setAntiAliasing(*m_editorViewport, antiAliasing(false));
    }
    if (prepare(m_gameViewport, m_deps.gameViewport))
    {
        renderer->setRenderScale(*m_gameViewport, static_cast<float>(renderScalePercent()) / 100.0F);
        renderer->setAntiAliasing(*m_gameViewport, antiAliasing(true));
        renderer->setUpscaling(*m_gameViewport, upscaling());
        cameras.at(*m_gameViewport) = m_deps.world.gameCamera();
        // The game UI in the game viewport's pixels; the selected elements framed while editing (not in Play).
        const auto [width, height] = sizeOf(m_deps.gameViewport);
        if (m_deps.world.playing())
        {
            // On the layout the last frame drew, so what's clicked is what was seen.
            m_deps.world.interactUi(gameUiPointer(width, height), gameUiNavigation(), deltaSeconds);
        }
        m_deps.world.setViewSize(width, height);
        std::vector<GameUi::UiQuad> quads =
            m_deps.world.buildUi(width, height, m_deps.world.playing() ? std::span<const EntityId>{} : selection);
        addOverlay(m_deps.gameViewport, quads);
        renderer->setUi(*m_gameViewport, std::move(quads));
    }
    renderer->setWorldUi(m_deps.world.buildWorldUi(m_deps.world.playing() ? std::span<const EntityId>{} : selection));
    m_debugTools.apply(); // the Debug dock's choices, set through debug.* commands
    if (Result<void> drawn = renderer->renderFrame(cameras); !drawn)
    {
        MEOW2_LOG_ERROR(m_deps.log, "Drawing the viewports failed: {}", drawn.error());
    }
    m_drew = (m_editorViewport && renderer->wasDrawn(*m_editorViewport)) ||
             (m_gameViewport && renderer->wasDrawn(*m_gameViewport));
    m_captureTools.tick(); // a capture picture that came back with this frame
    takeScreenshot();      // and a screenshot
}

void ViewportController::registerCommands()
{
    EditorCommandRegistry& commands = m_deps.commands;
    [[maybe_unused]] const Result<void> focus = commands.add(
        {.name = u"viewport.focus"_s,
         .description = u"Frames an entity (id) in the editor viewport, with everything under it; without "
                        u"an id the selection, and with nothing selected the whole scene."_s,
         .parameters = objectSchema({{.name = u"id"_s, .schema = propertySchema(u"string"_s, u"The entity's ID."_s)}})},
        [this](const QJsonObject& parameters) -> Result<CommandOutcome>
        {
            const Result<std::optional<EntityId>> target = targetOf(parameters);
            if (!target)
            {
                return Unexpected<Error>{target.error()};
            }
            if (const Result<void> framed = frame(*target); !framed)
            {
                return Unexpected<Error>{framed.error()};
            }
            return CommandOutcome{};
        });

    [[maybe_unused]] const Result<void> follow = commands.add(
        {.name = u"viewport.follow"_s,
         .description = u"Frames an entity (id, or the last selected) in the editor viewport, seen from the side the "
                        u"camera is on, and moves the camera along with it (a double-click on it). It ends when the "
                        u"user pans or flies away (turning circles the entity), something else is framed, the entity "
                        u"is gone, or with enabled false. "
                        u"A UI element is only framed."_s,
         .parameters = objectSchema(
             {{.name = u"id"_s, .schema = propertySchema(u"string"_s, u"The entity's ID."_s)},
              {.name = u"enabled"_s, .schema = propertySchema(u"boolean"_s, u"False stops following."_s)}})},
        [this](const QJsonObject& parameters) -> Result<CommandOutcome>
        {
            if (!parameters.value(u"enabled").toBool(true))
            {
                m_followed.reset();
                return CommandOutcome{};
            }
            const Result<std::optional<EntityId>> target = targetOf(parameters);
            if (!target)
            {
                return Unexpected<Error>{target.error()};
            }
            if (!*target)
            {
                return fail(ErrorCode::InvalidArgument, "nothing to follow: give an id or select an entity");
            }
            const Math::Vec3 forward = Math::rotate(m_camera.transform().rotation, Math::c_forward);
            if (const Result<void> framed = frame(*target); !framed)
            {
                return Unexpected<Error>{framed.error()};
            }
            m_camera.viewAlong(forward); // framing looks from the front; whoever follows keeps their side
            const Scene::Scene& scene = m_deps.world.scene();
            const std::optional<entt::entity> entity = scene.find(**target);
            const auto* world = entity ? scene.registry().try_get<Scene::WorldTransform>(*entity) : nullptr;
            if (world != nullptr && !m_uiView)
            {
                m_followed =
                    Followed{.entity = **target, .at = {world->matrix._41, world->matrix._42, world->matrix._43}};
            }
            return CommandOutcome{};
        });

    QJsonObject side = propertySchema(u"string"_s, u"+x: from the +X side looking towards -X, and so on."_s);
    QJsonArray sides;
    for (const auto& [name, direction] : c_sides)
    {
        sides.append(QString::fromUtf16(name));
    }
    side.insert(u"enum", sides);
    [[maybe_unused]] const Result<void> viewFrom = commands.add(
        {.name = u"viewport.viewFrom"_s,
         .description = u"Turns the editor camera to look at what it looks at from one side (the view-axis gizmo): "
                        u"from +x it looks along -x, from +y down, and so on."_s,
         .parameters = objectSchema({{.name = u"side"_s, .schema = side, .required = true}})},
        [this](const QJsonObject& parameters) -> Result<CommandOutcome>
        {
            const QString name = parameters.value(u"side").toString();
            for (const auto& [candidate, direction] : c_sides)
            {
                if (name == QString::fromUtf16(candidate))
                {
                    m_followed.reset();
                    m_camera.viewAlong({-direction.x, -direction.y, -direction.z});
                    return CommandOutcome{};
                }
            }
            return fail(ErrorCode::InvalidArgument, "side must be one of +x, -x, +y, -y, +z, -z");
        });

    QJsonObject mode = propertySchema(u"string"_s, u"orbit: turn around a point; fly: move with WASD."_s);
    mode.insert(u"enum", QJsonArray{u"orbit"_s, u"fly"_s});
    [[maybe_unused]] const Result<void> setMode = commands.add(
        {.name = u"viewport.setCameraMode"_s,
         .description = u"How the editor viewport's camera moves."_s,
         .parameters = objectSchema({{.name = u"mode"_s, .schema = mode, .required = true}})},
        [this](const QJsonObject& parameters) -> Result<CommandOutcome>
        {
            m_camera.setMode(parameters.value(u"mode").toString() == u"fly" ? CameraMode::Fly : CameraMode::Orbit);
            return CommandOutcome{};
        });

    QJsonObject percent = propertySchema(u"integer"_s, u"Percent of the viewport's size the scene is drawn at."_s);
    percent.insert(u"minimum", 25);
    percent.insert(u"maximum", 100);
    [[maybe_unused]] const Result<void> setScale = commands.add(
        {.name = u"viewport.setRenderScale"_s,
         .description = u"The game viewport's render scale: drawn smaller, then scaled up, for less GPU load."_s,
         .parameters = objectSchema({{.name = u"percent"_s, .schema = percent, .required = true}})},
        [this](const QJsonObject& parameters) -> Result<CommandOutcome>
        {
            // A preference, saved with the others; the viewport picks it up at the next frame.
            if (Result<void> stored =
                    m_deps.settings.set(QString::fromLatin1(c_gameRenderScaleKey), parameters.value(u"percent"));
                !stored)
            {
                return Unexpected<Error>{stored.error()};
            }
            return CommandOutcome{.result = renderScalePercent()};
        });

    QJsonObject ratio = propertySchema(u"string"_s, u"free: fill the window; the others: width:height."_s);
    QJsonArray ratios;
    for (const char* const name : c_gameAspectRatios)
    {
        ratios.append(QString::fromLatin1(name));
    }
    ratio.insert(u"enum", ratios);
    [[maybe_unused]] const Result<void> setAspect = commands.add(
        {.name = u"viewport.setAspectRatio"_s,
         .description = u"The game viewport's shape: as large as fits its window, with black bars around it. The game "
                        u"and its UI are laid out for it."_s,
         .parameters = objectSchema({{.name = u"ratio"_s, .schema = ratio, .required = true}})},
        [this](const QJsonObject& parameters) -> Result<CommandOutcome>
        {
            // A preference, as the render scale is; the window gives the viewport its shape at the next frame.
            if (Result<void> stored =
                    m_deps.settings.set(QString::fromLatin1(c_gameAspectRatioKey), parameters.value(u"ratio"));
                !stored)
            {
                return Unexpected<Error>{stored.error()};
            }
            return CommandOutcome{.result = aspectRatio()};
        });

    QJsonObject method = propertySchema(
        u"string"_s, u"off; taa: the engine's temporal anti-aliasing; fsr: AMD FSR (taa where it can't run)."_s);
    method.insert(u"enum", QJsonArray{u"off"_s, u"taa"_s, u"fsr"_s});
    QJsonObject quality = propertySchema(
        u"string"_s, u"How large the scene is drawn: 1, 1/1.5, 1/1.7, 1/2 or 1/3 of the width and height."_s);
    quality.insert(u"enum",
                   QJsonArray{u"native"_s, u"quality"_s, u"balanced"_s, u"performance"_s, u"ultraPerformance"_s});
    QJsonObject sharpness = propertySchema(u"integer"_s, u"FSR's sharpening in percent."_s);
    sharpness.insert(u"minimum", 0);
    sharpness.insert(u"maximum", 100);
    [[maybe_unused]] const Result<void> setUpscaling = commands.add(
        {.name = u"viewport.setUpscaling"_s,
         .description = u"The game viewport's temporal anti-aliasing and upscaling, instead of the render scale: the "
                        u"scene is drawn smaller and rebuilt at full size from several frames. 3D scenes only. Each "
                        u"parameter is optional."_s,
         .parameters = objectSchema({{.name = u"method"_s, .schema = method},
                                     {.name = u"quality"_s, .schema = quality},
                                     {.name = u"sharpness"_s, .schema = sharpness}})},
        [this](const QJsonObject& parameters) -> Result<CommandOutcome>
        {
            // Preferences, as the render scale is.
            for (const auto& [name, key] :
                 {std::pair{u"method"_s, c_gameUpscalingKey}, std::pair{u"quality"_s, c_gameUpscalingQualityKey},
                  std::pair{u"sharpness"_s, c_gameUpscalingSharpnessKey}})
            {
                if (!parameters.contains(name))
                {
                    continue;
                }
                if (Result<void> stored = m_deps.settings.set(QString::fromLatin1(key), parameters.value(name));
                    !stored)
                {
                    return Unexpected<Error>{stored.error()};
                }
            }
            return CommandOutcome{.result = describeUpscaling()};
        });

    QJsonObject smoothing = propertySchema(
        u"string"_s, u"fxaa: softens edges in the finished picture, cheap, 2D too; msaa2, msaa4, msaa8: that many "
                     u"samples per pixel, so thin lines stay whole, 3D only."_s);
    smoothing.insert(u"enum", QJsonArray{u"off"_s, u"fxaa"_s, u"msaa2"_s, u"msaa4"_s, u"msaa8"_s});
    QJsonObject smoothed = propertySchema(u"string"_s, u"Which view; the game's by default."_s);
    smoothed.insert(u"enum", QJsonArray{u"game"_s, u"editor"_s});
    [[maybe_unused]] const Result<void> setAntiAliasing = commands.add(
        {.name = u"viewport.setAntiAliasing"_s,
         .description =
             u"Smooths a viewport's edges within each frame, so nothing trails behind what moves. MSAA draws "
             u"the view forward: no ambient occlusion, screen reflections or ray-traced shadows. Ignored "
             u"while the game view is upscaled, which smooths edges too."_s,
         .parameters = objectSchema({{.name = u"mode"_s, .schema = smoothing, .required = true},
                                     {.name = u"viewport"_s, .schema = smoothed}})},
        [this](const QJsonObject& parameters) -> Result<CommandOutcome>
        {
            const bool editor = parameters.value(u"viewport").toString() == u"editor";
            if (Result<void> stored =
                    m_deps.settings.set(QString::fromLatin1(editor ? c_viewAntiAliasingKey : c_gameAntiAliasingKey),
                                        parameters.value(u"mode"));
                !stored)
            {
                return Unexpected<Error>{stored.error()};
            }
            return CommandOutcome{.result = describeAntiAliasing()};
        });

    QJsonObject gizmoMode = propertySchema(u"string"_s, u"translate: arrows; rotate: rings; scale: boxes."_s);
    gizmoMode.insert(u"enum", QJsonArray{u"translate"_s, u"rotate"_s, u"scale"_s});
    QJsonObject gizmoSpace = propertySchema(u"string"_s, u"world: the world's axes; local: the entity's own."_s);
    gizmoSpace.insert(u"enum", QJsonArray{u"world"_s, u"local"_s});
    [[maybe_unused]] const Result<void> setGizmo = commands.add(
        {.name = u"viewport.setGizmo"_s,
         .description = u"The editor viewport's gizmo: mode, axes for translate and rotate (scale is always "
                        u"local), and snapping (Ctrl snaps while held either way). Each is optional."_s,
         .parameters = objectSchema(
             {{.name = u"mode"_s, .schema = gizmoMode},
              {.name = u"space"_s, .schema = gizmoSpace},
              {.name = u"snap"_s, .schema = propertySchema(u"boolean"_s, u"Snap to the editor.snap.* steps."_s)}})},
        [this](const QJsonObject& parameters) -> Result<CommandOutcome>
        {
            if ((parameters.contains(u"mode") || parameters.contains(u"space")) &&
                m_gizmo.dragged() != GizmoHandle::None)
            {
                finishGizmoDrag(); // a drag in progress keeps what it did, as one step
            }
            if (parameters.contains(u"mode"))
            {
                const QString chosen = parameters.value(u"mode").toString();
                m_gizmo.setMode(chosen == u"rotate"  ? GizmoMode::Rotate
                                : chosen == u"scale" ? GizmoMode::Scale
                                                     : GizmoMode::Translate);
            }
            if (parameters.contains(u"space"))
            {
                m_gizmo.setSpace(parameters.value(u"space").toString() == u"local" ? GizmoSpace::Local
                                                                                   : GizmoSpace::World);
            }
            if (parameters.contains(u"snap"))
            {
                m_snap = parameters.value(u"snap").toBool();
            }
            return CommandOutcome{};
        });

    [[maybe_unused]] const Result<void> set2DView = commands.add(
        {.name = u"viewport.set2DView"_s,
         .description = u"In a 2D scene: the 2D view (from the front, orthographic, the gizmo in the plane) or, with "
                        u"enabled false, the 3D camera (orbit and fly, the full gizmo) to see and change depth. Keeps "
                        u"what the view shows. Back on in each 2D scene opened; no effect in 3D scenes."_s,
         .parameters = objectSchema({{.name = u"enabled"_s,
                                      .schema = propertySchema(u"boolean"_s, u"True for the 2D view."_s),
                                      .required = true}})},
        [this](const QJsonObject& parameters) -> Result<CommandOutcome>
        {
            if (m_gizmo.dragged() != GizmoHandle::None)
            {
                finishGizmoDrag(); // a drag in progress keeps what it did, as one step
            }
            m_view2D = parameters.value(u"enabled").toBool();
            // At once, not at the next frame, so the camera and gizmo answer viewport.info straight after.
            const bool twoD = Scene::is2D(m_deps.world.scene()) && m_view2D;
            m_camera.set2D(twoD);
            m_gizmo.setPlanar(twoD);
            return CommandOutcome{};
        });

    [[maybe_unused]] const Result<void> setUi = commands.add(
        {.name = u"viewport.setUiView"_s,
         .description = u"The editor viewport's UI view (Unity's 2D view of a canvas): the game screen as a page with "
                        u"the game UI on it, zoomed and panned, the selected element edited with the Rect tool. With "
                        u"enabled false, back to the scene. viewport.focus on a UI element turns it on."_s,
         .parameters = objectSchema({{.name = u"enabled"_s,
                                      .schema = propertySchema(u"boolean"_s, u"True for the UI view."_s),
                                      .required = true}})},
        [this](const QJsonObject& parameters) -> Result<CommandOutcome>
        {
            setUiView(parameters.value(u"enabled").toBool());
            return CommandOutcome{};
        });

    [[maybe_unused]] const Result<void> info = commands.add(
        {.name = u"viewport.info"_s,
         .description =
             u"The viewports: size, whether they're visible and drew last frame; camera mode; render scale."_s,
         .kind = CommandKind::Query},
        [this](const QJsonObject&) -> Result<CommandOutcome>
        {
            const auto describe = [this](const std::optional<ViewportId>& id, const QWidget& widget)
            {
                const auto [width, height] = sizeOf(widget);
                QJsonObject viewport{{u"width"_s, static_cast<double>(width)},
                                     {u"height"_s, static_cast<double>(height)},
                                     {u"visible"_s, shown(widget)},
                                     {u"drawn"_s, id && m_deps.renderer != nullptr && m_deps.renderer->wasDrawn(*id)}};
                if (id && m_deps.renderer != nullptr)
                {
                    const auto [sceneWidth, sceneHeight] = m_deps.renderer->sceneSize(*id);
                    viewport.insert(u"sceneWidth", static_cast<double>(sceneWidth));
                    viewport.insert(u"sceneHeight", static_cast<double>(sceneHeight));
                }
                return viewport;
            };
            const Math::Transform camera = m_camera.transform();
            return CommandOutcome{
                .result = QJsonObject{
                    {u"editor"_s, describe(m_editorViewport, m_deps.editorViewport)},
                    {u"game"_s, describe(m_gameViewport, m_deps.gameViewport)},
                    {u"cameraMode"_s, cameraModeName(m_camera.mode())},
                    {u"cameraPosition"_s,
                     QJsonArray{static_cast<double>(camera.position.x), static_cast<double>(camera.position.y),
                                static_cast<double>(camera.position.z)}},
                    {u"following"_s,
                     m_followed ? QString::fromStdString(m_followed->entity.uuid().toString()) : QString{}},
                    {u"aspectRatio"_s, aspectRatio()},
                    {u"renderScale"_s, renderScalePercent()},
                    {u"antiAliasing"_s, describeAntiAliasing()},
                    {u"upscaling"_s, describeUpscaling()},
                    {u"view2D"_s, m_camera.is2D()},
                    {u"uiView"_s, m_uiView},
                    {u"pageCanvas"_s, GameUi::worldPanel(m_deps.world.scene(), pageCanvas())
                                          ? QString::fromStdString(m_pageCanvas.uuid().toString())
                                          : QString{}},
                    {u"page"_s, QJsonObject{{u"width"_s, static_cast<double>(m_page.pageWidth)},
                                            {u"height"_s, static_cast<double>(m_page.pageHeight)},
                                            {u"zoom"_s, static_cast<double>(m_page.zoom)}}},
                    {u"gizmo"_s,
                     QJsonObject{{u"mode"_s, QString::fromLatin1(gizmoModeName(m_gizmo.mode()))},
                                 {u"space"_s, m_gizmo.space() == GizmoSpace::Local ? u"local"_s : u"world"_s},
                                 {u"snap"_s, m_snap}}}}};
        });

    QJsonObject which = propertySchema(u"string"_s, u"Which viewport: editor (default) or game."_s);
    which.insert(u"enum", QJsonArray{u"editor"_s, u"game"_s});
    QJsonObject maxSize = propertySchema(u"integer"_s, u"The picture's longest side in pixels at most (1024)."_s);
    maxSize.insert(u"minimum", 16);
    maxSize.insert(u"maximum", 4096);
    [[maybe_unused]] const Result<void> screenshot = commands.add(
        {.name = u"viewport.screenshot"_s,
         .description = u"A PNG of what a viewport shows (the editor or the game view), scaled down to maxSize. "
                        u"Its answer comes a frame or two later: over MCP the call waits for it."_s,
         .kind = CommandKind::Query,
         .parameters = objectSchema({{.name = u"viewport"_s, .schema = which, .required = false},
                                     {.name = u"maxSize"_s, .schema = maxSize, .required = false}})},
        [this](const QJsonObject& parameters) -> Result<CommandOutcome>
        {
            if (m_deps.renderer == nullptr)
            {
                return fail(ErrorCode::Unsupported, "the editor draws nothing without a GPU, so there's no picture");
            }
            const bool game = parameters.value(u"viewport").toString() == u"game";
            const std::optional<ViewportId> id = game ? m_gameViewport : m_editorViewport;
            const QWidget& widget = game ? static_cast<const QWidget&>(m_deps.gameViewport) : m_deps.editorViewport;
            if (!id)
            {
                return fail(ErrorCode::Unsupported, "that viewport has nothing to draw into");
            }
            if (!shown(widget))
            {
                return fail(ErrorCode::InvalidArgument, "that viewport is hidden (its dock is closed or tabbed away)");
            }
            if (game && !Scene::findMainCamera(m_deps.world.scene()))
            {
                return fail(ErrorCode::InvalidArgument, "the scene has no main camera, so the game view is empty");
            }
            // One at a time: the renderer keeps one request, so a second would take the first one's picture.
            if (!m_deps.renderer->screenshotPending())
            {
                m_deps.renderer->requestScreenshot(*id);
                ++m_shotSerial;
                m_shotMaxSize = parameters.value(u"maxSize").toInt(1024);
            }
            return CommandOutcome{
                .result = QJsonObject{
                    {u"deferred"_s,
                     QJsonObject{{u"query"_s, u"viewport.screenshotResult"_s},
                                 {u"parameters"_s, QJsonObject{{u"serial"_s, static_cast<double>(m_shotSerial)}}}}}}};
        });

    [[maybe_unused]] const Result<void> screenshotResult = commands.add(
        {.name = u"viewport.screenshotResult"_s,
         .description = u"The picture viewport.screenshot asked for: {viewport, width, height, png (base64)}, or "
                        u"{waiting: true} until it's back."_s,
         .kind = CommandKind::Query,
         .parameters =
             objectSchema({{.name = u"serial"_s,
                            .schema = propertySchema(u"integer"_s, u"The serial viewport.screenshot answered with."_s),
                            .required = true}})},
        [this](const QJsonObject& parameters) -> Result<CommandOutcome>
        {
            const auto serial = static_cast<std::uint64_t>(parameters.value(u"serial").toDouble());
            if (serial != 0 && serial == m_shotReady)
            {
                return CommandOutcome{.result = m_shot};
            }
            if (serial == m_shotSerial && m_deps.renderer != nullptr && m_deps.renderer->screenshotPending())
            {
                return CommandOutcome{.result = QJsonObject{{u"waiting"_s, true}}};
            }
            return fail(ErrorCode::NotFound, "no such screenshot (a newer one replaced it, or none was asked for)");
        });
}

void ViewportController::takeScreenshot()
{
    std::optional<ViewportImage> image = m_deps.renderer->takeScreenshot();
    if (!image || image->width == 0 || image->height == 0)
    {
        return;
    }
    // QImage wraps the bytes without copying; scaled() makes its own, so `image` may go after it.
    const QImage full(reinterpret_cast<const uchar*>(image->rgba.data()), static_cast<int>(image->width),
                      static_cast<int>(image->height), static_cast<qsizetype>(image->width) * 4,
                      QImage::Format_RGBA8888);
    const auto longest = static_cast<int>(std::max(image->width, image->height));
    const QImage picture = longest > m_shotMaxSize ? full.scaled(m_shotMaxSize, m_shotMaxSize, Qt::KeepAspectRatio,
                                                                 Qt::SmoothTransformation)
                                                   : full.copy();
    QByteArray png;
    QBuffer buffer(&png);
    buffer.open(QIODevice::WriteOnly);
    if (!picture.save(&buffer, "PNG"))
    {
        MEOW2_LOG_ERROR(m_deps.log, "Screenshot not encoded as PNG");
        return;
    }
    m_shot = QJsonObject{{u"viewport"_s, image->viewport == m_gameViewport ? u"game"_s : u"editor"_s},
                         {u"width"_s, picture.width()},
                         {u"height"_s, picture.height()},
                         {u"png"_s, QString::fromLatin1(png.toBase64())}};
    m_shotReady = m_shotSerial;
}
} // namespace Meow2::Editor
