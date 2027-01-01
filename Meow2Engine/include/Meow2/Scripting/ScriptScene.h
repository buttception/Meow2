#pragma once

/// @file
/// @brief ScriptScene: runs the scripts of a scene's Script components while the game plays.

#include <Meow2/Core/Id/Uuid.h>
#include <Meow2/Core/Log/Logger.h>
#include <Meow2/Core/Result.h>
#include <Meow2/GameUi/UiWidgets.h>
#include <Meow2/Scene/ComponentRegistry.h>
#include <Meow2/Scene/Scene.h>
#include <Meow2/Scene/TransformHierarchy.h>
#include <Meow2/Scripting/DotNetLibrary.h>
#include <Meow2/Scripting/ScriptApi.h>
#include <Meow2/Scripting/ScriptComponents.h>

#include <cstddef>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace Meow2::Animation
{
struct AnimationEvent;
} // namespace Meow2::Animation

namespace Meow2::Input
{
class InputActions;
class InputSystem;
} // namespace Meow2::Input

namespace Meow2::Scripting
{
/// @brief The languages scripts can be written in, picked by a script file's extension.
enum class ScriptLanguage : std::uint8_t
{
    Lua,    ///< `.lua`: Lua 5.4 (MEOW2_SCRIPTING_LUA).
    CSharp, ///< `.cs`: C# on .NET (MEOW2_SCRIPTING_DOTNET), through a DotNetLibrary.
};

/// @brief The language of a script file, by its extension (any case).
/// @param path The file's path.
/// @return Its language, or nothing for an extension no language has.
[[nodiscard]] std::optional<ScriptLanguage> scriptLanguageOf(std::string_view path);

/// @brief Whether this build runs a language (its CMake option was on).
/// @param language The language.
/// @return True when scripts in it run.
[[nodiscard]] bool scriptLanguageAvailable(ScriptLanguage language);

/// @brief A language's id in files and commands: `lua` or `csharp` (the project file, MCP).
/// @param language The language.
/// @return Its id.
[[nodiscard]] std::string_view scriptLanguageId(ScriptLanguage language);

/// @brief The language an id names (scriptLanguageId()).
/// @param id The id, exactly as scriptLanguageId() gives it.
/// @return The language, or nothing for an unknown id.
[[nodiscard]] std::optional<ScriptLanguage> scriptLanguageFromId(std::string_view id);

/// @brief A language's name for people: `Lua` or `C#`.
/// @param language The language.
/// @return Its name.
[[nodiscard]] std::string_view scriptLanguageName(ScriptLanguage language);

/// @brief A script's source: its path (for messages: errors say `path:line`) and its text. Plain data.
struct ScriptSource
{
    std::string path; ///< Virtual path, e.g. "project/Assets/Scripts/Spin.lua".
    std::string text; ///< The file's contents (UTF-8); may be empty when `image` is set.
    /// @brief The script compiled when the game was packed (a C# assembly, DotNetLibrary::compile()); empty: `text`
    ///        is compiled. Lua scripts are always run from their text.
    std::vector<std::byte> image{};
};

/// @brief Reads a script asset's source; the app says how (the editor through its AssetManager).
using SourceOfScript = std::function<Result<ScriptSource>(AssetId script)>;

/// @brief Reads a file `require` names, by its virtual path (`project/Assets/Scripts/Util.lua`); the app decides what
///        scripts may read (the editor: only its project).
using ReadScriptFile = std::function<Result<std::string>(std::string_view path)>;

/// @brief One of a script's properties: a top-level value of the table it returns. Plain data.
struct ScriptProperty
{
    std::string name;  ///< Its name.
    ScriptValue value; ///< Its default: a bool, whole number, number, text or list of numbers.
};

/// @brief Lists a script's properties, for the Inspector: runs it in a throwaway sandbox (no API, no scene) and reads
///        the table it returns.
///
/// Properties are the table's values that are flags, numbers, texts or lists of numbers, by name; functions, other
/// tables and names starting with `_` (private by convention) aren't. A top level that runs too long (an endless
/// loop) is stopped.
/// C# scripts are compiled instead: their properties are the public fields of plain types (bool, numbers, text, arrays,
/// vectors) not starting with `_`, with the values a fresh object has.
/// @param source   The script.
/// @param readFile Reads what it `require`s; unset: require fails.
/// @param dotnet   The .NET runtime for C# scripts (started here if it isn't yet); null: C# scripts fail.
/// @return The properties sorted by name, or why the script doesn't load (with file and line), or Unsupported for a
///         language this build doesn't have.
[[nodiscard]] Result<std::vector<ScriptProperty>>
describeScript(const ScriptSource& source, const ReadScriptFile& readFile, DotNetLibrary* dotnet = nullptr);

/// @brief What a ScriptScene works on. Plain data (references); everything must outlive it.
struct ScriptSceneDeps
{
    Scene::Scene& scene;                        ///< The entities, with their Script components.
    Scene::TransformHierarchy& transforms;      ///< Told about transforms scripts change.
    const Scene::ComponentRegistry& components; ///< What scripts can get, set, add and remove by name.
    Log::Logger& log;                           ///< Receives script errors and `log.*`.
    SourceOfScript sourceOf;                    ///< Reads scripts.
    Input::InputSystem* input = nullptr;        ///< What `input.*` reads and changes; null: nothing is ever down.
    Input::InputActions* actions = nullptr;     ///< The actions `input.*` knows by name; null: none.
    ScriptPhysics physics{};                    ///< What scripts' physics functions use; events come from it.
    ScriptAudio audio{};                        ///< What scripts' sound functions use; none: they do nothing.
    ScriptAnimation animation{};                ///< What scripts' animation functions use; none: they fail.
    Effects::EffectScene* effects = nullptr;    ///< What scripts' effect functions use; null: they fail.
    Effects::ComputeScene* compute = nullptr;   ///< What an entity's compute functions change; null: they fail.
    Effects::NebulaScene* nebulas = nullptr;    ///< What `nebula.*` asks; null: they fail.
    Time::TimeScale* time = nullptr;            ///< What `time.slow` and its like change; null: they fail.
    Scene::CameraShake* cameraShake = nullptr;  ///< What `camera.shake` adds to; null: it fails.
    /// @brief Width divided by height of the picture the game is seen in, for `camera.worldToScreen`; unset: 16:9.
    std::function<float()> viewAspect{};
    Ai::AiScene* ai = nullptr; ///< What scripts' behaviour tree functions use; null: they fail.
    /// @brief What scripts' navigation functions use; null: they fail.
    Navigation::NavigationScene* navigation = nullptr;
    Navigation::FlightScene* flight = nullptr; ///< What scripts' flight functions use; null: they fail.
    ScriptPrefabs prefabs{};                   ///< What `scene.spawn` and `scene.preload` use; unset: they fail.
    ScriptGame game{};                         ///< What `game.*`, `save.*` and `scene.open` use; unset: they fail.
    ReadScriptFile readFile{};                 ///< Reads files scripts `require`; unset: require fails.
    DotNetLibrary* dotnet = nullptr;           ///< Runs C# scripts (started at the first one); null: they fail.
    /// @brief The project's one script language (owner decision 2026-12-13): scripts in another are reported and make
    ///        no instances. Unset (a project that hasn't chosen yet): every language runs.
    std::optional<ScriptLanguage> projectLanguage = std::nullopt;
};

/// @brief Runs a scene's scripts: one instance of each script per entity whose Script lists it.
///
/// - **Languages** are picked per script by its file's extension (scriptLanguageOf()); every language this build has
///   runs side by side, unless ScriptSceneDeps::projectLanguage names the project's one. A script in a language the
///   build doesn't have, or not the project's, is reported and skipped.
/// - **build()** reads every script once, makes the instances in EntityId order (then list order), and calls their
///   `onStart`. Then each fixed step calls `onFixedUpdate(dt)` and each frame `onUpdate(dt)`, in the same order;
///   shutdown() (and the destructor) calls `onDestroy`. A function a script doesn't have is skipped.
/// - **Errors** are logged with the script's path and line. A script that doesn't load makes no instances; an
///   instance whose function raises an error stops (no more calls), and the others go on.
/// - **Hot reload:** reloadChanged() reads every script again and runs the changed ones again: their instances keep
///   their state and use the new functions; stopped ones start again, and ones that couldn't be made before are made
///   (and get `onStart`).
/// - **Properties:** a new instance starts with its Script's `properties` over the script's defaults; a name no
///   listed script has, or a value that doesn't read as the default's kind, is reported and the default kept.
/// - **require** reads other files through ScriptSceneDeps::readFile, relative to the requiring file; each runs once
///   per build(). reloadChanged() reloads every script when a required file changed.
/// - **Physics:** with ScriptSceneDeps::physics, scripts push bodies and query the worlds, and
///   dispatchPhysicsEvents() calls their contact and sensor callbacks.
/// - **Entities** destroyed while playing lose their instances (after `onDestroy`). Entities
///   made while playing get theirs through add(): made and started before the next phase. Script components added
///   otherwise don't make instances.
/// - The API scripts call is scriptApi(), the same in every language.
/// @par Thread safety
/// Not thread-safe: the scene's owner thread (the main thread).
class ScriptScene
{
public:
    /// @brief A scene without instances yet.
    /// @param deps What it works on.
    explicit ScriptScene(ScriptSceneDeps deps);

    /// @brief Calls `onDestroy` of the running instances (shutdown()).
    ~ScriptScene();

    ScriptScene(const ScriptScene&) = delete;            ///< Not copyable: owns language runtimes.
    ScriptScene& operator=(const ScriptScene&) = delete; ///< Not copyable.

    /// @brief Loads the scripts, makes the instances and calls their `onStart` (after shutting down any made before).
    /// @return What went wrong, one line each (also logged): scripts that couldn't be read or loaded, unknown
    ///         languages, errors in `onStart`; empty when everything runs.
    std::vector<std::string> build();

    /// @brief Gives entities made while playing their scripts. Safe while a script runs: the instances are made, and
    ///        their `onStart` called, once the running functions are done, before any other function of theirs.
    /// @param entities The new entities; those without a Script are ignored.
    void add(std::span<const entt::entity> entities);

    /// @brief Reads and compiles scripts before an entity needs them, once the running functions are done.
    /// @param scripts The script assets.
    void preload(std::span<const AssetId> scripts);

    /// @brief One fixed step: `onFixedUpdate(seconds)` of every running instance.
    /// @param seconds The step, > 0.
    void fixedUpdate(float seconds);

    /// @brief Calls the contact and sensor callbacks of the last physics step(s), 3D then 2D, on both entities of each
    ///        event, in the worlds' order: `onCollisionEnter(other, point, normal)` (the normal points from this
    ///        entity towards the other), `onCollisionExit(other)`, `onTriggerEnter(other)`, `onTriggerExit(other)`.
    ///        `other` is nil when that entity is gone. Call it after the steps, before the next fixedUpdate().
    void dispatchPhysicsEvents();

    /// @brief Calls `onLightning(point, strength, nebula)` on the scripts of what lightning struck
    ///        (ScriptSceneDeps::nebulas), once per strike. `nebula` is nil when that entity is gone.
    void dispatchLightning();

    /// @brief Calls the game UI's callbacks on each widget's scripts, in order: `onClick()` for a click,
    ///        `onValueChanged(value)` for a toggle (1 or 0), a slider or a drop-down (the chosen index),
    ///        `onTextChanged(text)` and `onSubmit(text)` for an input field. Copy events are left to the app. Widgets
    ///        that are gone are skipped.
    /// @param events From GameUi::UiInteraction this frame.
    void dispatchUiEvents(std::span<const GameUi::UiEvent> events);

    /// @brief Calls the animation callbacks on the scripts of each Animator's entity, in order:
    ///        `onAnimationEvent(name)` for a named moment it passed, `onAnimationEnd(name)` when an animation that
    ///        doesn't loop ended.
    /// @param events AnimationSystem::events(), after its update().
    void dispatchAnimationEvents(std::span<const Animation::AnimationEvent> events);

    /// @brief Calls a function of an entity's scripts that answers, as behaviour trees do: the first running instance
    ///        (in the Script's order) that has it. It sees input as `onFixedUpdate` does.
    /// @param entity    The entity.
    /// @param function  The function's name, e.g. `patrol` (`Patrol` in C#).
    /// @param arguments What it gets.
    /// @param seconds   The step's time.
    /// @return What it returned (nil for nothing), or nothing when no script of the entity has it. An error when it
    ///         raised one (logged, and that instance stops, as after an error in `onUpdate`), and
    ///         ErrorCode::Cancelled when a script that may have it has stopped or didn't load.
    Result<std::optional<ScriptValue>> callFunction(entt::entity entity, std::string_view function,
                                                    std::span<const ScriptValue> arguments, float seconds);

    /// @brief One frame: `onUpdate(seconds)` of every running instance.
    /// @param seconds The frame's time.
    void update(float seconds);

    /// @brief Reads every script again and reloads the ones whose text changed (see the class description).
    /// @return What went wrong, one line each (also logged); empty when every changed script loaded.
    std::vector<std::string> reloadChanged();

    /// @brief Calls `onDestroy` of every running instance and drops them all.
    void shutdown();

    /// @brief How many instances there are (running or stopped).
    /// @return The count.
    [[nodiscard]] std::size_t instanceCount() const;

    /// @brief How many instances stopped after an error.
    /// @return The count.
    [[nodiscard]] std::size_t stoppedCount() const;

    /// @brief How many different scripts were read.
    /// @return The count.
    [[nodiscard]] std::size_t scriptCount() const;

    /// @brief Seconds played: the sum of fixedUpdate()'s steps since build().
    /// @return The seconds.
    [[nodiscard]] double seconds() const;

    /// @brief The latest errors since build() (the last 100), oldest first: what couldn't be read or loaded and what
    ///        scripts raised, each with its script's path and line, as logged. For agents (`play.state`) and tests.
    /// @return The errors; valid until the next call that changes them.
    [[nodiscard]] std::span<const std::string> errors() const;

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};
} // namespace Meow2::Scripting
