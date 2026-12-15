/// @file
/// @brief DotNetLibrary (DotNetLibrary.h): finds hostfxr, starts the .NET runtime and the managed host.

#include "Scripting/DotNet/DotNetHost.h"

#include "Scripting/DotNet/DotNetRuntime.h"
#include "Scripting/DotNet/DotNetValues.h"

#include <Meow2/Core/Platform.h>
#include <Meow2/Core/Process.h>
#include <Meow2/Scripting/ScriptApi.h>

#include <algorithm>
#include <array>
#include <charconv>
#include <cstring>
#include <format>
#include <string_view>
#include <system_error>
#include <vector>

namespace Meow2::Scripting
{
namespace
{
// hostfxr's C interface (hostfxr.h and coreclr_delegates.h in the .NET SDK's host pack), declared here so the engine
// builds without the SDK's headers. `char_t` is wchar_t on Windows, char elsewhere: std::filesystem::path's own
// character type.
using HostChar = std::filesystem::path::value_type;
using HostFxrHandle = void*;

/// @brief hostfxr_initialize_parameters.
struct HostFxrInitializeParameters
{
    std::size_t size;
    const HostChar* hostPath;
    const HostChar* dotnetRoot;
};

using InitializeForRuntimeConfigFn = std::int32_t (*)(const HostChar* runtimeConfigPath,
                                                      const HostFxrInitializeParameters* parameters,
                                                      HostFxrHandle* handle);
using GetRuntimeDelegateFn = std::int32_t (*)(HostFxrHandle handle, std::int32_t type, void** delegate);
using CloseFn = std::int32_t (*)(HostFxrHandle handle);
using LoadAssemblyAndGetFunctionPointerFn = std::int32_t (*)(const HostChar* assemblyPath, const HostChar* typeName,
                                                             const HostChar* methodName,
                                                             const HostChar* delegateTypeName, void* reserved,
                                                             void** delegate);

/// @brief hostfxr_delegate_type's hdt_load_assembly_and_get_function_pointer.
constexpr std::int32_t c_loadAssemblyAndGetFunctionPointer = 5;

#if MEOW2_PLATFORM_WINDOWS
constexpr std::string_view c_hostFxrName = "hostfxr.dll";
constexpr std::string_view c_dotnetName = "dotnet.exe";
constexpr HostChar c_pathSeparator = L';';
#else
#if MEOW2_PLATFORM_LINUX || MEOW2_PLATFORM_ANDROID
constexpr std::string_view c_hostFxrName = "libhostfxr.so";
#else
constexpr std::string_view c_hostFxrName = "libhostfxr.dylib";
#endif
constexpr std::string_view c_dotnetName = "dotnet";
constexpr HostChar c_pathSeparator = ':';
#endif

/// @brief An environment variable as a path; empty when it isn't set.
std::filesystem::path environmentPath(std::string_view name)
{
    std::optional<std::filesystem::path::string_type> value = environmentVariable(name);
    return value ? std::filesystem::path{std::move(*value)} : std::filesystem::path{};
}

/// @brief A version folder's name as numbers ("10.0.1" → {10, 0, 1}; a pre-release tag is ignored).
std::vector<int> versionOf(const std::string& name)
{
    std::vector<int> parts;
    std::string_view rest = name;
    while (!rest.empty())
    {
        int part = 0;
        const auto [end, error] = std::from_chars(rest.data(), rest.data() + rest.size(), part);
        if (error != std::errc{})
        {
            break;
        }
        parts.push_back(part);
        rest.remove_prefix(static_cast<std::size_t>(end - rest.data()));
        if (rest.empty() || rest.front() != '.')
        {
            break;
        }
        rest.remove_prefix(1);
    }
    return parts;
}

/// @brief The newest hostfxr under a .NET install folder (`<root>/host/fxr/<version>/`), if any.
std::optional<std::filesystem::path> hostFxrIn(const std::filesystem::path& root)
{
    std::error_code error;
    const std::filesystem::path fxr = root / "host" / "fxr";
    if (root.empty() || !std::filesystem::is_directory(fxr, error))
    {
        return std::nullopt;
    }
    std::optional<std::filesystem::path> best;
    std::vector<int> bestVersion;
    for (const auto& entry : std::filesystem::directory_iterator(fxr, error))
    {
        const std::filesystem::path candidate = entry.path() / c_hostFxrName;
        const std::vector<int> version = versionOf(entry.path().filename().string());
        if (std::filesystem::exists(candidate, error) && (!best || version > bestVersion))
        {
            best = candidate;
            bestVersion = version;
        }
    }
    return best;
}

/// @brief Where .NET may be installed, most specific first: DOTNET_ROOT, the `dotnet` on the PATH, the default
///        folders.
std::vector<std::filesystem::path> dotnetRoots()
{
    std::vector<std::filesystem::path> roots;
#if MEOW2_PLATFORM_WINDOWS
    roots.push_back(environmentPath("DOTNET_ROOT_X64"));
#endif
    roots.push_back(environmentPath("DOTNET_ROOT"));
    const std::filesystem::path::string_type path =
        environmentVariable("PATH").value_or(std::filesystem::path::string_type{});
    std::size_t start = 0;
    while (start <= path.size())
    {
        const std::size_t end = std::min(path.find(c_pathSeparator, start), path.size());
        const std::filesystem::path folder = path.substr(start, end - start);
        std::error_code error;
        const std::filesystem::path dotnet = folder / c_dotnetName;
        if (!folder.empty() && std::filesystem::exists(dotnet, error))
        {
            // /usr/bin/dotnet is usually a link into the install folder.
            const std::filesystem::path real = std::filesystem::canonical(dotnet, error);
            roots.push_back(error ? folder : real.parent_path());
        }
        start = end + 1;
    }
#if MEOW2_PLATFORM_WINDOWS
    if (const std::filesystem::path programFiles = environmentPath("ProgramFiles"); !programFiles.empty())
    {
        roots.push_back(programFiles / "dotnet");
    }
#else
    for (const char* folder : {"/usr/share/dotnet", "/usr/lib/dotnet", "/usr/local/share/dotnet", "/opt/dotnet"})
    {
        roots.emplace_back(folder);
    }
    if (const std::filesystem::path home = environmentPath("HOME"); !home.empty())
    {
        roots.push_back(home / ".dotnet");
    }
#endif
    return roots;
}

/// @brief A hostfxr status as text (its codes are HRESULT-like: negative on failure).
std::string statusText(std::int32_t status)
{
    return std::format("0x{:08x}", static_cast<std::uint32_t>(status));
}
} // namespace

namespace DotNet
{
void writeToSink(void* sink, const std::uint8_t* data, std::int32_t length)
{
    if (sink != nullptr && data != nullptr && length > 0)
    {
        static_cast<std::string*>(sink)->append(reinterpret_cast<const char*>(data), static_cast<std::size_t>(length));
    }
}
} // namespace DotNet

Result<void> DotNetLibrary::Impl::startHost()
{
    const std::filesystem::path assembly = folder / "Meow2.Scripting.dll";
    const std::filesystem::path config = folder / "Meow2.Scripting.runtimeconfig.json";
    std::error_code error;
    if (!std::filesystem::exists(assembly, error) || !std::filesystem::exists(config, error))
    {
        return fail(ErrorCode::NotFound,
                    std::format("the C# host isn't there ({} and its runtimeconfig.json)", assembly.string()));
    }
    std::optional<std::filesystem::path> found;
    for (const std::filesystem::path& root : dotnetRoots())
    {
        if ((found = hostFxrIn(root)))
        {
            break;
        }
    }
    if (!found)
    {
        return fail(
            ErrorCode::NotFound,
            "no .NET found: install the .NET 10 runtime (https://dotnet.microsoft.com/download) or set DOTNET_ROOT");
    }
    Result<SharedLibrary> library = SharedLibrary::open(*found);
    if (!library)
    {
        return fail(ErrorCode::NotFound, std::format("{} doesn't load: {}", found->string(), library.error().message));
    }
    const auto initialize =
        reinterpret_cast<InitializeForRuntimeConfigFn>(library->symbol("hostfxr_initialize_for_runtime_config"));
    const auto getDelegate = reinterpret_cast<GetRuntimeDelegateFn>(library->symbol("hostfxr_get_runtime_delegate"));
    const auto close = reinterpret_cast<CloseFn>(library->symbol("hostfxr_close"));
    if (initialize == nullptr || getDelegate == nullptr || close == nullptr)
    {
        return fail(ErrorCode::Unsupported, std::format("{} is too old for hosting", found->string()));
    }

    HostFxrHandle context = nullptr;
    // 0: started; 1 and 2: the runtime was already running in this process (an earlier DotNetLibrary), which is fine.
    const std::int32_t initialized = initialize(config.c_str(), nullptr, &context);
    if (initialized < 0 || context == nullptr)
    {
        if (context != nullptr)
        {
            close(context);
        }
        return fail(ErrorCode::NotFound,
                    std::format("the .NET runtime didn't start ({}): is the .NET 10 runtime installed?",
                                statusText(initialized)));
    }
    void* loader = nullptr;
    const std::int32_t delegated = getDelegate(context, c_loadAssemblyAndGetFunctionPointer, &loader);
    close(context);
    if (delegated < 0 || loader == nullptr)
    {
        return fail(ErrorCode::Unsupported, std::format("the .NET runtime gave no loader ({})", statusText(delegated)));
    }
    const auto loadFunction = reinterpret_cast<LoadAssemblyAndGetFunctionPointerFn>(loader);

    // UNMANAGEDCALLERSONLY_METHOD: the methods are [UnmanagedCallersOnly], called straight through the pointer.
    const auto* unmanagedCallersOnly = reinterpret_cast<const HostChar*>(static_cast<std::intptr_t>(-1));
    const std::filesystem::path typeName{"Meow2.Scripting.Hosting.Exports, Meow2.Scripting"};
    std::string missing;
    const auto get = [&]<class Fn>(Fn& target, const char* method)
    {
        void* pointer = nullptr;
        const std::filesystem::path methodName{method};
        const std::int32_t status = loadFunction(assembly.c_str(), typeName.c_str(), methodName.c_str(),
                                                 unmanagedCallersOnly, nullptr, &pointer);
        if (status < 0 || pointer == nullptr)
        {
            missing += std::format(" {} ({})", method, statusText(status));
        }
        target = reinterpret_cast<Fn>(pointer);
    };
    get(exports.createHost, "CreateHost");
    get(exports.destroyHost, "DestroyHost");
    get(exports.createSession, "CreateSession");
    get(exports.destroySession, "DestroySession");
    get(exports.load, "Load");
    get(exports.instantiate, "Instantiate");
    get(exports.call, "Call");
    get(exports.moduleValue, "ModuleValue");
    get(exports.setField, "SetField");
    get(exports.release, "Release");
    get(exports.describe, "Describe");
    get(exports.usedBytes, "UsedBytes");
    get(exports.createHostFromImage, "CreateHostFromImage");
    get(exports.loadImage, "LoadImage");
    get(exports.compileScript, "CompileScript");
    get(exports.apiImage, "ApiImage");
    get(exports.compilerLoaded, "CompilerLoaded");
    if (!missing.empty())
    {
        return fail(ErrorCode::Unsupported, std::format("the C# host lacks entry points:{}", missing));
    }

    api.callApi = &DotNetRuntime::callApiFromDotNet;
    api.write = &DotNet::writeToSink;
    const std::string description = DotNet::encodeApi(scriptApi());
    std::string hostError;
    // A packed game's API assembly is loaded as it is: nothing compiled, Roslyn never loaded.
    host = packedApi.empty()
               ? exports.createHost(&api, DotNet::bytes(description), DotNet::length(description.size()), &hostError)
               : exports.createHostFromImage(&api, DotNet::bytes(description), DotNet::length(description.size()),
                                             reinterpret_cast<const std::uint8_t*>(packedApi.data()),
                                             DotNet::length(packedApi.size()), &hostError);
    if (host == 0)
    {
        return fail(ErrorCode::Unsupported, std::format("the C# host didn't start: {}", hostError));
    }
    library->keepLoaded(); // the runtime can't be unloaded, so neither can hostfxr
    hostfxr.emplace(std::move(*library));
    MEOW2_LOG_INFO(log, "C# scripting started (.NET through {})", found->string());
    return {};
}

bool dotNetAvailable() noexcept
{
    return MEOW2_SCRIPTING_DOTNET != 0;
}

DotNetLibrary::DotNetLibrary(Log::Logger& log, std::filesystem::path folder, std::vector<std::byte> packedApi)
    : m_impl(std::make_unique<Impl>(Impl{.log = log, .folder = std::move(folder), .packedApi = std::move(packedApi)}))
{
}

namespace
{
/// @brief Bytes a managed entry point wrote to a sink, as a byte vector.
std::vector<std::byte> toBytes(const std::string& written)
{
    std::vector<std::byte> bytes(written.size());
    std::memcpy(bytes.data(), written.data(), written.size());
    return bytes;
}
} // namespace

Result<std::vector<std::byte>> DotNetLibrary::compile(AssetId script, std::string_view path, std::string_view text)
{
    if (Result<void> started = start(); !started)
    {
        return Unexpected<Error>{started.error()};
    }
    std::string written;
    const Uuid& id = script.uuid();
    if (m_impl->exports.compileScript(m_impl->host, id.high(), id.low(), DotNet::bytes(path),
                                      DotNet::length(path.size()), DotNet::bytes(text), DotNet::length(text.size()),
                                      &written) == 0)
    {
        return fail(ErrorCode::InvalidArgument, std::move(written));
    }
    return toBytes(written);
}

Result<std::vector<std::byte>> DotNetLibrary::apiImage()
{
    if (Result<void> started = start(); !started)
    {
        return Unexpected<Error>{started.error()};
    }
    std::string written;
    m_impl->exports.apiImage(m_impl->host, &written);
    if (written.empty())
    {
        return fail(ErrorCode::Unsupported, "the C# host has no API assembly");
    }
    return toBytes(written);
}

bool DotNetLibrary::compilerLoaded() const
{
    return m_impl->host != 0 && m_impl->exports.compilerLoaded() != 0;
}

DotNetLibrary::~DotNetLibrary()
{
    if (m_impl->host != 0)
    {
        m_impl->exports.destroyHost(m_impl->host);
    }
}

Result<void> DotNetLibrary::start()
{
    if (!m_impl->started)
    {
        if constexpr (MEOW2_SCRIPTING_DOTNET == 0)
        {
            m_impl->started =
                Result<void>{fail(ErrorCode::Unsupported, "this build has no C# (MEOW2_SCRIPTING_DOTNET)")};
        }
        else
        {
            m_impl->started = m_impl->startHost();
            if (!*m_impl->started)
            {
                MEOW2_LOG_ERROR(m_impl->log, "C# scripts can't run: {}", m_impl->started->error().message);
            }
        }
    }
    return *m_impl->started;
}

std::filesystem::path DotNetLibrary::defaultFolder()
{
    return executablePath().parent_path() / "dotnet";
}
} // namespace Meow2::Scripting
