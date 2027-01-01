/// @file
/// @brief NavigationCommands (NavigationCommands.h).

#include "Editing/NavigationCommands.h"

#include "Commands/CommandSchema.h"

#include <Meow2/Assets/AssetManager.h>
#include <Meow2/Game/GameWorld.h>
#include <Meow2/Game/SceneShapes.h>
#include <Meow2/Navigation/FlightScene.h>
#include <Meow2/Navigation/NavigationComponents.h>
#include <Meow2/Platform/FileSystem/FileSystem.h>
#include <Meow2/Scene/Environment.h>

#include <cmath>
#include <cstddef>
#include <format>
#include <optional>
#include <QFileInfo>
#include <QJsonArray>
#include <string>
#include <string_view>
#include <utility>

namespace Meow2::Editor
{
using namespace Qt::StringLiterals;

namespace
{
/// @brief How often a changed scene is followed while drawing: often enough to watch, seldom enough to drag a wall.
constexpr std::chrono::milliseconds c_refreshEvery{150};

/// @brief What the overlay leaves for the gizmo, icons and colliders, of what a frame can draw.
constexpr std::size_t c_maxTriangles = Renderer::DebugLines::c_maxTriangles - 1024;
constexpr std::size_t c_maxLines = Renderer::DebugLines::c_maxLines - 1536; ///< As above.

QJsonObject pointSchema(const QString& description)
{
    QJsonObject schema = propertySchema(u"array"_s, description);
    schema.insert(u"items", QJsonObject{{u"type"_s, u"number"_s}});
    schema.insert(u"minItems", 2);
    schema.insert(u"maxItems", 3);
    return schema;
}

/// @brief A place from JSON: [x, y, z], or [x, y] in a 2D scene.
Result<Math::Vec3> pointOf(const QJsonValue& value, const char* name, bool planar)
{
    const QJsonArray list = value.toArray();
    if (list.size() != 3 && !(planar && list.size() == 2))
    {
        return fail(ErrorCode::InvalidArgument, std::format("{} must be [x, y, z]", name));
    }
    const Math::Vec3 point{static_cast<float>(list[0].toDouble()), static_cast<float>(list[1].toDouble()),
                           list.size() > 2 ? static_cast<float>(list[2].toDouble()) : 0.0F};
    if (!std::isfinite(point.x) || !std::isfinite(point.y) || !std::isfinite(point.z))
    {
        return fail(ErrorCode::InvalidArgument, std::format("{} must be finite", name));
    }
    return point;
}

QJsonArray toJson(const Math::Vec3& point)
{
    return {static_cast<double>(point.x), static_cast<double>(point.y), static_cast<double>(point.z)};
}

QString bakeStateName(Navigation::NavBakeState state)
{
    switch (state)
    {
        case Navigation::NavBakeState::None:
            break;
        case Navigation::NavBakeState::Current:
            return u"current"_s;
        case Navigation::NavBakeState::Outdated:
            return u"outdated"_s;
        case Navigation::NavBakeState::Unusable:
            return u"unusable"_s;
    }
    return u"none"_s;
}
} // namespace

NavigationCommands::NavigationCommands(const NavigationCommandsDeps& deps)
    : m_deps(deps)
    , m_shown(deps.settings.config().getBool(c_showNavigationKey, false))
{
    const auto add = [this](CommandInfo info, CommandHandler handler)
    {
        m_names.push_back(info.name);
        [[maybe_unused]] const Result<void> added = m_deps.commands.add(std::move(info), std::move(handler));
    };
    const auto editing = [this]
    {
        return !m_deps.world.playing();
    };
    add({.name = u"navigation.show"_s,
         .description =
             u"Shows the navigation mesh in the editor viewport: where NavAgents can walk (teal), NavLinks (orange, or "
             u"red when they don't work) and, while playing, the agents' ways (yellow). Not undoable; saved."_s,
         .parameters = objectSchema(
             {{.name = u"on"_s,
               .schema = propertySchema(u"boolean"_s, u"Show it; without this, the other way round."_s)}})},
        [this](const QJsonObject& parameters) -> Result<CommandOutcome>
        {
            m_shown = parameters.value(u"on").toBool(!m_shown);
            Config::Config& config = m_deps.settings.config();
            config.setBool(c_showNavigationKey, m_shown);
            if (Result<void> saved = config.save(); !saved)
            {
                MEOW2_LOG_WARN(m_deps.log, "navigation.show not saved: {}", saved.error());
            }
            return CommandOutcome{.result = QJsonObject{{u"shown"_s, m_shown}}};
        });
    add({.name = u"navigation.bake"_s,
         .description =
             u"Builds the navigation mesh from the scene's static colliders for the agent in its Navigation setting "
             u"(scene.setSetting: agentRadius, agentHeight, maxSlope, stepHeight, cellSize), and saves it beside the "
             u"scene's file (.m2nav), so a game loads it instead of building it when it starts. Optional: without "
             u"it, or once the level has changed, the game builds its own. Undoable."_s,
         .isEnabled = editing},
        [this](const QJsonObject&) { return bake(); });
    add({.name = u"navigation.clear"_s,
         .description = u"The scene no longer uses its baked navigation mesh; the file stays. Undoable."_s,
         .isEnabled = editing},
        [this](const QJsonObject&) { return clear(); });
    add({.name = u"navigation.status"_s,
         .description =
             u"The scene's navigation mesh: polygons, tiles, links that work and that don't, `baked` (none, current, "
             u"outdated or unusable) and its file, the agents with how they stand while playing, the `flightAgents` "
             u"that fly through "
             u"open space with their orders, and `errors`."_s,
         .kind = CommandKind::Query},
        [this](const QJsonObject&) -> Result<CommandOutcome> { return CommandOutcome{.result = statusJson()}; });
    add({.name = u"navigation.findPath"_s,
         .description =
             u"The shortest way for an agent between two places: its corners, length in metres, and whether it gets "
             u"there (`complete`; if not, it ends as near as one can get)."_s,
         .kind = CommandKind::Query,
         .parameters = objectSchema(
             {{.name = u"from"_s, .schema = pointSchema(u"Where from, [x, y, z] ([x, y] in 2D)."_s), .required = true},
              {.name = u"to"_s, .schema = pointSchema(u"Where to."_s), .required = true}})},
        [this](const QJsonObject& parameters) -> Result<CommandOutcome>
        {
            const bool planar = Scene::is2D(m_deps.world.scene());
            const Result<Math::Vec3> from = pointOf(parameters.value(u"from"), "from", planar);
            const Result<Math::Vec3> to = pointOf(parameters.value(u"to"), "to", planar);
            if (!from || !to)
            {
                return Unexpected<Error>{!from ? from.error() : to.error()};
            }
            const Result<Navigation::NavPath> path = current(true).findPath(*from, *to);
            if (!path)
            {
                return Unexpected<Error>{path.error()};
            }
            QJsonArray points;
            for (const Navigation::NavPathPoint& point : path->points)
            {
                points.append(toJson(point.position));
            }
            return CommandOutcome{.result = QJsonObject{{u"points"_s, points},
                                                        {u"complete"_s, path->complete},
                                                        {u"length"_s, static_cast<double>(path->length)}}};
        });
}

NavigationCommands::~NavigationCommands()
{
    for (const QString& name : m_names)
    {
        m_deps.commands.remove(name);
    }
}

void NavigationCommands::setSession(const Navigation::NavigationScene* session, const Navigation::FlightScene* flight)
{
    m_flight = flight;
    m_session = session;
    m_scene.reset(); // the scene it follows is about to be played, or put back
    m_shapeOf = nullptr;
}

std::unique_ptr<Navigation::NavigationScene> NavigationCommands::makeScene()
{
    return std::make_unique<Navigation::NavigationScene>(Navigation::NavigationSceneDeps{
        .scene = m_deps.world.scene(),
        .transforms = m_deps.world.hierarchy(),
        .jobs = m_deps.world.jobs(),
        .log = m_deps.log,
        .source = Game::shapesOf(m_deps.world),
        .readBaked = [this](AssetId id) -> Result<std::vector<std::byte>>
        {
            const std::optional<Assets::AssetRecord> record = m_deps.assets.find(id);
            return record ? m_deps.assets.files().readFile(record->sourcePath)
                          : Result<std::vector<std::byte>>{fail(ErrorCode::NotFound, "the file isn't in the project")};
        }});
}

const Navigation::NavigationScene& NavigationCommands::current(bool atOnce)
{
    if (m_session != nullptr)
    {
        return *m_session;
    }
    const auto now = std::chrono::steady_clock::now();
    if (m_scene == nullptr || m_sceneCount != m_deps.world.sceneCount())
    {
        m_shapeOf = nullptr;
        m_scene = makeScene();
        static_cast<void>(m_scene->build()); // status and the console say why there's none
        m_sceneCount = m_deps.world.sceneCount();
    }
    else if (m_revision == m_deps.world.revision() || (!atOnce && now - m_refreshed < c_refreshEvery))
    {
        return *m_scene;
    }
    else
    {
        m_scene->refresh(true);
    }
    m_revision = m_deps.world.revision();
    m_refreshed = now;
    return *m_scene;
}

NavigationShapes NavigationCommands::shapes(const Math::Vec3& eye)
{
    if (!m_shown)
    {
        m_scene.reset(); // nothing to keep up to date
        m_shapeOf = nullptr;
        return {};
    }
    const Navigation::NavigationScene& navigation = current(false);
    const Navigation::NavMesh* mesh = navigation.mesh();
    if (mesh == nullptr)
    {
        return {};
    }
    if (m_shapeOf != mesh || m_shapeHash != mesh->sourceHash())
    {
        m_shape = navigation.shape();
        m_shapeOf = mesh;
        m_shapeHash = mesh->sourceHash();
    }
    std::vector<std::vector<Math::Vec3>> paths;
    const Scene::Scene& scene = m_deps.world.scene();
    if (m_session != nullptr)
    {
        for (const entt::entity entity : scene.registry().view<const Navigation::NavAgent>())
        {
            paths.push_back(navigation.pathOf(entity));
        }
    }
    const Math::Vec3 up = Scene::is2D(scene) ? Math::Vec3{0.0F, 0.0F, -1.0F} : Math::Vec3{0.0F, 1.0F, 0.0F};
    return navigationShapes(m_shape, navigation.links(), paths, up, eye, c_maxTriangles, c_maxLines);
}

void NavigationCommands::setBaked(AssetId baked)
{
    Navigation::NavigationSettings settings = Navigation::navigationSettings(m_deps.world.scene());
    settings.baked = baked;
    Navigation::setNavigationSettings(m_deps.world.scene(), settings);
    m_deps.world.markChanged();
    m_scene.reset();
    m_shapeOf = nullptr;
}

Result<CommandOutcome> NavigationCommands::bake()
{
    if (m_deps.document.editingPrefab())
    {
        return fail(ErrorCode::Unsupported, "a prefab has no navigation mesh of its own: bake the scenes it stands in");
    }
    const QString scenePath = m_deps.document.scenePath();
    if (scenePath.isEmpty())
    {
        return fail(ErrorCode::InvalidArgument, "save the scene first: the mesh goes beside its file");
    }
    const QFileInfo info{scenePath};
    const QString folder = info.path() == u"."_s ? QString{} : info.path() + u'/';
    const QString path = folder + info.completeBaseName() + QString::fromLatin1(Navigation::c_navMeshExtension);
    const Result<std::string> source = m_deps.document.virtualPath(path, {Navigation::c_navMeshExtension});
    if (!source)
    {
        return Unexpected<Error>{source.error()};
    }
    const std::unique_ptr<Navigation::NavigationScene> scene = makeScene();
    if (const Result<void> built = scene->build(false); !built)
    {
        return Unexpected<Error>{built.error()};
    }
    FileSystem::FileSystem& files = m_deps.assets.files();
    std::optional<std::vector<std::byte>> before;
    if (files.exists(*source))
    {
        Result<std::vector<std::byte>> old = files.readFile(*source);
        if (!old)
        {
            return Unexpected<Error>{old.error()}; // undo couldn't put it back
        }
        before = std::move(*old);
    }
    std::vector<std::byte> after = scene->mesh()->save();
    if (const Result<void> written = files.writeFile(*source, after); !written)
    {
        return Unexpected<Error>{written.error()};
    }
    const Result<AssetId> id = m_deps.assets.importSource(*source);
    if (!id)
    {
        return Unexpected<Error>{id.error()};
    }
    const AssetId was = Navigation::navigationSettings(m_deps.world.scene()).baked;
    setBaked(*id);
    // The file goes back with the setting: a scene baked twice names the same file both times.
    const auto put = [this, source = *source](const std::vector<std::byte>& bytes, AssetId baked)
    {
        if (const Result<void> written = m_deps.assets.files().writeFile(source, bytes); !written)
        {
            MEOW2_LOG_WARN(m_deps.log, "{} not put back: {}", source, written.error());
        }
        setBaked(baked);
    };
    const Navigation::NavMesh& mesh = *scene->mesh();
    MEOW2_LOG_INFO(m_deps.log, "Baked {}: {} polygons, {} KiB", *source, mesh.polygonCount(), after.size() / 1024);
    QJsonObject result{{u"path"_s, path},
                       {u"id"_s, QString::fromStdString(id->uuid().toString())},
                       {u"polygons"_s, static_cast<qint64>(mesh.polygonCount())},
                       {u"tiles"_s, static_cast<qint64>(mesh.tileCount())},
                       {u"bytes"_s, static_cast<qint64>(after.size())}};
    return CommandOutcome{.result = result,
                          .undoStep = UndoStep{.label = u"Bake navigation"_s,
                                               .undo =
                                                   [this, put, before = std::move(before), was]
                                               {
                                                   if (before)
                                                   {
                                                       put(*before, was);
                                                       return;
                                                   }
                                                   setBaked(was); // a new file stays, unused
                                               },
                                               .redo =
                                                   [put, after = std::move(after), id = *id]
                                               {
                                                   put(after, id);
                                               }}};
}

Result<CommandOutcome> NavigationCommands::clear()
{
    const AssetId was = Navigation::navigationSettings(m_deps.world.scene()).baked;
    if (!was.isValid())
    {
        return fail(ErrorCode::NotFound, "the scene has no baked navigation mesh");
    }
    setBaked({});
    return CommandOutcome{.result = {},
                          .undoStep = UndoStep{.label = u"Clear baked navigation"_s,
                                               .undo = [this, was] { setBaked(was); },
                                               .redo =
                                                   [this]
                                               {
                                                   setBaked({});
                                               }}};
}

QJsonObject NavigationCommands::statusJson()
{
    const Navigation::NavigationScene& navigation = current(true);
    const Navigation::NavMesh* mesh = navigation.mesh();
    const Scene::Scene& scene = m_deps.world.scene();
    qint64 working = 0;
    qint64 broken = 0;
    for (const Navigation::NavLinkShape& link : navigation.links())
    {
        ++(link.enabled && link.attached ? working : broken);
    }
    QJsonArray agents;
    for (const entt::entity entity : scene.registry().view<const Navigation::NavAgent>())
    {
        const auto status = navigation.status(entity);
        const QString text = status == Navigation::NavMoveStatus::Moving    ? u"moving"_s
                             : status == Navigation::NavMoveStatus::Arrived ? u"arrived"_s
                             : status == Navigation::NavMoveStatus::Failed  ? u"failed"_s
                                                                            : u"idle"_s;
        QJsonObject agent{{u"entity"_s, QString::fromStdString(scene.idOf(entity).uuid().toString())},
                          {u"status"_s, text}};
        if (const std::optional<Math::Vec3> target = navigation.targetOf(entity))
        {
            agent.insert(u"target", toJson(*target));
        }
        agents.append(agent);
    }
    QJsonArray fliers;
    for (const auto [entity, agent] : scene.registry().view<const Navigation::FlightAgent>().each())
    {
        const Navigation::FlightStatus flight =
            m_flight != nullptr ? m_flight->status(entity) : Navigation::FlightStatus::Idle;
        const std::string_view orderName =
            Scene::EnumNames<Navigation::FlightOrder>::c_names[static_cast<std::size_t>(agent.order)];
        QJsonObject flier{{u"entity"_s, QString::fromStdString(scene.idOf(entity).uuid().toString())},
                          {u"order"_s, QString::fromUtf8(orderName.data(), static_cast<qsizetype>(orderName.size()))},
                          {u"status"_s, flight == Navigation::FlightStatus::Flying    ? u"flying"_s
                                        : flight == Navigation::FlightStatus::Arrived ? u"arrived"_s
                                                                                      : u"idle"_s}};
        if (m_flight != nullptr)
        {
            flier.insert(u"velocity", toJson(m_flight->velocity(entity)));
        }
        fliers.append(flier);
    }
    QJsonArray errors;
    for (const std::string& error : navigation.errors())
    {
        errors.append(QString::fromStdString(error));
    }
    QJsonObject status{{u"available"_s, Navigation::navigationAvailable()},
                       {u"shown"_s, m_shown},
                       {u"playing"_s, m_session != nullptr},
                       {u"built"_s, mesh != nullptr},
                       {u"polygons"_s, static_cast<qint64>(mesh != nullptr ? mesh->polygonCount() : 0)},
                       {u"tiles"_s, static_cast<qint64>(mesh != nullptr ? mesh->tileCount() : 0)},
                       {u"links"_s, working},
                       {u"brokenLinks"_s, broken},
                       {u"baked"_s, bakeStateName(navigation.bakeState())},
                       {u"agents"_s, agents},
                       {u"flightAgents"_s, fliers},
                       {u"errors"_s, errors}};
    if (const std::optional<Assets::AssetRecord> record =
            m_deps.assets.find(Navigation::navigationSettings(scene).baked))
    {
        // Relative to the project, as every path in commands: without the mount.
        const std::string& source = record->sourcePath;
        status.insert(u"file", QString::fromStdString(source.substr(source.find('/') + 1)));
    }
    return status;
}
} // namespace Meow2::Editor
