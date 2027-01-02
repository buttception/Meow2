#pragma once

/// @file
/// @brief The script API: one language-neutral table of the functions scripts can call, which every language binds.

#include <Meow2/Core/Id/Uuid.h>
#include <Meow2/Core/Log/Logger.h>
#include <Meow2/Core/Result.h>
#include <Meow2/Math/Types.h>
#include <Meow2/Scene/ComponentRegistry.h>
#include <Meow2/Scene/Scene.h>

#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace Meow2::Input
{
class InputActions;
class InputSystem;
} // namespace Meow2::Input

namespace Meow2::Scene
{
class CameraShake;
class TransformHierarchy;
} // namespace Meow2::Scene

namespace Meow2::Physics
{
class CollisionLayers;
class PhysicsScene;
class PhysicsWorld;
} // namespace Meow2::Physics

namespace Meow2::Physics2D
{
class PhysicsScene2D;
class PhysicsWorld2D;
} // namespace Meow2::Physics2D

namespace Meow2::Time
{
class TimeScale;
} // namespace Meow2::Time

namespace Meow2::Effects
{
class ComputeScene;
class EffectScene;
class NebulaScene;
} // namespace Meow2::Effects

namespace Meow2::Ai
{
class AiScene;
} // namespace Meow2::Ai

namespace Meow2::Navigation
{
class FlightScene;
class NavigationScene;
} // namespace Meow2::Navigation

namespace Meow2::Animation
{
class AnimationLibrary;
class AnimationSystem;
} // namespace Meow2::Animation

namespace Meow2::Audio
{
class AudioScene;
class AudioSystem;
} // namespace Meow2::Audio

namespace Meow2::Scripting
{
/// @brief An entity as scripts see it: the scene's runtime handle, checked on every use (it may have been destroyed).
///        Plain data.
struct ScriptEntity
{
    entt::entity entity = entt::null; ///< The handle.

    /// @brief Entities are equal when their handles are.
    friend bool operator==(const ScriptEntity&, const ScriptEntity&) = default;
};

struct ScriptField;

/// @brief Named values, e.g. where a ray hit (`{entity, point, normal, distance}`): a table in Lua. Plain data.
struct ScriptRecord
{
    std::vector<ScriptField> fields; ///< In the order they were added; names are unique.

    /// @brief Records are equal when their fields are, in order.
    friend bool operator==(const ScriptRecord&, const ScriptRecord&) = default;
};

/// @brief A value passed between a script and the engine, in any language: nothing, a flag, a whole number, a
///        number, text, a list of numbers (a vector, a colour), a list of texts (asset IDs), an entity, a list of
///        entities, a record or a list of records (an inventory).
///
/// The first ones are the scene files' FieldValue, so component fields pass through unchanged.
using ScriptValue =
    std::variant<std::monostate, bool, std::int64_t, double, std::string, std::vector<double>, std::vector<std::string>,
                 ScriptEntity, std::vector<ScriptEntity>, ScriptRecord, std::vector<ScriptRecord>>;

/// @brief One named value of a ScriptRecord. Plain data.
struct ScriptField
{
    std::string name;  ///< Its name (camelCase).
    ScriptValue value; ///< Its value.

    /// @brief Fields are equal when their names and values are.
    friend bool operator==(const ScriptField&, const ScriptField&) = default;
};

/// @brief A record's field by name.
/// @param record The record.
/// @param name   The field's name.
/// @return Its value, or null.
[[nodiscard]] const ScriptValue* findField(const ScriptRecord& record, std::string_view name);

/// @brief Whether a value is or holds an entity, at any depth: it then means nothing once the scene is gone.
/// @param value The value.
/// @return True if it does.
[[nodiscard]] bool holdsEntity(const ScriptValue& value);

/// @brief What a parameter or result of an API function holds.
enum class ValueKind : std::uint8_t
{
    Nil,      ///< Nothing (a function without a result).
    Bool,     ///< True or false.
    Int,      ///< A whole number (a number without a fraction is accepted).
    Number,   ///< A number (a whole number is accepted).
    String,   ///< Text.
    Numbers,  ///< A list of numbers.
    Strings,  ///< A list of texts.
    Entity,   ///< An entity.
    Entities, ///< A list of entities.
    Record,   ///< Named values (ScriptRecord).
    Records,  ///< A list of records.
    Any,      ///< Any value (component fields); for results, possibly nothing.
};

/// @brief A kind's name, for error messages and generated bindings: "nil", "bool", "int", "number", "string",
///        "numbers", "strings", "entity", "entities", "record", "records", "any".
/// @param kind The kind.
/// @return Its name.
[[nodiscard]] std::string_view valueKindName(ValueKind kind);

/// @brief Which script function is running, so the API answers as it should there (key presses in a fixed step are
///        the ones latched for it, techstack §9).
enum class ScriptPhase : std::uint8_t
{
    Start,       ///< `onStart`, once before the first steps.
    FixedUpdate, ///< `onFixedUpdate(dt)`, every fixed step.
    Update,      ///< `onUpdate(dt)`, every frame.
    Destroy,     ///< `onDestroy`, once at the end.
    Physics,     ///< A contact or sensor callback after a physics step (it reads input as a fixed step does).
};

/// @brief The function a phase calls in a script: "onStart", "onFixedUpdate", "onUpdate", "onDestroy"; "" for
///        ScriptPhase::Physics, whose callbacks are named by the event.
/// @param phase The phase.
/// @return The function's name.
[[nodiscard]] std::string_view scriptPhaseFunction(ScriptPhase phase);

/// @brief The physics scripts reach: the 3D and 2D scenes (entity → body) and their worlds (forces, queries). Any may
///        be null (no physics of that kind): queries then find nothing and body functions fail. Plain data.
struct ScriptPhysics
{
    Physics::PhysicsScene* scene = nullptr;       ///< 3D bodies by entity.
    Physics::PhysicsWorld* world = nullptr;       ///< The 3D world (with `scene`).
    Physics2D::PhysicsScene2D* scene2D = nullptr; ///< 2D bodies by entity.
    Physics2D::PhysicsWorld2D* world2D = nullptr; ///< The 2D world (with `scene2D`).
    /// @brief The project's collision layers, which queries name; null: only "Default".
    const Physics::CollisionLayers* layers = nullptr;
};

/// @brief The sound scripts reach: the scene's AudioSources and one-shots (AudioScene), and the voices and buses
///        (AudioSystem). Either may be null (no sound: a build without it): sound functions then do nothing, play
///        returns voice 0 and isPlaying false, so a game runs the same without a sound card. Plain data.
struct ScriptAudio
{
    Audio::AudioScene* scene = nullptr;   ///< `entity:playSound()` and `audio.play()`.
    Audio::AudioSystem* system = nullptr; ///< Voices by id and bus volumes.
};

/// @brief The animation scripts reach: what plays the scene's Animators, and the animations by name. Both or neither
///        may be null (a scene that isn't played by a game session): animation functions then fail. Plain data.
struct ScriptAnimation
{
    Animation::AnimationSystem* system = nullptr;         ///< `entity:playAnimation()` and the like.
    const Animation::AnimationLibrary* library = nullptr; ///< The loaded models' animations.
};

/// @brief Where a prefab's copy goes (`scene.spawn`). Plain data.
struct PrefabPlace
{
    std::optional<Math::Vec3> position{}; ///< Its root's position, in its parent's space; unset: (0, 0, 0).
    std::optional<Math::Quat> rotation{}; ///< Its root's rotation; unset: the prefab's own.
    entt::entity parent = entt::null;     ///< What it goes under; null: nothing.
};

/// @brief The prefabs scripts reach: what makes copies while the game runs. Unset functions (a scene that isn't played
///        by a game session): `scene.spawn` and `scene.preload` fail. Plain data.
struct ScriptPrefabs
{
    /// @brief Makes a copy, with its bodies, sounds and scripts, and returns its root.
    std::function<Result<entt::entity>(AssetId prefab, const PrefabPlace& place)> spawn{};
    /// @brief Loads what a prefab's copies need, so the first one appears without a hitch.
    std::function<Result<void>(AssetId prefab)> preload{};
};

class SaveFiles;

/// @brief The running game scripts reach, across its scenes: changing scenes, values that outlive one, saved games and
///        its end. Unset (a scene played on its own, without a Game::GameRun): the functions that use it fail. Plain
///        data.
struct ScriptGame
{
    /// @brief Asks for another scene once the frame is over. `loading` is a scene to show while it loads: empty for
    ///        none, unset for the project's. Fails at once when either doesn't exist.
    std::function<Result<void>(std::string_view scene, std::optional<std::string> loading)> openScene{};
    std::function<void(bool hold)> holdLoading{}; ///< Whether the next scene waits, once loaded, until this is undone.
    std::function<std::string()> currentScene{};  ///< The playing scene's path in the project; "" for an unsaved one.
    std::function<double()> loadingProgress{};    ///< How much of the next scene is loaded, 0 to 1; 1 when none is.
    std::function<void()> quit{};                 ///< Ends the game once the frame is over.
    ScriptRecord* values = nullptr;               ///< What `game.set` keeps, sorted by name; never an entity.
    SaveFiles* saves = nullptr;                   ///< What `save.*` reads and writes; null: they fail.
};

/// @brief What API functions work on: the scene, its transforms and components, input, time and the log. Set by
///        ScriptScene before each call into a script. Plain data (references).
struct ApiContext
{
    Scene::Scene& scene;                               ///< The entities scripts see.
    Scene::TransformHierarchy& transforms;             ///< Told about transforms scripts change.
    const Scene::ComponentRegistry& components;        ///< Components and fields by name.
    Log::Logger& log;                                  ///< Where `log.*` and errors go.
    Input::InputSystem* input = nullptr;               ///< Keys, mouse and gamepads; null: nothing is ever down.
    Input::InputActions* actions = nullptr;            ///< The project's named actions; null: there are none.
    ScriptPhase phase = ScriptPhase::Start;            ///< The function running.
    float delta = 0.0F;                                ///< This step's seconds (fixed or frame).
    double seconds = 0.0;                              ///< Seconds played so far.
    std::string_view script{};                         ///< The running script's path, for log lines.
    ScriptPhysics physics{};                           ///< What `physics.*` and the body functions use.
    ScriptAudio audio{};                               ///< What `audio.*` and the sound functions use.
    ScriptAnimation animation{};                       ///< What the animation functions use.
    Effects::EffectScene* effects = nullptr;           ///< What the effect functions use; null: they fail.
    Effects::ComputeScene* compute = nullptr;          ///< What an entity's compute functions change; null: they fail.
    Effects::NebulaScene* nebulas = nullptr;           ///< What `nebula.*` asks; null: they fail.
    Time::TimeScale* time = nullptr;                   ///< What `time.slow` and its like change; null: they fail.
    Scene::CameraShake* cameraShake = nullptr;         ///< What `camera.shake` adds to; null: it fails.
    std::function<float()> viewAspect{};               ///< The picture's width / height; unset: 16:9.
    Ai::AiScene* ai = nullptr;                         ///< What the behaviour tree functions use; null: they fail.
    Navigation::NavigationScene* navigation = nullptr; ///< What the navigation functions use; null: they fail.
    Navigation::FlightScene* flight = nullptr;         ///< What the flight functions use; null: they fail.
    ScriptPrefabs prefabs{};                           ///< What `scene.spawn` and `scene.preload` use.
    ScriptGame game{};                                 ///< What `game.*`, `save.*` and `scene.open` use.
};

/// @brief One parameter of an API function. Plain data.
struct ApiParam
{
    std::string_view name;           ///< Its name (camelCase), for generated bindings and errors.
    ValueKind kind = ValueKind::Any; ///< What it takes.
    bool optional = false;           ///< May be left out (only trailing ones): it's nil then.
};

/// @brief Calls an API function with arguments already checked against its parameters (callApi()).
using ApiCall = Result<ScriptValue> (*)(ApiContext& context, std::span<const ScriptValue> arguments);

/// @brief One function scripts can call: where it lives, what it takes and returns, and the code. Plain data.
///
/// Languages bind every function of scriptApi() the same way: as `module.name(...)` (Lua; a static class in C#), and
/// the `entity` module's as methods of entities (`entity:name(...)`), whose first parameter is the entity itself. So
/// a function added here reaches every language without touching its bindings.
struct ApiFunction
{
    std::string_view module;           ///< "entity", "scene", "physics", "navigation", ….
    std::string_view name;             ///< Its name (camelCase).
    std::string_view description;      ///< What it does, for documentation and generated bindings.
    std::vector<ApiParam> params;      ///< What it takes, in order.
    ValueKind result = ValueKind::Nil; ///< What it returns.
    ApiCall call = nullptr;            ///< The code.
};

/// @brief Every function scripts can call.
/// @return The table; it never changes while the program runs.
[[nodiscard]] std::span<const ApiFunction> scriptApi();

/// @brief One function of scriptApi().
/// @param module Its module.
/// @param name   Its name.
/// @return The function, or null.
[[nodiscard]] const ApiFunction* findApi(std::string_view module, std::string_view name);

/// @brief Calls an API function: checks the arguments' count and kinds (a whole number for a number and back, when it
///        has no fraction), then runs it.
/// @param function  The function.
/// @param context   What it works on.
/// @param arguments The arguments.
/// @return Its result, or why it failed (`module.name: ...`), for the language to raise as a script error.
[[nodiscard]] Result<ScriptValue> callApi(const ApiFunction& function, ApiContext& context,
                                          std::span<const ScriptValue> arguments);

/// @brief Reads a script property's value as saved in a Script component (`speed=5`'s `5`), as the kind of the
///        script's default value: `true`/`false`; a whole number; a number; text as it is; numbers separated by
///        commas or spaces (`1, 0, 0`).
/// @param text The saved text.
/// @param kind The default's kind: Bool, Int, Number, String or Numbers.
/// @return The value, or InvalidArgument when the text isn't one of that kind (or the kind can't be saved).
[[nodiscard]] Result<ScriptValue> parsePropertyValue(std::string_view text, ValueKind kind);

/// @brief Writes a property value as parsePropertyValue() reads it: numbers as short as they round-trip.
/// @param value A bool, whole number, number, text or list of numbers.
/// @return The text; "" for other kinds.
[[nodiscard]] std::string formatPropertyValue(const ScriptValue& value);

/// @brief The kind of a value, as API functions and errors name them.
/// @param value The value.
/// @return Its kind (never Any).
[[nodiscard]] ValueKind kindOf(const ScriptValue& value);
} // namespace Meow2::Scripting
