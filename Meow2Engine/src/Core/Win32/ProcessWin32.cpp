/// @file
/// @brief Windows implementation of Meow2::executablePath(), Meow2::systemFontDirectory(),
///        Meow2::savedGamesDirectory() and Meow2::environmentVariable().

#include "Meow2/Core/Process.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <objbase.h>     // CoTaskMemFree
#include <shlobj_core.h> // SHGetKnownFolderPath
#include <windows.h>

#include <string>

namespace Meow2
{
std::filesystem::path executablePath()
{
    // GetModuleFileNameW truncates silently when the buffer is too small (result == size), so
    // grow until it fits. Paths can be longer than MAX_PATH with long-path support enabled.
    std::wstring buffer(MAX_PATH, L'\0');
    for (;;)
    {
        const DWORD length = GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
        if (length == 0)
        {
            return {};
        }
        if (length < buffer.size())
        {
            buffer.resize(length);
            return std::filesystem::path{buffer};
        }
        buffer.resize(buffer.size() * 2);
    }
}

std::filesystem::path systemFontDirectory()
{
    // Usually C:\Windows, but not always: Windows can be installed on another drive or folder.
    std::wstring buffer(MAX_PATH, L'\0');
    const UINT length = GetWindowsDirectoryW(buffer.data(), static_cast<UINT>(buffer.size()));
    if (length == 0 || length >= buffer.size())
    {
        return {};
    }
    buffer.resize(length);
    return std::filesystem::path{buffer} / L"Fonts";
}

std::filesystem::path savedGamesDirectory()
{
    PWSTR found = nullptr;
    // Without KF_FLAG_CREATE: only a game that saves makes the folder.
    const HRESULT result = SHGetKnownFolderPath(FOLDERID_SavedGames, KF_FLAG_DONT_VERIFY, nullptr, &found);
    std::filesystem::path folder;
    if (SUCCEEDED(result) && found != nullptr)
    {
        folder = found;
    }
    CoTaskMemFree(found); // ours to free even after a failure; null is fine
    return folder;
}

std::optional<std::filesystem::path::string_type> environmentVariable(std::string_view name)
{
    const std::wstring wideName(name.begin(), name.end()); // ASCII names only
    const DWORD size = GetEnvironmentVariableW(wideName.c_str(), nullptr, 0);
    if (size == 0)
    {
        return std::nullopt; // not set (or empty, which counts as not set)
    }
    std::wstring value(size, L'\0');
    const DWORD length = GetEnvironmentVariableW(wideName.c_str(), value.data(), size);
    if (length == 0 || length >= size)
    {
        return std::nullopt; // changed between the two calls
    }
    value.resize(length);
    return value;
}
} // namespace Meow2
