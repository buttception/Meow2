#pragma once

/// @file
/// @brief LuaRuntime: one Lua state that loads `.lua` scripts and runs their instances (private to Scripting).

#include <Meow2/Core/Id/Uuid.h>
#include <Meow2/Core/Result.h>
#include <Meow2/Scripting/ScriptApi.h>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string_view>

namespace Meow2::Scripting
{
/// @brief The Lua language for ScriptScene: one Lua 5.4 state with scriptApi() bound in it.
///
/// - **Scripts** return a table of functions (a module). Every instance is a table of its own with an `entity` field,
///   whose metatable reads missing keys from the module: functions and default values come from the module, state
///   assigned to `self` stays per instance. load() again replaces the module behind that metatable, so instances keep
///   their state and get the new functions (hot reload).
/// - **The API:** every function of scriptApi() is a global table's function (`scene.find`, `input.isDown`, ...);
///   the `entity` module's are methods of entities (`self.entity:get(...)`). Arguments and results convert between
///   Lua values and ScriptValue; vectors and colours are lists (`{1, 2, 3}`; `{x = 1, y = 2, z = 3}` is read too).
/// - **Sandbox:** only the base, string, table, math, utf8 and coroutine libraries, without `dofile`, `loadfile` and
///   `load`: scripts reach files, the OS and other code only through the API. `print` writes to the log.
/// - **Errors** carry the script's path and line (chunks are named after their path).
/// - **Memory:** every allocation of the state is counted under MemTag::Scripting.
/// @par Thread safety
/// Not thread-safe: the thread that owns the scene.
class LuaRuntime
{
public:
    /// @brief An empty state with the API bound.
    /// @param context What API calls work on; ScriptScene updates it before each call. Must outlive the runtime.
    explicit LuaRuntime(ApiContext& context);

    /// @brief Closes the state: every instance and module goes.
    ~LuaRuntime();

    LuaRuntime(const LuaRuntime&) = delete;            ///< Not copyable: owns a Lua state.
    LuaRuntime& operator=(const LuaRuntime&) = delete; ///< Not copyable.

    /// @brief Runs a script's file and keeps the table it returns as the script's module (replacing the one loaded
    ///        before, for its instances too).
    /// @param script The script asset.
    /// @param path   Its path, for messages (`path:line: ...`).
    /// @param text   Its source.
    /// @return Nothing, or the syntax or runtime error (with path and line), or that it returned no table; the module
    ///         loaded before stays.
    Result<void> load(AssetId script, std::string_view path, std::string_view text);

    /// @brief Makes an instance of a loaded script for an entity.
    /// @param script The script (load()ed).
    /// @param entity The entity it drives (its `self.entity`).
    /// @return The instance's handle, or NotFound for a script that isn't loaded.
    Result<std::uint32_t> instantiate(AssetId script, entt::entity entity);

    /// @brief Calls a phase's function of an instance (with the context's delta for the update phases); nothing when
    ///        it has none.
    /// @param instance The instance.
    /// @param phase    Which function.
    /// @return Nothing, or the error it raised (with path and line).
    Result<void> call(std::uint32_t instance, ScriptPhase phase);

    /// @brief Drops an instance.
    /// @param instance The instance; unknown ones are ignored.
    void release(std::uint32_t instance);

    /// @brief How much memory the state uses.
    /// @return Bytes.
    [[nodiscard]] std::size_t usedBytes() const;

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};
} // namespace Meow2::Scripting
