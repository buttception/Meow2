/// @file
/// @brief The Windows installer of an exported game (Installer.h).

#include "Meow2/Packaging/Installer.h"

#include "Core/ChildProcess.h"
#include "Meow2/Core/Platform.h"
#include "Meow2/Core/Process.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <format>
#include <fstream>
#include <system_error>
#include <vector>

namespace Meow2::Packaging
{
namespace
{
namespace fs = std::filesystem;

/// @brief A path as UTF-8, with the system's separators.
std::string textOf(const fs::path& path)
{
    const std::u8string text = path.u8string();
    return std::string{reinterpret_cast<const char*>(text.data()), text.size()};
}

/// @brief Text as a WiX attribute: escaped for XML, and `$(`, which WiX's preprocessor would expand, as `$$(`.
std::string attribute(std::string_view text)
{
    std::string out;
    for (std::size_t i = 0; i < text.size(); ++i)
    {
        switch (text[i])
        {
            case '&':
                out += "&amp;";
                break;
            case '<':
                out += "&lt;";
                break;
            case '>':
                out += "&gt;";
                break;
            case '"':
                out += "&quot;";
                break;
            case '$':
                out += i + 1 < text.size() && text[i + 1] == '(' ? "$$" : "$";
                break;
            default:
                out += text[i];
        }
    }
    return out;
}

/// @brief Text for a field Windows Installer expands `[Property]` in: brackets escaped its way, as `[\[]`.
std::string formatted(std::string_view text)
{
    std::string out;
    for (const char c : text)
    {
        if (c == '[' || c == ']')
        {
            out += std::format("[\\{}]", c);
        }
        else
        {
            out += c;
        }
    }
    return out;
}

/// @brief The bytes of everything in a folder.
std::uintmax_t folderSize(const fs::path& folder)
{
    std::uintmax_t size = 0;
    std::error_code error;
    for (auto entry = fs::recursive_directory_iterator{folder, error};
         !error && entry != fs::recursive_directory_iterator{}; entry.increment(error))
    {
        std::error_code ignored;
        if (entry->is_regular_file(ignored))
        {
            size += entry->file_size(ignored);
        }
    }
    return size;
}

/// @brief What WiX said went wrong: its lines with `error`, without the source file before them; all of it if none.
std::string errorsIn(std::string_view output)
{
    constexpr std::string_view c_marker = "error ";
    std::string errors;
    std::size_t begin = 0;
    while (begin < output.size())
    {
        const std::size_t end = std::min(output.find('\n', begin), output.size());
        std::string_view line = output.substr(begin, end - begin);
        begin = end + 1;
        while (!line.empty() && (line.back() == '\r' || line.back() == ' '))
        {
            line.remove_suffix(1);
        }
        if (const std::size_t at = line.find(c_marker); at != std::string_view::npos)
        {
            errors += errors.empty() ? "" : "\n";
            errors += line.substr(at + c_marker.size());
        }
    }
    return errors.empty() ? std::string{output} : errors;
}
} // namespace

Result<void> checkGameVersion(std::string_view version)
{
    constexpr std::array<unsigned, 3> c_largest{255, 255, 65535}; // what Windows Installer stores
    const char* at = version.data();
    const char* const end = at + version.size();
    for (std::size_t i = 0; i < c_largest.size(); ++i)
    {
        unsigned number = 0;
        const auto [next, error] = std::from_chars(at, end, number);
        const bool last = i + 1 == c_largest.size();
        if (error != std::errc{} || number > c_largest[i] || (last ? next != end : next == end || *next != '.'))
        {
            return fail(
                ErrorCode::InvalidArgument,
                std::format("'{}' isn't a game version: three numbers, e.g. 1.0.0, at most 255.255.65535", version));
        }
        at = last ? next : next + 1;
    }
    return {};
}

Result<void> checkPublisher(std::string_view publisher)
{
    constexpr std::size_t c_longest = 100;
    if (publisher.size() > c_longest ||
        std::ranges::any_of(publisher, [](char c) { return static_cast<unsigned char>(c) < 0x20; }))
    {
        return fail(ErrorCode::InvalidArgument, "a publisher has at most 100 characters, on one line");
    }
    return {};
}

Result<fs::path> findInstallerTool()
{
#if MEOW2_PLATFORM_WINDOWS
    std::vector<fs::path> folders;
    if (const auto path = environmentVariable("PATH"))
    {
        std::size_t begin = 0;
        while (begin <= path->size())
        {
            const std::size_t end = std::min(path->find(L';', begin), path->size());
            folders.emplace_back(path->substr(begin, end - begin));
            begin = end + 1;
        }
    }
    if (const auto home = environmentVariable("USERPROFILE"))
    {
        // Not in the PATH of programs started before it was installed, such as the editor that just asked for it.
        folders.push_back(fs::path{*home} / ".dotnet" / "tools");
    }
    for (const fs::path& folder : folders)
    {
        std::error_code ignored;
        fs::path tool = folder / "wix.exe";
        if (folder.is_absolute() && fs::is_regular_file(tool, ignored))
        {
            return tool;
        }
    }
    return fail(ErrorCode::NotFound,
                "an installer is built with the WiX Toolset, which isn't on this PC. Install it with 'dotnet tool "
                "install --global wix --version 7.0.1' and accept its licence with 'wix eula accept wix7'");
#else
    return fail(ErrorCode::Unsupported, "Windows installers can only be built on Windows");
#endif
}

std::string installerSource(std::string_view name, const fs::path& gameFolder, const InstallerDetails& details)
{
    const std::string game = attribute(name);
    const std::string publisher = attribute(details.publisher.empty() ? name : std::string_view{details.publisher});
    const std::string target = attribute(formatted(name));
    // Per user: no administrator, and the game can write beside itself, which Program Files wouldn't let it.
    // The shortcuts' component is known by a registry value, because Windows Installer wants one for files in a user's
    // profile; the value sits under the game's ID, so two games never share it.
    return std::format(
        R"(<?xml version="1.0" encoding="utf-8"?>
<Wix xmlns="http://wixtoolset.org/schemas/v4/wxs">
  <Package Name="{0}" Manufacturer="{1}" Version="{2}" UpgradeCode="{3}" Scope="perUser" Compressed="yes">
    <MajorUpgrade AllowSameVersionUpgrades="yes"
                  DowngradeErrorMessage="A newer version of this game is installed already." />
    <MediaTemplate EmbedCab="yes" CompressionLevel="medium" />
    <StandardDirectory Id="LocalAppDataFolder">
      <Directory Id="UserProgramsFolder" Name="Programs">
        <Directory Id="INSTALLFOLDER" Name="{0}" />
      </Directory>
    </StandardDirectory>
    <Feature Id="Game">
      <Files Directory="INSTALLFOLDER" Include="{4}" />
      <Component Id="Shortcuts" Directory="INSTALLFOLDER">
        <Shortcut Id="StartMenuShortcut" Directory="ProgramMenuFolder" Name="{0}"
                  Target="[INSTALLFOLDER]{5}.exe" WorkingDirectory="INSTALLFOLDER" />
        <Shortcut Id="DesktopShortcut" Directory="DesktopFolder" Name="{0}"
                  Target="[INSTALLFOLDER]{5}.exe" WorkingDirectory="INSTALLFOLDER" />
        <RegistryValue Root="HKCU" Key="Software\Meow2\Games\{3}" Name="Installed" Type="integer" Value="1"
                       KeyPath="yes" />
      </Component>
    </Feature>
  </Package>
</Wix>
)",
        game, publisher, details.version, details.id.uuid(), attribute(textOf(gameFolder / "**")), target);
}

Result<void> buildInstaller(const InstallerBuildDesc& desc, const std::atomic<bool>& cancelled)
{
    constexpr std::uintmax_t c_largest = 2'000'000'000; // an MSI and the cabinets in it stop at 2 GB
    if (folderSize(desc.gameFolder) > c_largest)
    {
        return fail(ErrorCode::Unsupported,
                    "the game is over 2 GB, more than an .msi can hold: export it without an installer and zip it");
    }
    std::error_code error;
    fs::create_directories(desc.workFolder, error);
    const fs::path source = desc.workFolder / "game.wxs";
    {
        std::ofstream stream{source, std::ios::binary};
        stream << installerSource(desc.name, desc.gameFolder, desc.details);
        if (!stream.flush())
        {
            return fail(ErrorCode::IoError, std::format("can't write {}", textOf(source)));
        }
    }
    const std::vector<fs::path> arguments{
        "build", "-nologo",   "-arch", "x64", "-pdbtype", "none", "-intermediatefolder", desc.workFolder / "obj",
        "-o",    desc.output, source};
    const Result<ChildProcessResult> ran = runChildProcess(desc.tool, arguments, cancelled);
    if (!ran)
    {
        return Unexpected<Error>{ran.error()};
    }
    if (ran->exitCode != 0 || !fs::is_regular_file(desc.output, error))
    {
        return fail(ErrorCode::IoError, std::format("WiX couldn't build the installer: {}", errorsIn(ran->output)));
    }
    return {};
}
} // namespace Meow2::Packaging
