/// @file
/// @brief Finding a .NET runtime on disk (DotNetRuntimeFiles.h).

#include "Meow2/Scripting/DotNetRuntimeFiles.h"

#include <Meow2/Core/Platform.h>
#include <Meow2/Core/Process.h>

#include <algorithm>
#include <charconv>
#include <cstddef>
#include <format>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace Meow2::Scripting
{
namespace
{
using HostChar = std::filesystem::path::value_type;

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

/// @brief The version folder with the highest version in a folder.
/// @param folder Holds one folder per version.
/// @param needed A file each version folder must hold to count.
/// @param major  Only versions of this major; nothing: any.
std::optional<std::filesystem::path> newestVersion(const std::filesystem::path& folder, std::string_view needed,
                                                   std::optional<int> major)
{
    std::error_code error;
    std::optional<std::filesystem::path> best;
    std::vector<int> bestVersion;
    // Made once, not in the condition below: MSVC's optimiser loses track of a temporary path there and never frees it.
    const std::filesystem::path neededFile{needed};
    for (auto entry = std::filesystem::directory_iterator{folder, error};
         !error && entry != std::filesystem::directory_iterator{}; entry.increment(error))
    {
        const std::vector<int> version = versionOf(entry->path().filename().string());
        std::error_code ignored;
        if (version.empty() || (major && version.front() != *major) ||
            !std::filesystem::exists(entry->path() / neededFile, ignored))
        {
            continue;
        }
        if (!best || version > bestVersion)
        {
            best = entry->path();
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

} // namespace

Result<DotNetRuntimeFiles> dotNetRuntimeIn(const std::filesystem::path& root)
{
    if (root.empty())
    {
        return fail(ErrorCode::NotFound, "no .NET folder given");
    }
    // The newest hostfxr starts any older framework, so it isn't held to the major version.
    const std::optional<std::filesystem::path> host = newestVersion(root / "host" / "fxr", c_hostFxrName, std::nullopt);
    const std::optional<std::filesystem::path> framework =
        newestVersion(root / "shared" / "Microsoft.NETCore.App", "System.Private.CoreLib.dll", c_dotNetMajorVersion);
    if (!host || !framework)
    {
        return fail(ErrorCode::NotFound, std::format("no .NET {} runtime in {}", c_dotNetMajorVersion, root.string()));
    }
    return DotNetRuntimeFiles{.root = root,
                              .hostFxr = *host / c_hostFxrName,
                              .framework = *framework,
                              .version = framework->filename().string()};
}

Result<DotNetRuntimeFiles> findDotNetRuntime(const std::filesystem::path& hostFolder)
{
    std::vector<std::filesystem::path> roots = dotnetRoots();
    roots.insert(roots.begin(), hostFolder); // an exported game's own runtime wins over whatever is installed
    for (const std::filesystem::path& root : roots)
    {
        if (Result<DotNetRuntimeFiles> found = dotNetRuntimeIn(root); found)
        {
            return found;
        }
    }
    return fail(ErrorCode::NotFound,
                std::format("no .NET {0} found: install the .NET {0} runtime (https://dotnet.microsoft.com/download) "
                            "or set DOTNET_ROOT",
                            c_dotNetMajorVersion));
}
} // namespace Meow2::Scripting
