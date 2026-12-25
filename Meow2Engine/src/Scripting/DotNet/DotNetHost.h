#pragma once

/// @file
/// @brief The hosted .NET runtime (private to Scripting): hostfxr, the managed host's entry points, and
///        DotNetLibrary's state.

#include <Meow2/Core/Log/Logger.h>
#include <Meow2/Core/Result.h>
#include <Meow2/Core/SharedLibrary.h>
#include <Meow2/Scripting/DotNetLibrary.h>

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>

namespace Meow2::Scripting::DotNet
{
/// @brief The native functions the managed host calls (Native.cs's NativeApi: the same layout). Plain data.
struct NativeApi
{
    /// @brief Calls scriptApi()[function] in a DotNetRuntime with encoded arguments; 1 with the encoded result, 0
    ///        with the error's text, both in the runtime's buffer until its next call.
    std::int32_t (*callApi)(void* runtime, std::int32_t function, const std::uint8_t* arguments, std::int32_t length,
                            const std::uint8_t** result, std::int32_t* resultLength) = nullptr;
    /// @brief Appends bytes to a sink (a `std::string*`).
    void (*write)(void* sink, const std::uint8_t* data, std::int32_t length) = nullptr;
};

/// @brief The managed host's entry points (Exports.cs), with the signatures they're declared with there. Plain data.
struct Exports
{
    std::intptr_t (*createHost)(const NativeApi* api, const std::uint8_t* description, std::int32_t length,
                                void* sink) = nullptr; ///< Generates and compiles the API; 0 with the error.
    void (*destroyHost)(std::intptr_t host) = nullptr; ///< Frees a host.
    std::intptr_t (*createSession)(std::intptr_t host,
                                   void* runtime) = nullptr; ///< A DotNetRuntime's scripts.
    void (*destroySession)(std::intptr_t session) = nullptr; ///< Drops them.
    std::int32_t (*load)(std::intptr_t session, std::uint64_t high, std::uint64_t low, const std::uint8_t* path,
                         std::int32_t pathLength, const std::uint8_t* text, std::int32_t textLength,
                         void* sink) = nullptr; ///< Compiles and loads a script; 0 with the error.
    std::uint32_t (*instantiate)(std::intptr_t session, std::uint64_t high, std::uint64_t low, std::uint32_t entity,
                                 void* sink) = nullptr; ///< An instance; 0 with the error.
    std::int32_t (*call)(std::intptr_t session, std::uint32_t instance, const std::uint8_t* function,
                         std::int32_t functionLength, const std::uint8_t* arguments, std::int32_t argumentsLength,
                         std::int32_t wantsResult, void* sink) = nullptr; ///< Calls a function by name: 1 with the
                                                                          ///< result (if wanted), 2: it has none, 0
                                                                          ///< with the error.
    std::int32_t (*moduleValue)(std::intptr_t session, std::uint64_t high, std::uint64_t low, const std::uint8_t* name,
                                std::int32_t nameLength, void* sink) = nullptr; ///< A property's default; 0: none.
    void (*setField)(std::intptr_t session, std::uint32_t instance, const std::uint8_t* name, std::int32_t nameLength,
                     const std::uint8_t* value, std::int32_t valueLength) = nullptr; ///< Sets a property.
    void (*release)(std::intptr_t session, std::uint32_t instance) = nullptr;        ///< Drops an instance.
    std::int32_t (*describe)(std::intptr_t host, const std::uint8_t* path, std::int32_t pathLength,
                             const std::uint8_t* text, std::int32_t textLength,
                             void* sink) = nullptr; ///< A script's properties; 0 with the error.
    std::int64_t (*usedBytes)() = nullptr;          ///< The GC heap's bytes.
    std::intptr_t (*createHostFromImage)(const NativeApi* api, const std::uint8_t* description, std::int32_t length,
                                         const std::uint8_t* image, std::int32_t imageLength,
                                         void* sink) = nullptr; ///< A host on a packed API; 0 with the error.
    std::int32_t (*loadImage)(std::intptr_t session, std::uint64_t high, std::uint64_t low, const std::uint8_t* path,
                              std::int32_t pathLength, const std::uint8_t* image, std::int32_t imageLength,
                              void* sink) = nullptr; ///< Loads a compiled script; 0 with the error.
    std::int32_t (*compileScript)(std::intptr_t host, std::uint64_t high, std::uint64_t low, const std::uint8_t* path,
                                  std::int32_t pathLength, const std::uint8_t* text, std::int32_t textLength,
                                  void* sink) = nullptr;        ///< A script's assembly; 0 with the errors.
    void (*apiImage)(std::intptr_t host, void* sink) = nullptr; ///< The API's assembly.
    std::int32_t (*compilerLoaded)() = nullptr;                 ///< 1 when Roslyn is loaded.
};

/// @brief Appends bytes to a `std::string` sink; what NativeApi::write points at.
/// @param sink   A `std::string*`.
/// @param data   The bytes.
/// @param length How many.
void writeToSink(void* sink, const std::uint8_t* data, std::int32_t length);

/// @brief Text as the bytes managed entry points take.
/// @param text The text.
/// @return Its first byte.
[[nodiscard]] inline const std::uint8_t* bytes(std::string_view text)
{
    return reinterpret_cast<const std::uint8_t*>(text.data());
}

/// @brief A size as the lengths managed entry points take.
/// @param size The size.
/// @return It as an int32.
[[nodiscard]] inline std::int32_t length(std::size_t size)
{
    return static_cast<std::int32_t>(size);
}
} // namespace Meow2::Scripting::DotNet

namespace Meow2::Scripting
{
/// @brief DotNetLibrary's state: where the host is, and once started, the entry points and the host.
struct DotNetLibrary::Impl
{
    Log::Logger& log;                       ///< Receives what happens.
    std::filesystem::path folder;           ///< Where Meow2.Scripting.dll is.
    std::vector<std::byte> packedApi{};     ///< A packed game's API assembly; empty: generated at start.
    std::optional<Result<void>> started{};  ///< The first start()'s result.
    std::optional<SharedLibrary> hostfxr{}; ///< Kept loaded (the runtime never unloads).
    DotNet::NativeApi api{};                ///< What the host calls back.
    DotNet::Exports exports{};              ///< The host's entry points.
    std::intptr_t host = 0;                 ///< The managed Host, once started.
    std::filesystem::path runtimeFolder{};  ///< The .NET folder it was started from.

    /// @brief Finds hostfxr, starts the runtime, gets the entry points and creates the host.
    Result<void> startHost();
};
} // namespace Meow2::Scripting
