/// @file
/// @brief ScriptScene (ScriptScene.h): the languages side by side, instances, phases, errors and hot reload.

#include <Meow2/Scripting/ScriptApi.h>
#include <Meow2/Scripting/ScriptScene.h>

#if MEOW2_SCRIPTING_LUA
#include "Scripting/Lua/LuaRuntime.h"
#endif
#include "Scripting/DotNet/DotNetRuntime.h"

#include <Meow2/Animation/AnimationSystem.h>
#include <Meow2/Effects/NebulaScene.h>
#include <Meow2/Physics/PhysicsWorld.h>
#include <Meow2/Physics2D/PhysicsWorld2D.h>

#include <algorithm>
#include <array>
#include <format>
#include <map>
#include <span>
#include <tuple>
#include <unordered_map>
#include <utility>

namespace Meow2::Scripting
{
namespace
{
/// @brief Whether a path ends with an extension, ignoring ASCII case.
bool hasExtension(std::string_view path, std::string_view extension)
{
    if (path.size() < extension.size())
    {
        return false;
    }
    const std::string_view tail = path.substr(path.size() - extension.size());
    return std::equal(tail.begin(), tail.end(), extension.begin(),
                      [](char a, char b)
                      {
                          const auto lower = [](char c)
                          {
                              return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
                          };
                          return lower(a) == lower(b);
                      });
}

/// @brief A language's name, for messages.
std::string_view languageName(ScriptLanguage language)
{
    return scriptLanguageName(language);
}

/// @brief How many errors errors() keeps.
constexpr std::size_t c_maxErrors = 100;

/// @brief One script read for the scene. Plain data.
struct ScriptFile
{
    std::optional<ScriptLanguage> language{}; ///< By its extension; nothing for an unknown one.
    std::string path;                         ///< Its path (the asset ID until it's read).
    std::string text;                         ///< Its source as last read.
    std::vector<std::byte> image;             ///< Its compiled assembly (a packed C# script), or empty.
    bool loaded = false;                      ///< Its module loaded once (a later failed reload keeps it).
    std::string readError;                    ///< Why it couldn't be read last time ("" when it could).
};

/// @brief One script on one entity. Plain data.
struct Instance
{
    entt::entity entity = entt::null; ///< The entity it drives.
    AssetId script;                   ///< Its script.
    ScriptFile* record = nullptr;     ///< Its script's record (map nodes don't move).
    std::uint32_t handle = 0;         ///< In its language's runtime; 0 while it isn't made (its script didn't load).
    bool stopped = false;             ///< Raised an error: no more calls until its script is reloaded.
    bool gone = false;                ///< Its entity was destroyed: dropped after the phase.
};
} // namespace

std::optional<ScriptLanguage> scriptLanguageOf(std::string_view path)
{
    if (hasExtension(path, c_luaExtension))
    {
        return ScriptLanguage::Lua;
    }
    if (hasExtension(path, c_csExtension))
    {
        return ScriptLanguage::CSharp;
    }
    return std::nullopt;
}

bool scriptLanguageAvailable(ScriptLanguage language)
{
    switch (language)
    {
        case ScriptLanguage::Lua:
            return MEOW2_SCRIPTING_LUA != 0;
        case ScriptLanguage::CSharp:
            return MEOW2_SCRIPTING_DOTNET != 0;
    }
    return false;
}

std::string_view scriptLanguageId(ScriptLanguage language)
{
    switch (language)
    {
        case ScriptLanguage::Lua:
            return "lua";
        case ScriptLanguage::CSharp:
            return "csharp";
    }
    return "?";
}

std::optional<ScriptLanguage> scriptLanguageFromId(std::string_view id)
{
    for (const ScriptLanguage language : {ScriptLanguage::Lua, ScriptLanguage::CSharp})
    {
        if (id == scriptLanguageId(language))
        {
            return language;
        }
    }
    return std::nullopt;
}

std::string_view scriptLanguageName(ScriptLanguage language)
{
    switch (language)
    {
        case ScriptLanguage::Lua:
            return "Lua";
        case ScriptLanguage::CSharp:
            return "C#";
    }
    return "?";
}

/// @brief The runtimes, scripts and instances.
struct ScriptScene::Impl
{
    /// @brief Nothing loaded.
    explicit Impl(ScriptSceneDeps sceneDeps)
        : deps(std::move(sceneDeps))
        , context{.scene = deps.scene,
                  .transforms = deps.transforms,
                  .components = deps.components,
                  .log = deps.log,
                  .input = deps.input,
                  .actions = deps.actions}
    {
        context.physics = deps.physics;
        context.audio = deps.audio;
        context.animation = deps.animation;
        context.effects = deps.effects;
        context.nebulas = deps.nebulas;
        context.compute = deps.compute;
        context.time = deps.time;
        context.cameraShake = deps.cameraShake;
        context.viewAspect = deps.viewAspect;
        context.ai = deps.ai;
        context.navigation = deps.navigation;
        context.flight = deps.flight;
        context.prefabs = deps.prefabs;
        context.game = deps.game;
    }

    /// @brief Logs a problem and adds it to a report.
    void report(std::vector<std::string>& out, std::string line)
    {
        MEOW2_LOG_ERROR(deps.log, "{}", line);
        remember(line);
        out.push_back(std::move(line));
    }

    /// @brief Keeps an error for errors(), dropping the oldest past c_maxErrors.
    void remember(std::string line)
    {
        if (errors.size() == c_maxErrors)
        {
            errors.erase(errors.begin());
        }
        errors.push_back(std::move(line));
    }

    /// @brief Makes the C# runtime at the first C# script of a run (so scenes without C# never start .NET).
    Result<void> startDotNet(std::string_view path)
    {
        if (dotnet != nullptr)
        {
            return {};
        }
        if (deps.dotnet == nullptr)
        {
            return fail(ErrorCode::Unsupported, std::format("{}: this app runs no C# scripts", path));
        }
        if (Result<void> started = deps.dotnet->start(); !started)
        {
            return fail(started.error().code, std::format("{}: {}", path, started.error().message));
        }
        dotnet = std::make_unique<DotNetRuntime>(context, *deps.dotnet);
        return {};
    }

    /// @brief Loads a script's text into its language's runtime.
    Result<void> loadScript(AssetId id, ScriptFile& record)
    {
        // One language per project: a script in the other is an error, not a second runtime (owner decision).
        if (deps.projectLanguage && *record.language != *deps.projectLanguage)
        {
            return fail(ErrorCode::Unsupported,
                        std::format("{}: this project's scripts are {}; this one is {}", record.path,
                                    languageName(*deps.projectLanguage), languageName(*record.language)));
        }
        context.script = record.path;
        context.phase = ScriptPhase::Start;
        switch (*record.language)
        {
            case ScriptLanguage::Lua:
#if MEOW2_SCRIPTING_LUA
                return lua->load(id, record.path, record.text);
#else
                break;
#endif
            case ScriptLanguage::CSharp:
                if (Result<void> started = startDotNet(record.path); !started)
                {
                    return started;
                }
                return record.image.empty() ? dotnet->load(id, record.path, record.text)
                                            : dotnet->loadImage(id, record.path, record.image);
        }
        return fail(ErrorCode::Unsupported,
                    std::format("{}: this build has no {}", record.path, languageName(*record.language)));
    }

    /// @brief Makes an instance in its script's runtime; false (and nothing made) when the script isn't loaded.
    bool make(Instance& instance)
    {
        if (!instance.record->loaded)
        {
            return false;
        }
        Result<std::uint32_t> handle = fail(ErrorCode::Unsupported);
        switch (*instance.record->language)
        {
            case ScriptLanguage::Lua:
#if MEOW2_SCRIPTING_LUA
                handle = lua->instantiate(instance.script, instance.entity);
#endif
                break;
            case ScriptLanguage::CSharp:
                handle = dotnet->instantiate(instance.script, instance.entity);
                if (!handle)
                {
                    // A constructor (or a field initialiser) threw: say so, as an error in onStart would be.
                    MEOW2_LOG_ERROR(deps.log, "{}", handle.error().message);
                    remember(handle.error().message);
                }
                break;
        }
        instance.handle = handle ? *handle : 0;
        return instance.handle != 0;
    }

    /// @brief Calls one phase's function of an instance; on an error, stops it and logs it (once).
    Result<void> call(Instance& instance, ScriptPhase phase)
    {
        context.script = instance.record->path;
        context.phase = phase;
        Result<void> result = fail(ErrorCode::Unsupported);
        switch (*instance.record->language)
        {
            case ScriptLanguage::Lua:
#if MEOW2_SCRIPTING_LUA
                result = lua->call(instance.handle, phase);
#endif
                break;
            case ScriptLanguage::CSharp:
                result = dotnet->call(instance.handle, phase);
                break;
        }
        if (!result)
        {
            instance.stopped = true;
            std::string line = std::format("{} (in {}; this instance stops until the script is reloaded)",
                                           result.error().message, scriptPhaseFunction(phase));
            MEOW2_LOG_ERROR(deps.log, "{}", line);
            remember(std::move(line));
        }
        return result;
    }

    /// @brief Calls an event callback of an instance (ScriptPhase::Physics); on an error, stops it and logs it.
    void callEvent(Instance& instance, std::string_view function, std::span<const ScriptValue> arguments)
    {
        context.script = instance.record->path;
        context.phase = ScriptPhase::Physics;
        Result<void> result = fail(ErrorCode::Unsupported);
        switch (*instance.record->language)
        {
            case ScriptLanguage::Lua:
#if MEOW2_SCRIPTING_LUA
                result = lua->call(instance.handle, function, arguments);
#endif
                break;
            case ScriptLanguage::CSharp:
                result = dotnet->call(instance.handle, function, arguments);
                break;
        }
        if (!result)
        {
            instance.stopped = true;
            std::string line = std::format("{} (in {}; this instance stops until the script is reloaded)",
                                           result.error().message, function);
            MEOW2_LOG_ERROR(deps.log, "{}", line);
            remember(std::move(line));
        }
    }

    /// @brief A property's default in an instance's script: nothing when the script has no such property.
    std::optional<ScriptValue> defaultOf(const Instance& instance, std::string_view name) const
    {
        if (instance.handle == 0)
        {
            return std::nullopt;
        }
        switch (*instance.record->language)
        {
            case ScriptLanguage::Lua:
#if MEOW2_SCRIPTING_LUA
                return lua->moduleValue(instance.script, name);
#else
                break;
#endif
            case ScriptLanguage::CSharp:
                return dotnet->moduleValue(instance.script, name);
        }
        return std::nullopt;
    }

    /// @brief Starts a new instance with its entity's property overrides (the ones its script has).
    void applyProperties(Instance& instance, std::vector<std::string>& report)
    {
        const auto* script = deps.scene.registry().try_get<Script>(instance.entity);
        if (script == nullptr)
        {
            return;
        }
        for (const std::string& entry : script->properties)
        {
            const std::optional<PropertyOverride> property = splitProperty(entry);
            if (!property)
            {
                continue; // reported by checkProperties()
            }
            const std::optional<ScriptValue> fallback = defaultOf(instance, property->name);
            if (!fallback)
            {
                continue;
            }
            const ValueKind kind = kindOf(*fallback);
            Result<ScriptValue> value = parsePropertyValue(property->value, kind);
            if (!value && kind == ValueKind::Int)
            {
                value = parsePropertyValue(property->value, ValueKind::Number); // `speed = 5` may be given 5.5
            }
            if (!value)
            {
                report.push_back(std::format("{}: property {}: {} (the default stays)", instance.record->path,
                                             property->name, value.error().message));
                MEOW2_LOG_ERROR(deps.log, "{}", report.back());
                remember(report.back());
                continue;
            }
            switch (*instance.record->language)
            {
                case ScriptLanguage::Lua:
#if MEOW2_SCRIPTING_LUA
                    lua->setField(instance.handle, property->name, *value);
#endif
                    break;
                case ScriptLanguage::CSharp:
                    dotnet->setField(instance.handle, property->name, *value);
                    break;
            }
        }
    }

    /// @brief Reports overrides of an entity that none of its loaded scripts has, or that aren't `name=value`.
    /// @param first Where its instances may start in `instances`.
    void checkProperties(entt::entity entity, std::size_t first, std::vector<std::string>& report)
    {
        const auto* script = deps.scene.registry().try_get<Script>(entity);
        if (script == nullptr)
        {
            return;
        }
        bool allLoaded = true;
        std::vector<const Instance*> own;
        for (const Instance& instance : std::span<const Instance>{instances}.subspan(first))
        {
            if (instance.entity == entity)
            {
                own.push_back(&instance);
                allLoaded = allLoaded && instance.handle != 0;
            }
        }
        for (const std::string& entry : script->properties)
        {
            const std::optional<PropertyOverride> property = splitProperty(entry);
            std::string line;
            if (!property)
            {
                line = std::format("Entity {}: property \"{}\" isn't name=value", entt::to_integral(entity), entry);
            }
            else if (allLoaded && std::ranges::none_of(own, [&](const Instance* instance)
                                                       { return defaultOf(*instance, property->name).has_value(); }))
            {
                // Only said when every script loaded: one that didn't may have it.
                line = std::format("Entity {}: none of its scripts has a property {}", entt::to_integral(entity),
                                   property->name);
            }
            if (!line.empty())
            {
                MEOW2_LOG_ERROR(deps.log, "{}", line);
                remember(line);
                report.push_back(std::move(line));
            }
        }
    }

    /// @brief The instances of each entity (indices into `instances`), for events and behaviour trees. Kept until the
    ///        instances change: trees ask many times a step.
    [[nodiscard]] const std::unordered_map<entt::entity, std::vector<std::size_t>>& instancesByEntity()
    {
        if (!indexed)
        {
            byEntityIndex.clear();
            for (std::size_t i = 0; i < instances.size(); ++i)
            {
                byEntityIndex[instances[i].entity].push_back(i);
            }
            indexed = true;
        }
        return byEntityIndex;
    }

    /// @brief Calls a function that answers on one instance; on an error, stops it and logs it.
    Result<std::optional<ScriptValue>> callForValue(Instance& instance, std::string_view function,
                                                    std::span<const ScriptValue> arguments)
    {
        context.script = instance.record->path;
        context.phase = ScriptPhase::FixedUpdate;
        Result<std::optional<ScriptValue>> result = fail(ErrorCode::Unsupported);
        switch (*instance.record->language)
        {
            case ScriptLanguage::Lua:
#if MEOW2_SCRIPTING_LUA
                result = lua->callForValue(instance.handle, function, arguments);
#endif
                break;
            case ScriptLanguage::CSharp:
                result = dotnet->callForValue(instance.handle, function, arguments);
                break;
        }
        if (!result)
        {
            instance.stopped = true;
            std::string line = std::format("{} (in {}; this instance stops until the script is reloaded)",
                                           result.error().message, function);
            MEOW2_LOG_ERROR(deps.log, "{}", line);
            remember(std::move(line));
        }
        return result;
    }

    /// @brief Calls a callback on every running instance of an entity.
    ///
    /// An earlier callback may have destroyed an entity the arguments name (a pickup that removes itself when
    /// touched), so they're checked again before each call: a destroyed one reaches the script as nil (C#'s
    /// Entity.None), never as a handle every use of which fails.
    void notify(const std::unordered_map<entt::entity, std::vector<std::size_t>>& byEntity, entt::entity entity,
                std::string_view function, std::span<const ScriptValue> arguments)
    {
        if (entity == entt::null)
        {
            return;
        }
        const auto found = byEntity.find(entity);
        if (found == byEntity.end())
        {
            return;
        }
        std::vector<ScriptValue> checked;
        for (const std::size_t i : found->second)
        {
            Instance& instance = instances[i];
            if (instance.handle == 0 || instance.stopped || instance.gone || !deps.scene.contains(instance.entity))
            {
                continue;
            }
            checked.assign(arguments.begin(), arguments.end());
            for (ScriptValue& argument : checked)
            {
                const auto* other = std::get_if<ScriptEntity>(&argument);
                if (other != nullptr && !deps.scene.contains(other->entity))
                {
                    argument = ScriptValue{};
                }
            }
            callEvent(instance, function, checked);
        }
    }

    /// @brief The entity a body was made for (PhysicsScene keeps it in the body's userData), or null.
    template <class World, class Body>
    [[nodiscard]] entt::entity entityOf(const World& world, Body body) const
    {
        if (!world.contains(body))
        {
            return entt::null;
        }
        const auto entity = static_cast<entt::entity>(static_cast<entt::id_type>(world.userData(body)));
        return deps.scene.contains(entity) ? entity : entt::null;
    }

    /// @brief Drops an instance from its runtime.
    void release(Instance& instance)
    {
        if (instance.handle == 0)
        {
            return;
        }
        switch (*instance.record->language)
        {
            case ScriptLanguage::Lua:
#if MEOW2_SCRIPTING_LUA
                lua->release(instance.handle);
#endif
                break;
            case ScriptLanguage::CSharp:
                dotnet->release(instance.handle);
                break;
        }
        instance.handle = 0;
    }

    /// @brief A script's record, read and loaded the first time it's needed (what goes wrong is reported then, once).
    ScriptFile& require(AssetId id, std::vector<std::string>& report)
    {
        auto [found, added] = scripts.try_emplace(id);
        ScriptFile& record = found->second;
        if (!added)
        {
            return record;
        }
        record.path = id.uuid().toString();
        Result<ScriptSource> source =
            deps.sourceOf ? deps.sourceOf(id) : Result<ScriptSource>{fail(ErrorCode::Unsupported)};
        if (!source)
        {
            record.readError = source.error().message;
            this->report(report, std::format("Script {} can't be read: {}", record.path, record.readError));
            return record;
        }
        record.path = std::move(source->path);
        record.text = std::move(source->text);
        record.image = std::move(source->image);
        record.language = scriptLanguageOf(record.path);
        if (!record.language)
        {
            this->report(report, std::format("{}: no scripting language runs this kind of file", record.path));
        }
        else if (Result<void> loaded = loadScript(id, record); !loaded)
        {
            this->report(report, loaded.error().message);
        }
        else
        {
            record.loaded = true;
        }
        return record;
    }

    /// @brief Makes the instances of entities' scripts, all of them before the first `onStart`.
    /// @pre No script function is running: `instances` may move, and a script may be loaded.
    void addInstances(std::span<const entt::entity> entities, std::vector<std::string>& report)
    {
        const std::size_t first = instances.size();
        for (const entt::entity entity : entities)
        {
            for (const AssetId id : deps.scene.registry().get<Script>(entity).scripts)
            {
                if (id.isValid()) // not an empty slot in the list
                {
                    instances.push_back(Instance{.entity = entity, .script = id, .record = &require(id, report)});
                }
            }
        }
        indexed = false;
        const std::size_t end = instances.size();
        for (std::size_t i = first; i < end; ++i)
        {
            if (make(instances[i]))
            {
                applyProperties(instances[i], report);
            }
        }
        for (const entt::entity entity : entities)
        {
            checkProperties(entity, first, report);
        }
        for (std::size_t i = first; i < end; ++i)
        {
            // An earlier onStart may have destroyed it; the next phase then drops it.
            if (instances[i].handle == 0 || !deps.scene.contains(instances[i].entity))
            {
                continue;
            }
            if (Result<void> started = call(instances[i], ScriptPhase::Start); !started)
            {
                report.push_back(std::format("{} (in onStart)", started.error().message));
            }
        }
    }

    /// @brief Makes what add() and preload() asked for. What an onStart asks for waits for the next call, so a prefab
    ///        that spawns itself fills the scene step by step instead of never coming back.
    /// @pre No script function is running.
    void flush()
    {
        if (waitingScripts.empty() && waitingEntities.empty())
        {
            return;
        }
        std::vector<std::string> ignored; // logged and kept for errors() already
        for (const AssetId id : std::exchange(waitingScripts, {}))
        {
            static_cast<void>(require(id, ignored));
        }
        std::vector<entt::entity> entities = std::exchange(waitingEntities, {});
        const Scene::Scene::Registry& registry = deps.scene.registry();
        std::erase_if(entities, [&registry](entt::entity entity)
                      { return !registry.valid(entity) || !registry.all_of<Script>(entity); });
        context.delta = 0.0F;
        context.seconds = seconds;
        addInstances(entities, ignored);
    }

    /// @brief One update phase for every running instance; instances of destroyed entities get `onDestroy` and go.
    void runPhase(ScriptPhase phase, float delta)
    {
        flush();
        context.delta = delta;
        context.seconds = seconds;
        // By index: scripts may create entities, but add() waits, so nothing adds instances while a phase runs.
        for (std::size_t i = 0; i < instances.size(); ++i)
        {
            Instance& instance = instances[i];
            if (instance.handle == 0 || instance.gone)
            {
                continue;
            }
            if (!deps.scene.contains(instance.entity))
            {
                if (!instance.stopped)
                {
                    static_cast<void>(call(instance, ScriptPhase::Destroy));
                }
                release(instance);
                instance.gone = true;
                continue;
            }
            if (!instance.stopped)
            {
                static_cast<void>(call(instance, phase));
            }
        }
        if (std::erase_if(instances, [](const Instance& instance) { return instance.gone; }) != 0)
        {
            indexed = false;
        }
        flush();
    }

    ScriptSceneDeps deps;
    ApiContext context;
#if MEOW2_SCRIPTING_LUA
    std::unique_ptr<LuaRuntime> lua; ///< Before the instances that point into it go (they're plain handles).
#endif
    std::unique_ptr<DotNetRuntime> dotnet; ///< Made at a run's first C# script (startDotNet()).
    std::map<AssetId, ScriptFile> scripts; ///< By ID: reports list scripts in a stable order.
    std::vector<Instance> instances;       ///< In EntityId order, then list order.
    double seconds = 0.0;                  ///< Played since build().
    std::vector<std::string> errors;       ///< The latest errors, oldest first (errors()).
    std::unordered_map<entt::entity, std::vector<std::size_t>> byEntityIndex; ///< instancesByEntity().
    std::vector<entt::entity> waitingEntities;                                ///< From add(), until flush().
    std::vector<AssetId> waitingScripts;                                      ///< From preload(), until flush().
    bool indexed = false; ///< Whether `byEntityIndex` matches `instances`.
};

ScriptScene::ScriptScene(ScriptSceneDeps deps)
    : m_impl(std::make_unique<Impl>(std::move(deps)))
{
}

ScriptScene::~ScriptScene()
{
    shutdown();
}

std::vector<std::string> ScriptScene::build()
{
    shutdown();
    Impl& impl = *m_impl;
    impl.scripts.clear();
    impl.errors.clear();
    impl.seconds = 0.0;
#if MEOW2_SCRIPTING_LUA
    impl.lua =
        std::make_unique<LuaRuntime>(impl.context, impl.deps.readFile); // a fresh state: nothing left from the last run
#endif
    impl.dotnet.reset(); // a fresh session too, made again at the first C# script
    std::vector<std::string> report;

    // The entities in EntityId order (transient ones after, by handle), so every run calls them in the same order.
    Scene::Scene::Registry& registry = impl.deps.scene.registry();
    std::vector<entt::entity> entities;
    for (const auto [entity, script] : registry.view<const Script>().each())
    {
        entities.push_back(entity);
    }
    const auto key = [&registry](entt::entity entity)
    {
        const auto* id = registry.try_get<Scene::IdComponent>(entity);
        return std::tuple{id == nullptr, id != nullptr ? id->id.uuid() : Uuid{}, entt::to_integral(entity)};
    };
    std::ranges::sort(entities, [&](entt::entity a, entt::entity b) { return key(a) < key(b); });

    impl.context.delta = 0.0F;
    impl.context.seconds = 0.0;
    impl.addInstances(entities, report);
    return report;
}

void ScriptScene::add(std::span<const entt::entity> entities)
{
    m_impl->waitingEntities.insert(m_impl->waitingEntities.end(), entities.begin(), entities.end());
}

void ScriptScene::preload(std::span<const AssetId> scripts)
{
    m_impl->waitingScripts.insert(m_impl->waitingScripts.end(), scripts.begin(), scripts.end());
}

void ScriptScene::fixedUpdate(float seconds)
{
    m_impl->runPhase(ScriptPhase::FixedUpdate, seconds);
    m_impl->seconds += static_cast<double>(seconds);
}

void ScriptScene::dispatchUiEvents(std::span<const GameUi::UiEvent> events)
{
    Impl& impl = *m_impl;
    if (impl.instances.empty() || events.empty())
    {
        return;
    }
    const auto& byEntity = impl.instancesByEntity();
    impl.context.seconds = impl.seconds;
    for (const GameUi::UiEvent& event : events)
    {
        switch (event.kind)
        {
            case GameUi::UiEventKind::Click:
                impl.notify(byEntity, event.entity, "onClick", {});
                break;
            case GameUi::UiEventKind::ValueChanged:
            {
                const std::array<ScriptValue, 1> value{ScriptValue{event.value}};
                impl.notify(byEntity, event.entity, "onValueChanged", value);
                break;
            }
            case GameUi::UiEventKind::TextChanged:
            case GameUi::UiEventKind::Submit:
            {
                const std::array<ScriptValue, 1> text{ScriptValue{event.text}};
                impl.notify(byEntity, event.entity,
                            event.kind == GameUi::UiEventKind::Submit ? "onSubmit" : "onTextChanged", text);
                break;
            }
            case GameUi::UiEventKind::Copy:
                break; // for the app's clipboard, not scripts
        }
    }
}

void ScriptScene::dispatchAnimationEvents(std::span<const Animation::AnimationEvent> events)
{
    Impl& impl = *m_impl;
    if (impl.instances.empty() || events.empty())
    {
        return;
    }
    const auto& byEntity = impl.instancesByEntity();
    impl.context.seconds = impl.seconds;
    // A copy: a callback may play another animation, and what it's told of must not depend on that.
    const std::vector<Animation::AnimationEvent> happened{events.begin(), events.end()};
    for (const Animation::AnimationEvent& event : happened)
    {
        const std::array<ScriptValue, 1> name{ScriptValue{event.name}};
        impl.notify(byEntity, event.entity,
                    event.kind == Animation::AnimationEventKind::End ? "onAnimationEnd" : "onAnimationEvent", name);
    }
}

void ScriptScene::dispatchLightning()
{
    Impl& impl = *m_impl;
    if (impl.instances.empty() || impl.deps.nebulas == nullptr || impl.deps.nebulas->strikes().empty())
    {
        return;
    }
    const auto& byEntity = impl.instancesByEntity();
    impl.context.seconds = impl.seconds;
    // A copy: a callback may change the scene, and what it's told of must not depend on that.
    const std::span<const Effects::LightningStrike> strikes = impl.deps.nebulas->strikes();
    const std::vector<Effects::LightningStrike> happened{strikes.begin(), strikes.end()};
    for (const Effects::LightningStrike& strike : happened)
    {
        const bool there = impl.deps.scene.registry().valid(strike.nebula);
        const std::array<ScriptValue, 3> arguments{
            ScriptValue{std::vector<double>{static_cast<double>(strike.point.x), static_cast<double>(strike.point.y),
                                            static_cast<double>(strike.point.z)}},
            ScriptValue{static_cast<double>(strike.strength)},
            there ? ScriptValue{ScriptEntity{strike.nebula}} : ScriptValue{}};
        impl.notify(byEntity, strike.target, "onLightning", arguments);
    }
}

void ScriptScene::dispatchPhysicsEvents()
{
    Impl& impl = *m_impl;
    impl.flush(); // what a behaviour tree spawned hears of its first touch
    const ScriptPhysics& physics = impl.deps.physics;
    if (impl.instances.empty() || (physics.world == nullptr && physics.world2D == nullptr))
    {
        return;
    }
    const auto& byEntity = impl.instancesByEntity();
    // A body whose entity is gone reaches the script as nil (notify() checks again before each call).
    const auto entityValue = [](entt::entity entity)
    {
        return entity == entt::null ? ScriptValue{} : ScriptValue{ScriptEntity{entity}};
    };
    impl.context.seconds = impl.seconds;
    // Both entities hear about each event; the normal is flipped for B, so it always points away from the listener.
    const auto contact =
        [&](entt::entity a, entt::entity b, bool begin, std::vector<double> point, std::vector<double> normal)
    {
        if (begin)
        {
            std::vector<double> flipped = normal;
            for (double& component : flipped)
            {
                component = -component;
            }
            const std::array<ScriptValue, 3> forA{entityValue(b), ScriptValue{point}, ScriptValue{std::move(normal)}};
            impl.notify(byEntity, a, "onCollisionEnter", forA);
            const std::array<ScriptValue, 3> forB{entityValue(a), ScriptValue{std::move(point)},
                                                  ScriptValue{std::move(flipped)}};
            impl.notify(byEntity, b, "onCollisionEnter", forB);
        }
        else
        {
            const std::array<ScriptValue, 1> forA{entityValue(b)};
            impl.notify(byEntity, a, "onCollisionExit", forA);
            const std::array<ScriptValue, 1> forB{entityValue(a)};
            impl.notify(byEntity, b, "onCollisionExit", forB);
        }
    };
    const auto sensor = [&](entt::entity trigger, entt::entity other, bool begin)
    {
        const char* function = begin ? "onTriggerEnter" : "onTriggerExit";
        const std::array<ScriptValue, 1> forTrigger{entityValue(other)};
        impl.notify(byEntity, trigger, function, forTrigger);
        const std::array<ScriptValue, 1> forOther{entityValue(trigger)};
        impl.notify(byEntity, other, function, forOther);
    };
    if (physics.world != nullptr)
    {
        const Physics::PhysicsWorld& world = *physics.world;
        for (const Physics::ContactEvent& event : world.contactEvents())
        {
            const Math::Vec3& p = event.point;
            contact(impl.entityOf(world, event.bodyA), impl.entityOf(world, event.bodyB),
                    event.type == Physics::EventType::Begin,
                    {static_cast<double>(p.x), static_cast<double>(p.y), static_cast<double>(p.z)},
                    {static_cast<double>(event.normal.x), static_cast<double>(event.normal.y),
                     static_cast<double>(event.normal.z)});
        }
        for (const Physics::SensorEvent& event : world.sensorEvents())
        {
            sensor(impl.entityOf(world, event.sensor), impl.entityOf(world, event.other),
                   event.type == Physics::EventType::Begin);
        }
    }
    if (physics.world2D != nullptr)
    {
        const Physics2D::PhysicsWorld2D& world = *physics.world2D;
        for (const Physics2D::ContactEvent& event : world.contactEvents())
        {
            contact(impl.entityOf(world, event.bodyA), impl.entityOf(world, event.bodyB),
                    event.type == Physics2D::EventType::Begin,
                    {static_cast<double>(event.point.x), static_cast<double>(event.point.y)},
                    {static_cast<double>(event.normal.x), static_cast<double>(event.normal.y)});
        }
        for (const Physics2D::SensorEvent& event : world.sensorEvents())
        {
            sensor(impl.entityOf(world, event.sensor), impl.entityOf(world, event.other),
                   event.type == Physics2D::EventType::Begin);
        }
    }
}

Result<std::vector<ScriptProperty>> describeScript(const ScriptSource& source, const ReadScriptFile& readFile,
                                                   DotNetLibrary* dotnet)
{
    const std::optional<ScriptLanguage> language = scriptLanguageOf(source.path);
    if (!language)
    {
        return fail(ErrorCode::Unsupported,
                    std::format("{}: no scripting language runs this kind of file", source.path));
    }
    switch (*language)
    {
        case ScriptLanguage::Lua:
#if MEOW2_SCRIPTING_LUA
            return LuaRuntime::describe(source.path, source.text, readFile);
#else
            break;
#endif
        case ScriptLanguage::CSharp:
            if (dotnet == nullptr)
            {
                return fail(ErrorCode::Unsupported, std::format("{}: this app runs no C# scripts", source.path));
            }
            return DotNetRuntime::describe(*dotnet, source.path, source.text);
    }
    static_cast<void>(readFile);
    return fail(ErrorCode::Unsupported, std::format("{}: this build has no {}", source.path, languageName(*language)));
}

Result<std::optional<ScriptValue>> ScriptScene::callFunction(entt::entity entity, std::string_view function,
                                                             std::span<const ScriptValue> arguments, float seconds)
{
    Impl& impl = *m_impl;
    if (!impl.deps.scene.contains(entity))
    {
        return fail(ErrorCode::Cancelled, "the entity was destroyed");
    }
    const auto& byEntity = impl.instancesByEntity();
    const auto found = byEntity.find(entity);
    if (found == byEntity.end())
    {
        return std::optional<ScriptValue>{};
    }
    impl.context.delta = seconds;
    impl.context.seconds = impl.seconds;
    bool unknown = false;
    for (const std::size_t i : found->second)
    {
        Instance& instance = impl.instances[i];
        if (instance.handle == 0 || instance.stopped || instance.gone)
        {
            unknown = true;
            continue;
        }
        Result<std::optional<ScriptValue>> result = impl.callForValue(instance, function, arguments);
        if (!result || result->has_value())
        {
            return result;
        }
    }
    if (unknown)
    {
        return fail(ErrorCode::Cancelled, "a script of the entity isn't running");
    }
    return std::optional<ScriptValue>{};
}

void ScriptScene::update(float seconds)
{
    m_impl->runPhase(ScriptPhase::Update, seconds);
}

std::vector<std::string> ScriptScene::reloadChanged()
{
    Impl& impl = *m_impl;
    std::vector<std::string> report;
    // A changed `require`d file: its old value is cached in every script that required it, so all load again.
    bool reloadAll = false;
#if MEOW2_SCRIPTING_LUA
    reloadAll = impl.lua != nullptr && impl.lua->dropChangedRequires();
#endif
    for (auto& [id, record] : impl.scripts)
    {
        Result<ScriptSource> source =
            impl.deps.sourceOf ? impl.deps.sourceOf(id) : Result<ScriptSource>{fail(ErrorCode::Unsupported)};
        if (!source)
        {
            // Said once, not every time it's polled.
            if (record.readError != source.error().message)
            {
                record.readError = source.error().message;
                impl.report(report, std::format("{} can't be read: {}", record.path, record.readError));
            }
            continue;
        }
        record.readError.clear();
        if (!reloadAll && source->text == record.text && source->image == record.image && source->path == record.path)
        {
            continue;
        }
        record.path = std::move(source->path);
        record.text = std::move(source->text);
        record.image = std::move(source->image);
        record.language = scriptLanguageOf(record.path);
        if (!record.language)
        {
            impl.report(report, std::format("{}: no scripting language runs this kind of file", record.path));
            continue;
        }
        if (Result<void> loaded = impl.loadScript(id, record); !loaded)
        {
            impl.report(report, std::format("{} (the script runs on as it was)", loaded.error().message));
            continue;
        }
        record.loaded = true;
        MEOW2_LOG_INFO(impl.deps.log, "Reloaded {}", record.path);
        // Stopped instances run again; ones its earlier version couldn't make are made now, and start.
        for (Instance& instance : impl.instances)
        {
            if (instance.script != id || instance.gone)
            {
                continue;
            }
            instance.stopped = false;
            if (instance.handle == 0 && impl.deps.scene.contains(instance.entity) && impl.make(instance))
            {
                impl.applyProperties(instance, report);
                impl.context.seconds = impl.seconds;
                if (Result<void> started = impl.call(instance, ScriptPhase::Start); !started)
                {
                    report.push_back(std::format("{} (in onStart)", started.error().message));
                }
            }
        }
    }
    return report;
}

void ScriptScene::shutdown()
{
    Impl& impl = *m_impl;
    for (Instance& instance : impl.instances)
    {
        if (instance.handle != 0 && !instance.stopped && !instance.gone)
        {
            static_cast<void>(impl.call(instance, ScriptPhase::Destroy));
        }
        impl.release(instance);
    }
    impl.instances.clear();
    impl.waitingEntities.clear();
    impl.waitingScripts.clear();
    impl.indexed = false;
}

std::size_t ScriptScene::instanceCount() const
{
    return static_cast<std::size_t>(
        std::ranges::count_if(m_impl->instances, [](const Instance& instance) { return instance.handle != 0; }));
}

std::size_t ScriptScene::stoppedCount() const
{
    return static_cast<std::size_t>(std::ranges::count_if(m_impl->instances, [](const Instance& instance)
                                                          { return instance.handle != 0 && instance.stopped; }));
}

std::size_t ScriptScene::scriptCount() const
{
    return m_impl->scripts.size();
}

double ScriptScene::seconds() const
{
    return m_impl->seconds;
}

std::span<const std::string> ScriptScene::errors() const
{
    return m_impl->errors;
}
} // namespace Meow2::Scripting
