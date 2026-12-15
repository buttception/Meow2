/// @file
/// @brief Which Meow2Player to export a game with (PlayerBuild.h).

#include "Meow2/Packaging/PlayerBuild.h"

#include "Meow2/Core/Platform.h"

// Written at build time by cmake/GitVersion.cmake (the meow2_git_version target), into the build tree.
#include "Core/BuildMetadata.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <format>
#include <fstream>
#include <iterator>
#include <optional>
#include <system_error>
#include <utility>
#include <vector>

namespace Meow2::Packaging
{
namespace
{
constexpr std::string_view c_markerStart = "[meow2-player|";

/// @brief The marker's length, with its terminating zero.
constexpr std::size_t c_markerSize = c_markerStart.size() + std::string_view{c_configName}.size() + 1 +
                                     std::string_view{Detail::c_fullVersionString}.size() + 2;

/// @brief Puts the marker together at compile time, so it sits in the executable as one piece of text.
constexpr std::array<char, c_markerSize> makeMarker()
{
    std::array<char, c_markerSize> marker{};
    std::size_t at = 0;
    for (const std::string_view part : {c_markerStart, std::string_view{c_configName}, std::string_view{"|"},
                                        std::string_view{Detail::c_fullVersionString}, std::string_view{"]"}})
    {
        for (const char c : part)
        {
            marker.at(at++) = c;
        }
    }
    return marker;
}

constexpr std::array<char, c_markerSize> c_marker = makeMarker();

/// @brief How good a configuration is to give to players; 0 for an unknown one.
int rank(std::string_view configuration)
{
    if (configuration == "Release")
    {
        return 3;
    }
    if (configuration == "RelWithDebInfo")
    {
        return 2;
    }
    return configuration == "Debug" ? 1 : 0;
}

/// @brief Reads a marker at the start of a text: the configuration and version, or nothing if it isn't a whole one
///        (the bare start of a marker is in the executable too: the constant this file searches for).
std::optional<PlayerBuild> parseMarker(std::string_view text)
{
    constexpr std::size_t c_longest = 200; // far more than any version string
    text = text.substr(c_markerStart.size(), c_longest);
    const std::size_t bar = text.find('|');
    const std::size_t end = text.find(']');
    if (bar == std::string_view::npos || end == std::string_view::npos || bar > end)
    {
        return std::nullopt;
    }
    const std::string_view configuration = text.substr(0, bar);
    const std::string_view version = text.substr(bar + 1, end - bar - 1);
    const bool printable = std::ranges::all_of(version, [](char c) { return c > ' ' && c <= '~'; });
    if (rank(configuration) == 0 || version.empty() || !printable)
    {
        return std::nullopt;
    }
    return PlayerBuild{.executable = {}, .configuration = std::string{configuration}, .version = std::string{version}};
}

/// @brief A path as UTF-8, for messages.
std::string utf8(const std::filesystem::path& path)
{
    const std::u8string text = path.generic_u8string();
    return std::string{reinterpret_cast<const char*>(text.data()), text.size()};
}

/// @brief Folders that may hold a player: the app's own first, then other configurations' build folders.
std::vector<std::filesystem::path> playerFolders(const std::filesystem::path& appFolder)
{
    std::vector<std::filesystem::path> folders{appFolder};
    const auto addChildren = [&folders](const std::filesystem::path& parent, const std::filesystem::path& inside)
    {
        std::error_code error;
        std::vector<std::filesystem::path> found;
        for (auto entry = std::filesystem::directory_iterator{parent, error};
             !error && entry != std::filesystem::directory_iterator{}; entry.increment(error))
        {
            std::error_code ignored;
            const std::filesystem::path folder = inside.empty() ? entry->path() : entry->path() / inside;
            if (folder != folders.front() && std::filesystem::exists(folder / playerFileName(), ignored))
            {
                found.push_back(folder);
            }
        }
        std::ranges::sort(found); // the same choice every time, whatever order the disk lists them in
        folders.insert(folders.end(), found.begin(), found.end());
    };
    // Only in a build tree: elsewhere the folders around the app are the user's own. Ninja makes one folder per
    // preset, build/<preset>/bin/; Visual Studio one per configuration, build/<preset>/bin/<Configuration>/.
    const auto inBuildTree = [](const std::filesystem::path& folder)
    {
        std::error_code ignored;
        return folder.filename() == "bin" && std::filesystem::exists(folder.parent_path() / "CMakeCache.txt", ignored);
    };
    if (inBuildTree(appFolder))
    {
        addChildren(appFolder.parent_path().parent_path(), "bin");
    }
    else if (inBuildTree(appFolder.parent_path()))
    {
        addChildren(appFolder.parent_path(), {});
    }
    return folders;
}
} // namespace

std::filesystem::path playerFileName()
{
#if MEOW2_PLATFORM_WINDOWS
    return "Meow2Player.exe";
#else
    return "Meow2Player";
#endif
}

const char* playerBuildMarker()
{
    return c_marker.data();
}

Result<PlayerBuild> readPlayerBuild(const std::filesystem::path& executable)
{
    std::ifstream file{executable, std::ios::binary};
    if (!file)
    {
        return fail(ErrorCode::NotFound, std::format("can't read {}", utf8(executable)));
    }
    const std::string bytes{std::istreambuf_iterator<char>{file}, std::istreambuf_iterator<char>{}};
    for (std::size_t at = bytes.find(c_markerStart); at != std::string::npos; at = bytes.find(c_markerStart, at + 1))
    {
        if (std::optional<PlayerBuild> build = parseMarker(std::string_view{bytes}.substr(at)))
        {
            build->executable = executable;
            return std::move(*build);
        }
    }
    return fail(ErrorCode::ParseError,
                std::format("{} isn't a Meow2Player of this engine (no build marker in it)", utf8(executable)));
}

Result<PlayerChoice> findPlayer(const std::filesystem::path& appFolder, std::string_view version)
{
    std::optional<PlayerBuild> best;
    std::optional<PlayerBuild> other; // an optimised one of another version: named in the warning
    std::optional<PlayerBuild> own;   // the one next to the app
    std::string problem;
    for (const std::filesystem::path& folder : playerFolders(appFolder))
    {
        Result<PlayerBuild> build = readPlayerBuild(folder / playerFileName());
        if (!build)
        {
            problem = problem.empty() ? build.error().message : problem;
            continue;
        }
        if (folder == appFolder)
        {
            own = *build;
        }
        if (build->version == version)
        {
            if (!best || rank(build->configuration) > rank(best->configuration))
            {
                best = std::move(*build);
            }
        }
        else if (rank(build->configuration) > 1 && !other)
        {
            other = std::move(*build);
        }
    }
    if (!best && !own)
    {
        return fail(ErrorCode::NotFound, std::format("no Meow2Player to export with: {}", problem));
    }
    PlayerChoice choice{.build = best ? *best : *own, .warning = {}};
    if (!best)
    {
        choice.warning = std::format("The Meow2Player next to the editor is another version ({}; the editor is {}): "
                                     "build it again before giving the game away.",
                                     choice.build.version, version);
    }
    else if (rank(best->configuration) == 1)
    {
        choice.warning = "This is a Debug player: the game runs slowly, and won't start on PCs without Visual Studio. "
                         "Build the Release preset to export one to give away.";
        if (other)
        {
            choice.warning += std::format(" (The {} player in {} is another version, {}: build it again.)",
                                          other->configuration, utf8(other->executable.parent_path()), other->version);
        }
    }
    return choice;
}
} // namespace Meow2::Packaging
