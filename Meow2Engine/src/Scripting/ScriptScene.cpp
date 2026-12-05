/// @file
/// @brief ScriptScene (ScriptScene.h): the languages side by side, instances, phases, errors and hot reload.

#include <Meow2/Scripting/ScriptApi.h>
#include <Meow2/Scripting/ScriptScene.h>

#if MEOW2_SCRIPTING_LUA
#include "Scripting/Lua/LuaRuntime.h"
#endif

#include <algorithm>
#include <format>
#include <map>
#include <tuple>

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
    switch (language)
    {
        case ScriptLanguage::Lua:
            return "Lua";
    }
    return "?";
}

/// @brief How many errors errors() keeps.
constexpr std::size_t c_maxErrors = 100;

/// @brief One script read for the scene. Plain data.
struct ScriptRecord
{
    std::optional<ScriptLanguage> language{}; ///< By its extension; nothing for an unknown one.
    std::string path;                         ///< Its path (the asset ID until it's read).
    std::string text;                         ///< Its source as last read.
    bool loaded = false;                      ///< Its module loaded once (a later failed reload keeps it).
    std::string readError;                    ///< Why it couldn't be read last time ("" when it could).
};

/// @brief One script on one entity. Plain data.
struct Instance
{
    entt::entity entity = entt::null; ///< The entity it drives.
    AssetId script;                   ///< Its script.
    ScriptRecord* record = nullptr;   ///< Its script's record (map nodes don't move).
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
    return std::nullopt;
}

bool scriptLanguageAvailable(ScriptLanguage language)
{
    switch (language)
    {
        case ScriptLanguage::Lua:
            return MEOW2_SCRIPTING_LUA != 0;
    }
    return false;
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
                  .input = deps.input}
    {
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

    /// @brief Loads a script's text into its language's runtime.
    Result<void> loadScript(AssetId id, ScriptRecord& record)
    {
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
        }
        instance.handle = 0;
    }

    /// @brief One update phase for every running instance; instances of destroyed entities get `onDestroy` and go.
    void runPhase(ScriptPhase phase, float delta)
    {
        context.delta = delta;
        context.seconds = seconds;
        // By index: scripts may create entities, but nothing adds instances while a phase runs.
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
        std::erase_if(instances, [](const Instance& instance) { return instance.gone; });
    }

    ScriptSceneDeps deps;
    ApiContext context;
#if MEOW2_SCRIPTING_LUA
    std::unique_ptr<LuaRuntime> lua; ///< Before the instances that point into it go (they're plain handles).
#endif
    std::map<AssetId, ScriptRecord> scripts; ///< By ID: reports list scripts in a stable order.
    std::vector<Instance> instances;         ///< In EntityId order, then list order.
    double seconds = 0.0;                    ///< Played since build().
    std::vector<std::string> errors;         ///< The latest errors, oldest first (errors()).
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
    impl.lua = std::make_unique<LuaRuntime>(impl.context); // a fresh state: nothing left from the last run
#endif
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

    for (const entt::entity entity : entities)
    {
        for (const AssetId id : registry.get<Script>(entity).scripts)
        {
            if (!id.isValid())
            {
                continue; // an empty slot in the list
            }
            auto [found, added] = impl.scripts.try_emplace(id);
            ScriptRecord& record = found->second;
            if (added)
            {
                record.path = id.uuid().toString();
                Result<ScriptSource> source =
                    impl.deps.sourceOf ? impl.deps.sourceOf(id) : Result<ScriptSource>{fail(ErrorCode::Unsupported)};
                if (!source)
                {
                    record.readError = source.error().message;
                    impl.report(report, std::format("Script {} can't be read: {}", record.path, record.readError));
                }
                else
                {
                    record.path = std::move(source->path);
                    record.text = std::move(source->text);
                    record.language = scriptLanguageOf(record.path);
                    if (!record.language)
                    {
                        impl.report(report,
                                    std::format("{}: no scripting language runs this kind of file", record.path));
                    }
                    else if (Result<void> loaded = impl.loadScript(id, record); !loaded)
                    {
                        impl.report(report, loaded.error().message);
                    }
                    else
                    {
                        record.loaded = true;
                    }
                }
            }
            impl.instances.push_back(Instance{.entity = entity, .script = id, .record = &record});
        }
    }
    for (Instance& instance : impl.instances)
    {
        static_cast<void>(impl.make(instance));
    }
    impl.context.delta = 0.0F;
    impl.context.seconds = 0.0;
    for (Instance& instance : impl.instances)
    {
        if (instance.handle != 0)
        {
            if (Result<void> started = impl.call(instance, ScriptPhase::Start); !started)
            {
                report.push_back(std::format("{} (in onStart)", started.error().message));
            }
        }
    }
    return report;
}

void ScriptScene::fixedUpdate(float seconds)
{
    m_impl->runPhase(ScriptPhase::FixedUpdate, seconds);
    m_impl->seconds += static_cast<double>(seconds);
}

void ScriptScene::update(float seconds)
{
    m_impl->runPhase(ScriptPhase::Update, seconds);
}

std::vector<std::string> ScriptScene::reloadChanged()
{
    Impl& impl = *m_impl;
    std::vector<std::string> report;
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
        if (source->text == record.text && source->path == record.path)
        {
            continue;
        }
        record.path = std::move(source->path);
        record.text = std::move(source->text);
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
