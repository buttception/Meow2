#pragma once

/// @file
/// @brief The script API: one language-neutral table of the functions scripts can call, which every language binds.

#include <Meow2/Core/Log/Logger.h>
#include <Meow2/Core/Result.h>
#include <Meow2/Scene/ComponentRegistry.h>
#include <Meow2/Scene/Scene.h>

#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace Meow2::Input
{
class InputSystem;
} // namespace Meow2::Input

namespace Meow2::Scene
{
class TransformHierarchy;
} // namespace Meow2::Scene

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

/// @brief A value passed between a script and the engine, in any language: nothing, a flag, a whole number, a
///        number, text, a list of numbers (a vector, a colour), a list of texts (asset IDs) or an entity.
///
/// It's the scene files' FieldValue plus nothing and entities, so component fields pass through unchanged.
using ScriptValue = std::variant<std::monostate, bool, std::int64_t, double, std::string, std::vector<double>,
                                 std::vector<std::string>, ScriptEntity>;

/// @brief What a parameter or result of an API function holds.
enum class ValueKind : std::uint8_t
{
    Nil,     ///< Nothing (a function without a result).
    Bool,    ///< True or false.
    Int,     ///< A whole number (a number without a fraction is accepted).
    Number,  ///< A number (a whole number is accepted).
    String,  ///< Text.
    Numbers, ///< A list of numbers.
    Strings, ///< A list of texts.
    Entity,  ///< An entity.
    Any,     ///< Any value (component fields); for results, possibly nothing.
};

/// @brief A kind's name, for error messages and generated bindings: "nil", "bool", "int", "number", "string",
///        "numbers", "strings", "entity", "any".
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
};

/// @brief The function a phase calls in a script: "onStart", "onFixedUpdate", "onUpdate", "onDestroy".
/// @param phase The phase.
/// @return The function's name.
[[nodiscard]] std::string_view scriptPhaseFunction(ScriptPhase phase);

/// @brief What API functions work on: the scene, its transforms and components, input, time and the log. Set by
///        ScriptScene before each call into a script. Plain data (references).
struct ApiContext
{
    Scene::Scene& scene;                        ///< The entities scripts see.
    Scene::TransformHierarchy& transforms;      ///< Told about transforms scripts change.
    const Scene::ComponentRegistry& components; ///< Components and fields by name.
    Log::Logger& log;                           ///< Where `log.*` and errors go.
    const Input::InputSystem* input = nullptr;  ///< Keys and mouse buttons; null: nothing is ever down.
    ScriptPhase phase = ScriptPhase::Start;     ///< The function running.
    float delta = 0.0F;                         ///< This step's seconds (fixed or frame).
    double seconds = 0.0;                       ///< Seconds played so far.
    std::string_view script{};                  ///< The running script's path, for log lines.
};

/// @brief One parameter of an API function. Plain data.
struct ApiParam
{
    std::string_view name;           ///< Its name (camelCase), for generated bindings and errors.
    ValueKind kind = ValueKind::Any; ///< What it takes.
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
    std::string_view module;           ///< "entity", "scene", "input", "time" or "log".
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
} // namespace Meow2::Scripting
