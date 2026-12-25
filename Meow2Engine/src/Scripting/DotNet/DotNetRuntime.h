#pragma once

/// @file
/// @brief DotNetRuntime: one ScriptScene run's C# scripts, in the process's .NET runtime (private to Scripting).

#include <Meow2/Core/Id/Uuid.h>
#include <Meow2/Core/Result.h>
#include <Meow2/Scripting/DotNetLibrary.h>
#include <Meow2/Scripting/ScriptApi.h>
#include <Meow2/Scripting/ScriptScene.h>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace Meow2::Scripting
{
/// @brief The C# language for ScriptScene: a session of the managed host in DotNetLibrary's runtime, with
///        scriptApi() bound as generated C# classes. The same methods as LuaRuntime.
///
/// - **Scripts** are classes deriving from `Meow2.Script`, each file compiled by Roslyn into its own collectible
///   assembly; load() again compiles the new code and moves every instance to it, field values kept by name (hot
///   reload).
/// - **Functions** are called by their engine names in PascalCase (`onUpdate` → `OnUpdate(float)`); trailing
///   parameters may be left off.
/// - **Properties** are a class's public, non-readonly fields of plain types (bool, numbers, text, arrays, vectors).
/// - **Not sandboxed:** C# reaches the whole .NET library (files, network); scripts are trusted like the game's own
///   code. Its garbage-collected heap isn't counted under a MemTag.
/// @par Thread safety
/// Not thread-safe: the thread that owns the scene.
class DotNetRuntime
{
public:
    /// @brief A session in a started library.
    /// @param context What API calls work on; ScriptScene updates it before each call. Must outlive the runtime.
    /// @param library The started DotNetLibrary. Must outlive the runtime.
    /// @pre `library.start()` succeeded.
    DotNetRuntime(ApiContext& context, DotNetLibrary& library);

    /// @brief Drops the session: every instance and script.
    ~DotNetRuntime();

    DotNetRuntime(const DotNetRuntime&) = delete;            ///< Not copyable: owns a managed session.
    DotNetRuntime& operator=(const DotNetRuntime&) = delete; ///< Not copyable.

    /// @brief Compiles a script and makes it the script's code (its instances move to it).
    /// @param script The script asset.
    /// @param path   Its path, for messages (`path:line: ...`).
    /// @param text   Its source.
    /// @return Nothing, or the compile or runtime error (with path and line); the code loaded before stays.
    Result<void> load(AssetId script, std::string_view path, std::string_view text);

    /// @brief Loads a script compiled before (DotNetLibrary::compile(), a packed game) and makes it the script's code.
    /// @param script The script asset.
    /// @param path   Its path, for messages.
    /// @param image  Its assembly.
    /// @return Nothing, or why it doesn't load (not an assembly, no script class, its constructor's error).
    Result<void> loadImage(AssetId script, std::string_view path, std::span<const std::byte> image);

    /// @brief Makes an instance of a loaded script for an entity.
    /// @param script The script (load()ed).
    /// @param entity The entity it drives (its `Entity`).
    /// @return The instance's handle, or why it couldn't be made (its constructor's error).
    Result<std::uint32_t> instantiate(AssetId script, entt::entity entity);

    /// @brief Calls a phase's function of an instance (with the context's delta for the update phases); nothing when
    ///        it has none.
    /// @param instance The instance.
    /// @param phase    Which function.
    /// @return Nothing, or the error it raised (with path and line).
    Result<void> call(std::uint32_t instance, ScriptPhase phase);

    /// @brief Calls a function of an instance by its engine name with arguments; nothing when it has none.
    /// @param instance  The instance.
    /// @param function  The function's engine name (e.g. `onCollisionEnter`).
    /// @param arguments What it gets.
    /// @return Nothing, or the error it raised (with path and line).
    Result<void> call(std::uint32_t instance, std::string_view function, std::span<const ScriptValue> arguments);

    /// @brief As call(), for a function that answers.
    /// @param instance  The instance.
    /// @param function  The function's engine name (e.g. `patrol` calls `Patrol`).
    /// @param arguments What it gets.
    /// @return What it returned (nil for a void method), nothing when it has no such function, or the error it raised;
    ///         also an error when it returned something the engine can't take.
    Result<std::optional<ScriptValue>> callForValue(std::uint32_t instance, std::string_view function,
                                                    std::span<const ScriptValue> arguments);

    /// @brief A property's default (its value in a fresh object of the script's class).
    /// @param script The script.
    /// @param name   The property's name.
    /// @return The value, or nothing when the script has no such property (or isn't loaded).
    [[nodiscard]] std::optional<ScriptValue> moduleValue(AssetId script, std::string_view name) const;

    /// @brief Sets an instance's property; a value its field can't hold is ignored.
    /// @param instance The instance; unknown ones are ignored.
    /// @param name     The property's name.
    /// @param value    The value.
    void setField(std::uint32_t instance, std::string_view name, const ScriptValue& value);

    /// @brief A script's properties (describeScript()): compiles it and reads a fresh object's fields, without a scene.
    /// @param library The library; started here if it wasn't.
    /// @param path    Its path, for messages.
    /// @param text    Its source.
    /// @return The properties sorted by name, or why it doesn't compile (or why C# can't run).
    [[nodiscard]] static Result<std::vector<ScriptProperty>> describe(DotNetLibrary& library, std::string_view path,
                                                                      std::string_view text);

    /// @brief Drops an instance.
    /// @param instance The instance; unknown ones are ignored.
    void release(std::uint32_t instance);

    /// @brief How much managed memory is in use: the whole process's GC heap, shared by every session.
    /// @return Bytes.
    [[nodiscard]] std::size_t usedBytes() const;

    /// @brief What the managed host calls for an API function (NativeApi::callApi): decodes the arguments, calls
    ///        scriptApi()[function] on the runtime's context, and encodes the result or the error. Never throws.
    /// @param runtime      The DotNetRuntime's Impl, as given to the session.
    /// @param function     The function's index in scriptApi().
    /// @param arguments    The encoded arguments.
    /// @param length       Their bytes.
    /// @param result       [out] The encoded result (1) or the error's UTF-8 text (0), valid until the next call.
    /// @param resultLength [out] Its bytes.
    /// @return 1 on success, 0 with an error.
    static std::int32_t callApiFromDotNet(void* runtime, std::int32_t function, const std::uint8_t* arguments,
                                          std::int32_t length, const std::uint8_t** result, std::int32_t* resultLength);

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};
} // namespace Meow2::Scripting
