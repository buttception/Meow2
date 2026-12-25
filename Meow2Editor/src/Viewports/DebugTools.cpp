/// @file
/// @brief DebugTools (DebugTools.h).

#include "Viewports/DebugTools.h"

#include "Commands/CommandSchema.h"
#include "Viewports/GameTypes.h"

#include <Meow2/Core/Memory/GlobalTracking.h>
#include <Meow2/Core/Memory/MemTag.h>
#include <Meow2/Core/Memory/TrackingAllocator.h>
#include <Meow2/Scene/Environment.h>

#include <format>
#include <QJsonArray>
#include <string>

namespace Meow2::Editor
{
using namespace Qt::StringLiterals;

namespace
{
/// @brief A string as a QString.
QString toQString(std::string_view text)
{
    return QString::fromUtf8(text.data(), static_cast<qsizetype>(text.size()));
}
} // namespace

DebugTools::DebugTools(const DebugToolsDeps& deps)
    : m_deps(deps)
{
    // The saved choices; a hand-edited file with a name this build doesn't know falls back to the default.
    const Config::Config& config = m_deps.settings.config();
    const std::string view = config.getString(c_debugViewKey, "shaded");
    if (const Renderer::DebugViewEntry* entry = Renderer::findDebugView(std::string_view{view}); entry != nullptr)
    {
        m_state.view = entry->view;
    }
    m_state.wireframe = Renderer::wireframeModeFromName(config.getString(c_debugWireframeKey, "off"))
                            .value_or(Renderer::WireframeMode::Off);
    m_state.showFrustum = config.getBool(c_debugShowFrustumKey, true);
    m_state.occlusion = config.getBool(c_debugOcclusionKey, true);
    m_state.levels = config.getBool(c_debugLevelsKey, true);
    m_overlay.setMode(
        Renderer::overlayModeFromName(config.getString(c_debugOverlayKey, "off")).value_or(Renderer::OverlayMode::Off));
    m_grid = config.getBool(c_debugGridKey, true); // on until turned off (owner request)
    registerCommands();
}

DebugTools::~DebugTools()
{
    for (const auto* name : {u"debug.setView", u"debug.setWireframe", u"debug.setCulling", u"debug.setGrid",
                             u"debug.setOverlay", u"debug.state", u"stats.frame"})
    {
        m_deps.commands.remove(QStringView{name});
    }
}

void DebugTools::addFrame(float seconds)
{
    m_frames.add(seconds * 1000.0F);
}

void DebugTools::apply()
{
    if (m_deps.renderer != nullptr)
    {
        Renderer::RenderDebugState state = m_state;
        state.view = Renderer::offeredDebugView(m_state.view, Scene::is2D(m_deps.world.scene()));
        m_deps.renderer->debugState() = state;
        m_deps.renderer->setGrid(m_grid);
    }
}

void DebugTools::save()
{
    Config::Config& config = m_deps.settings.config();
    const Renderer::DebugViewEntry* entry = Renderer::findDebugView(m_state.view);
    config.setString(c_debugViewKey, entry != nullptr ? entry->key : std::string_view{"shaded"});
    config.setString(c_debugWireframeKey, Renderer::wireframeModeName(m_state.wireframe));
    config.setBool(c_debugShowFrustumKey, m_state.showFrustum);
    config.setBool(c_debugOcclusionKey, m_state.occlusion);
    config.setBool(c_debugLevelsKey, m_state.levels);
    config.setBool(c_debugGridKey, m_grid);
    config.setString(c_debugOverlayKey, Renderer::overlayModeName(m_overlay.mode()));
    if (Result<void> saved = config.save(); !saved)
    {
        MEOW2_LOG_WARN(m_deps.log, "Debug tool settings not saved: {}", saved.error());
    }
}

QJsonObject DebugTools::stateJson() const
{
    const bool twoD = Scene::is2D(m_deps.world.scene());
    const Renderer::DebugViewEntry* entry =
        Renderer::findDebugView(Renderer::offeredDebugView(m_state.view, twoD)); // what's shown
    return QJsonObject{
        {u"twoD"_s, twoD},
        {u"view"_s, toQString(entry != nullptr ? entry->key : std::string_view{"shaded"})},
        {u"wireframe"_s, toQString(Renderer::wireframeModeName(m_state.wireframe))},
        {u"freezeCulling"_s, m_state.freezeCulling},
        {u"showFrustum"_s, m_state.showFrustum},
        {u"occlusion"_s, m_state.occlusion},
        {u"levels"_s, m_state.levels},
        {u"grid"_s, m_grid},
        {u"overlay"_s, toQString(Renderer::overlayModeName(m_overlay.mode()))},
        {u"failed"_s, m_deps.renderer != nullptr && m_deps.renderer->debugFailed()},
    };
}

QJsonObject DebugTools::statsJson() const
{
    // JSON numbers are doubles: byte counts stay exact far past any GPU's memory (2^53 bytes).
    const auto number = [](auto value)
    {
        return QJsonValue{static_cast<double>(value)};
    };
    QJsonArray frames;
    const std::array<float, Time::FrameTimes::c_capacity> times = m_frames.ordered();
    for (std::size_t i = times.size() - m_frames.count(); i < times.size(); ++i)
    {
        frames.append(number(times[i]));
    }
    const float average = m_frames.average();
    QJsonObject stats{
        {u"frameMs"_s, number(average)},
        {u"fps"_s, number(average > 0.0F ? 1000.0F / average : 0.0F)},
        {u"worstMs"_s, number(m_frames.worst())},
        {u"frames"_s, frames},
        {u"entities"_s, number(m_deps.world.scene().entityCount())},
        {u"cpuMemoryTracked"_s, Memory::c_memoryTrackingAvailable},
    };
    Rhi::GpuMemoryStats gpuMemory{};
    if (m_deps.renderer != nullptr)
    {
        const RenderStats render = m_deps.renderer->stats();
        gpuMemory = render.gpuMemory;
        stats.insert(u"backend", toQString(render.backend));
        stats.insert(u"gpu", toQString(render.gpu));
        stats.insert(u"gpuMemoryUsed", number(render.gpuMemory.usedBytes));
        stats.insert(u"gpuMemoryBudget", number(render.gpuMemory.budgetBytes));
        stats.insert(u"validationErrors", number(render.validationErrors));
        stats.insert(u"instances", number(render.instances));
        stats.insert(u"meshes", number(render.meshes));
        stats.insert(u"materials", number(render.materials));
        stats.insert(u"textures", number(render.textures));
        stats.insert(u"lights", number(render.lights));
        stats.insert(u"lightsWithShadows", number(render.lightShadows.lights));
        stats.insert(u"lightsWithoutRoomForShadows", number(render.lightShadows.dropped));
        stats.insert(u"lightShadowMaps", number(render.lightShadows.maps));
        stats.insert(u"lightShadowMapsDrawn", number(render.lightShadows.mapsDrawn));
        if (render.occlusion.valid)
        {
            stats.insert(u"instancesInView", number(render.occlusion.instances));
            stats.insert(u"instancesHidden", number(render.occlusion.instancesHidden));
            stats.insert(u"meshletsHidden", number(render.occlusion.meshletsHidden));
            stats.insert(u"instancesSimpler", number(render.occlusion.instancesSimpler));
        }
        if (const Game::AnimationStats& animated = m_deps.world.animationStats(); animated.characters > 0)
        {
            stats.insert(u"characters", number(animated.characters));
            stats.insert(u"charactersReduced", number(animated.reduced));
            stats.insert(u"charactersUnseen", number(animated.unseen));
        }
        stats.insert(u"drawPath", render.meshlets ? u"meshlets"_s : u"indirect"_s);
    }
    QJsonArray memory;
    for (std::size_t i = 0; i < Memory::c_memTagCount; ++i)
    {
        const auto tag = static_cast<Memory::MemTag>(i);
        const std::size_t cpu = Memory::globalTracker().stats(tag).currentBytes;
        const std::uint64_t gpu = gpuMemory.bytesByTag[i];
        if (cpu == 0 && gpu == 0)
        {
            continue; // tags nothing has used: a shorter table
        }
        memory.append(QJsonObject{{u"tag"_s, toQString(Memory::memTagName(tag))},
                                  {u"cpuBytes"_s, number(cpu)},
                                  {u"gpuBytes"_s, number(gpu)}});
    }
    stats.insert(u"memory", memory);
    return stats;
}

void DebugTools::registerCommands()
{
    EditorCommandRegistry& commands = m_deps.commands;

    QJsonArray viewKeys;
    for (const Renderer::DebugViewEntry& entry : Renderer::debugViewEntries())
    {
        viewKeys.append(toQString(entry.key));
    }
    QJsonObject view = propertySchema(u"string"_s, u"The view: shaded, or a debug view (normals, overdraw, …)."_s);
    view.insert(u"enum", viewKeys);
    [[maybe_unused]] const Result<void> setView = commands.add(
        {.name = u"debug.setView"_s,
         .description = u"What the editor viewport shows: the shaded scene or a debug view. Not undoable; saved. "
                        u"A 2D scene offers those that say something about sprites: shaded, instances, materials "
                        u"(textures), overdraw, shadingNormal, uv, mipLevel, baseColor, emissive, alpha, lighting, "
                        u"lights and bounced."_s,
         .parameters = objectSchema({{.name = u"view"_s, .schema = view, .required = true}})},
        [this](const QJsonObject& parameters) -> Result<CommandOutcome>
        {
            // The schema's enum already refused unknown keys.
            const Renderer::DebugViewEntry* entry =
                Renderer::findDebugView(std::string_view{parameters.value(u"view").toString().toStdString()});
            const bool twoD = Scene::is2D(m_deps.world.scene());
            if (!Renderer::debugViewText(*entry, twoD))
            {
                return fail(ErrorCode::InvalidArgument,
                            std::format("'{}' is about {}: a {} scene has nothing to show in it", entry->key,
                                        twoD ? "meshes" : "sprites", twoD ? "2D" : "3D"));
            }
            m_state.view = entry->view;
            save();
            return CommandOutcome{.result = stateJson()};
        });

    QJsonObject mode = propertySchema(
        u"string"_s, u"off: none; overlay: edges over the scene; only: edges on black, hidden lines removed."_s);
    mode.insert(u"enum", QJsonArray{u"off"_s, u"overlay"_s, u"only"_s});
    [[maybe_unused]] const Result<void> setWireframe =
        commands.add({.name = u"debug.setWireframe"_s,
                      .description = u"Wireframe in the editor viewport. Not undoable; saved."_s,
                      .parameters = objectSchema({{.name = u"mode"_s, .schema = mode, .required = true}})},
                     [this](const QJsonObject& parameters) -> Result<CommandOutcome>
                     {
                         m_state.wireframe =
                             *Renderer::wireframeModeFromName(parameters.value(u"mode").toString().toStdString());
                         save();
                         return CommandOutcome{.result = stateJson()};
                     });

    [[maybe_unused]] const Result<void> setCulling = commands.add(
        {.name = u"debug.setCulling"_s,
         .description =
             u"Freeze culling at the editor camera's view of the moment (fly away and see what was culled), "
             u"whether to draw that frozen view, whether to skip what's hidden behind other things (occlusion "
             u"culling), and whether to save work on what's small or out of sight (levels of detail). Not undoable."_s,
         .parameters = objectSchema(
             {{.name = u"freeze"_s,
               .schema = propertySchema(u"boolean"_s, u"Keep culling with the camera of the moment."_s)},
              {.name = u"showFrustum"_s,
               .schema = propertySchema(u"boolean"_s, u"While frozen, draw the frozen view volume (saved)."_s)},
              {.name = u"occlusion"_s,
               .schema = propertySchema(u"boolean"_s, u"Skip what other things hide, in the editor viewport "
                                                      u"(saved). The image is the same either way."_s)},
              {.name = u"levels"_s,
               .schema = propertySchema(
                   u"boolean"_s, u"Draw simpler versions of meshes that are small in the editor viewport, and "
                                 u"animate characters less often that are small or in no viewport (saved)."_s)}})},
        [this](const QJsonObject& parameters) -> Result<CommandOutcome>
        {
            if (parameters.contains(u"freeze"))
            {
                m_state.freezeCulling = parameters.value(u"freeze").toBool();
            }
            if (parameters.contains(u"showFrustum"))
            {
                m_state.showFrustum = parameters.value(u"showFrustum").toBool();
                save();
            }
            if (parameters.contains(u"occlusion"))
            {
                m_state.occlusion = parameters.value(u"occlusion").toBool();
                save();
            }
            if (parameters.contains(u"levels"))
            {
                m_state.levels = parameters.value(u"levels").toBool();
                save();
            }
            return CommandOutcome{.result = stateJson()};
        });

    QJsonArray overlayModes;
    for (const Renderer::OverlayMode offered : Renderer::c_overlayModes)
    {
        overlayModes.append(toQString(Renderer::overlayModeName(offered)));
    }
    QJsonObject overlayMode =
        propertySchema(u"string"_s, u"How much it shows; without one, the next (off, counter, full, off)."_s);
    overlayMode.insert(u"enum", overlayModes);
    [[maybe_unused]] const Result<void> setOverlay = commands.add(
        {.name = u"debug.setOverlay"_s,
         .description = u"The performance overlay over the viewports: counter shows frames per second and the frame "
                        u"time; full adds a graph, CPU and GPU time, the longest GPU passes, memory and what's in the "
                        u"scene. It's in viewport screenshots too. Not undoable; saved."_s,
         .parameters = objectSchema({{.name = u"mode"_s, .schema = overlayMode}})},
        [this](const QJsonObject& parameters) -> Result<CommandOutcome>
        {
            // The schema's enum already refused unknown names.
            m_overlay.setMode(
                Renderer::overlayModeFromName(std::string_view{parameters.value(u"mode").toString().toStdString()})
                    .value_or(Renderer::nextOverlayMode(m_overlay.mode())));
            save();
            return CommandOutcome{.result = stateJson()};
        });

    [[maybe_unused]] const Result<void> setGrid = commands.add(
        {.name = u"debug.setGrid"_s,
         .description =
             u"The ground grid (y = 0, the X axis red, Z blue) in the editor viewport. Not undoable; saved."_s,
         .parameters = objectSchema(
             {{.name = u"on"_s, .schema = propertySchema(u"boolean"_s, u"Draw the grid."_s), .required = true}})},
        [this](const QJsonObject& parameters) -> Result<CommandOutcome>
        {
            m_grid = parameters.value(u"on").toBool();
            save();
            return CommandOutcome{.result = stateJson()};
        });

    [[maybe_unused]] const Result<void> state = commands.add(
        {.name = u"debug.state"_s,
         .description = u"The editor viewport's debug tools: view, wireframe, culling, grid."_s,
         .kind = CommandKind::Query},
        [this](const QJsonObject&) -> Result<CommandOutcome> { return CommandOutcome{.result = stateJson()}; });

    [[maybe_unused]] const Result<void> stats = commands.add(
        {.name = u"stats.frame"_s,
         .description = u"Frame times (the last few seconds), the GPU and its memory, the scene's counts, and memory "
                        u"per tag (CPU and GPU)."_s,
         .kind = CommandKind::Query},
        [this](const QJsonObject&) -> Result<CommandOutcome> { return CommandOutcome{.result = statsJson()}; });
}
} // namespace Meow2::Editor
