/// @file
/// @brief Game packages (`.m2pak`): one file holding a game's files, read one file at a time without unpacking it to
///        disk.
///
/// A package is a header, the files' bytes (each compressed with zstd or stored as it is), and a table of contents
/// that gives every file's path, offset, sizes and checksum (owner decision 2026-12-13). The VFS mounts one read-only
/// like a folder (FileSystem::mountPackage()), so code that reads files doesn't know the difference.
/// @see docs/wiki/Packaging.md, techstack.md §15

#pragma once

#include "Meow2/Core/Result.h"
#include "Meow2/Platform/FileSystem/FileSystem.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace Meow2::FileSystem
{
/// @brief A package file's extension.
inline constexpr std::string_view c_packageExtension = ".m2pak";

/// @brief How a file's bytes are kept in a package.
enum class PackageCompression : std::uint8_t
{
    None = 0, ///< As they are (files that don't shrink, e.g. PNG, JPEG, OGG).
    Zstd = 1, ///< One zstd frame, unpacked in memory when the file is read.
};

/// @brief One file of a package, as its table of contents gives it. Plain data.
struct PackageEntry
{
    std::string path{};                                        ///< Its path inside the package, `/`-separated (UTF-8).
    std::uint64_t offset = 0;                                  ///< Where its bytes start in the package file.
    std::uint64_t storedSize = 0;                              ///< Bytes in the package.
    std::uint64_t size = 0;                                    ///< Bytes once unpacked.
    std::uint32_t crc = 0;                                     ///< CRC-32 of the stored bytes.
    PackageCompression compression = PackageCompression::None; ///< How they're kept.
};

/// @brief Whether a path may name a file in a package: not empty, `/`-separated components that are real names (no
///        empty component, `.` or `..`), no `\` or `:`, no leading or trailing `/`, at most 65535 bytes. The same
///        rules as the part of a virtual path after its mount (FileSystem.h).
/// @param path The path.
/// @return True when it's allowed.
[[nodiscard]] bool isValidPackagePath(std::string_view path);

/// @brief An opened package: its table of contents, and reading its files.
///
/// open() reads and checks the header and the table (sizes, offsets, order, checksum); each read() then reads one
/// file's bytes, checks their CRC-32 and unpacks them. A damaged file fails only its own read.
/// @par Thread safety
/// Immutable after open(): any thread may read. Each read opens the file itself, so reads on several threads don't
/// share a file position.
/// @par Lifetime
/// Shared: open() returns a `shared_ptr`, held by every mount of it (FileSystem::mountPackage()). The package file
/// must not change while it's open.
class Package
{
    struct Token
    {
    };

public:
    /// @brief Opens a package and reads its table of contents.
    /// @param file The `.m2pak` file.
    /// @return The package; NotFound or IoError when it can't be read; ParseError when it isn't a package, comes from
    ///         a newer engine, is truncated, or its table is damaged.
    [[nodiscard]] static Result<std::shared_ptr<const Package>> open(const std::filesystem::path& file);

    /// @brief Use open(). (Public only so open() can use std::make_shared.)
    /// @param file    The package file.
    /// @param entries Its checked table of contents, sorted by path.
    Package(Token, std::filesystem::path file, std::vector<PackageEntry> entries);

    /// @brief The package file.
    /// @return Its path, as given to open().
    [[nodiscard]] const std::filesystem::path& file() const noexcept
    {
        return m_file;
    }

    /// @brief Every file, sorted by path (byte order).
    /// @return The table of contents.
    [[nodiscard]] const std::vector<PackageEntry>& entries() const noexcept
    {
        return m_entries;
    }

    /// @brief A file by its path.
    /// @param path Its path inside the package.
    /// @return Its entry, or null when there is none (or `path` names a folder).
    [[nodiscard]] const PackageEntry* find(std::string_view path) const;

    /// @brief Whether a folder holds at least one file (at any depth). The root (`""`) always counts.
    /// @param folder The folder's path inside the package, without a trailing `/`.
    /// @return True when it's a folder of the package.
    [[nodiscard]] bool isFolder(std::string_view folder) const;

    /// @brief What a folder holds: its files and subfolders, each once, sorted by name.
    /// @param folder The folder's path inside the package, without a trailing `/`; `""` for the root.
    /// @return The entries; NotFound when it isn't a folder.
    [[nodiscard]] Result<std::vector<DirectoryEntry>> list(std::string_view folder) const;

    /// @brief Reads a file: its stored bytes, checked against its CRC-32 and unpacked.
    /// @param path Its path inside the package.
    /// @return Its bytes; NotFound when there's no such file; IoError when the package can't be read; ParseError when
    ///         the bytes are damaged.
    [[nodiscard]] Result<std::vector<std::byte>> read(std::string_view path) const;

    /// @brief Reads a file by its entry (one of entries()).
    /// @param entry The entry.
    /// @return As read(std::string_view).
    [[nodiscard]] Result<std::vector<std::byte>> read(const PackageEntry& entry) const;

private:
    std::filesystem::path m_file;        ///< The package file.
    std::vector<PackageEntry> m_entries; ///< Sorted by path.
};
} // namespace Meow2::FileSystem
