/// @file
/// @brief Linux/Android implementation of Meow2::executablePath(), Meow2::systemFontDirectory(),
///        Meow2::savedGamesDirectory() and Meow2::environmentVariable().

#include "Meow2/Core/Process.h"

#include <cstdlib>
#include <string>
#include <system_error>

namespace Meow2
{
std::filesystem::path executablePath()
{
    // The kernel exposes the running executable as the symbolic link /proc/self/exe.
    std::error_code error;
    std::filesystem::path path = std::filesystem::read_symlink("/proc/self/exe", error);
    if (error)
    {
        return {};
    }
    return path;
}

std::filesystem::path systemFontDirectory()
{
    // Fontconfig's standard root; Android has no such folder, and its apps bundle their fonts.
    return "/usr/share/fonts";
}

std::filesystem::path savedGamesDirectory()
{
    // The XDG base directory specification: relative paths in the variable are to be ignored.
    if (const std::optional<std::string> data = environmentVariable("XDG_DATA_HOME"); data && data->starts_with('/'))
    {
        return *data;
    }
    const std::optional<std::string> home = environmentVariable("HOME");
    return home ? std::filesystem::path{*home} / ".local/share" : std::filesystem::path{};
}

std::optional<std::filesystem::path::string_type> environmentVariable(std::string_view name)
{
    const std::string key{name};
    // getenv isn't safe against setenv on another thread; the engine never sets variables.
    const char* value = std::getenv(key.c_str()); // NOLINT(concurrency-mt-unsafe)
    if (value == nullptr || *value == '\0')
    {
        return std::nullopt;
    }
    return std::string{value};
}
} // namespace Meow2
