/// @file
/// @brief Package (Package.h): opening a `.m2pak` and reading its files.

#include "Meow2/Platform/FileSystem/Package.h"

#include "Platform/FileSystem/PackageFormat.h"

#include <algorithm>
#include <format>
#include <fstream>
#include <ranges>
#include <system_error>
#include <utility>

namespace Meow2::FileSystem
{
namespace
{
namespace Format = PackageFormat;

/// @brief A native path as UTF-8, for messages.
std::string displayPath(const std::filesystem::path& path)
{
    const std::u8string text = path.u8string();
    return {reinterpret_cast<const char*>(text.data()), text.size()};
}

/// @brief Reads `size` bytes at `offset` of an open stream.
Result<void> readAt(std::ifstream& stream, std::uint64_t offset, std::span<std::byte> out)
{
    stream.seekg(static_cast<std::streamoff>(offset));
    stream.read(reinterpret_cast<char*>(out.data()), static_cast<std::streamsize>(out.size()));
    if (!stream || static_cast<std::size_t>(stream.gcount()) != out.size())
    {
        return fail(ErrorCode::IoError, "the package couldn't be read");
    }
    return {};
}
} // namespace

bool isValidPackagePath(std::string_view path)
{
    if (path.empty() || path.size() > Format::c_maxPathLength || path.front() == '/' || path.back() == '/' ||
        path.find_first_of("\\:") != std::string_view::npos)
    {
        return false;
    }
    std::size_t start = 0;
    while (start <= path.size())
    {
        const std::size_t end = std::min(path.find('/', start), path.size());
        const std::string_view component = path.substr(start, end - start);
        if (component.empty() || component == "." || component == "..")
        {
            return false;
        }
        start = end + 1;
    }
    return true;
}

Package::Package(Token, std::filesystem::path file, std::vector<PackageEntry> entries)
    : m_file(std::move(file))
    , m_entries(std::move(entries))
{
}

Result<std::shared_ptr<const Package>> Package::open(const std::filesystem::path& file)
{
    const std::string name = displayPath(file);
    const auto damaged = [&name](std::string_view why)
    { return fail(ErrorCode::ParseError, std::format("{} isn't a usable package: {}", name, why)); };

    std::error_code error;
    const std::uintmax_t fileSize = std::filesystem::file_size(file, error);
    if (error)
    {
        return fail(error == std::errc::no_such_file_or_directory ? ErrorCode::NotFound : ErrorCode::IoError,
                    std::format("{}: {}", name, error.message()));
    }
    std::ifstream stream{file, std::ios::binary};
    if (!stream)
    {
        return fail(ErrorCode::IoError, std::format("{} can't be opened", name));
    }
    if (fileSize < Format::c_headerSize)
    {
        return damaged("shorter than a header");
    }

    std::array<std::byte, Format::c_headerSize> header{};
    if (Result<void> read = readAt(stream, 0, header); !read)
    {
        return fail(ErrorCode::IoError, std::format("{}: {}", name, read.error().message));
    }
    if (!std::ranges::equal(std::span{header}.first(Format::c_magic.size()), Format::c_magic))
    {
        return damaged("no M2PAK signature");
    }
    const auto version = static_cast<std::uint32_t>(Format::getLe<4>(header, 8));
    if (version > Format::c_version)
    {
        return damaged(std::format("format version {} comes from a newer engine (this one reads {})", version,
                                   Format::c_version));
    }
    if (version != Format::c_version)
    {
        return damaged(std::format("format version {} isn't supported", version));
    }
    const std::uint64_t tableOffset = Format::getLe<8>(header, 16);
    const std::uint64_t tableSize = Format::getLe<8>(header, 24);
    const auto count = static_cast<std::uint32_t>(Format::getLe<4>(header, 32));
    const auto tableCrc = static_cast<std::uint32_t>(Format::getLe<4>(header, 36));
    const std::uint64_t recordedSize = Format::getLe<8>(header, 40);
    if (recordedSize != fileSize)
    {
        return damaged(std::format("{} bytes, but its header says {} (truncated or appended to)", fileSize,
                                   recordedSize));
    }
    // The table is the last thing in the file and holds at least the records.
    if (count > Format::c_maxEntries || tableSize > Format::c_maxTableSize || tableOffset < Format::c_headerSize ||
        tableOffset > fileSize || tableSize != fileSize - tableOffset ||
        tableSize < static_cast<std::uint64_t>(count) * Format::c_recordSize)
    {
        return damaged("its table of contents is out of place");
    }

    std::vector<std::byte> table(static_cast<std::size_t>(tableSize));
    if (Result<void> read = readAt(stream, tableOffset, table); !read)
    {
        return fail(ErrorCode::IoError, std::format("{}: {}", name, read.error().message));
    }
    if (Format::crc32(table) != tableCrc)
    {
        return damaged("its table of contents fails its checksum");
    }

    const std::span<const std::byte> paths = std::span{table}.subspan(count * Format::c_recordSize);
    std::vector<PackageEntry> entries;
    entries.reserve(count);
    for (std::uint32_t i = 0; i < count; ++i)
    {
        const std::span<const std::byte> record = std::span{table}.subspan(i * Format::c_recordSize, Format::c_recordSize);
        PackageEntry entry{.offset = Format::getLe<8>(record, 0),
                           .storedSize = Format::getLe<8>(record, 8),
                           .size = Format::getLe<8>(record, 16),
                           .crc = static_cast<std::uint32_t>(Format::getLe<4>(record, 32))};
        const auto pathOffset = static_cast<std::uint32_t>(Format::getLe<4>(record, 24));
        const auto pathLength = static_cast<std::uint16_t>(Format::getLe<2>(record, 28));
        const auto compression = static_cast<std::uint8_t>(Format::getLe<1>(record, 30));
        if (pathOffset > paths.size() || pathLength > paths.size() - pathOffset)
        {
            return damaged(std::format("entry {}'s path is outside the table", i));
        }
        entry.path.assign(reinterpret_cast<const char*>(paths.data() + pathOffset), pathLength);
        if (!isValidPackagePath(entry.path))
        {
            return damaged(std::format("entry {} has a bad path '{}'", i, entry.path));
        }
        if (i > 0 && !(entries.back().path < entry.path))
        {
            return damaged(std::format("'{}' is out of order or listed twice", entry.path));
        }
        if (compression > static_cast<std::uint8_t>(PackageCompression::Zstd))
        {
            return damaged(std::format("'{}' uses an unknown compression ({})", entry.path, compression));
        }
        entry.compression = static_cast<PackageCompression>(compression);
        // Its bytes lie between the header and the table (written without overflow: offset is checked first).
        if (entry.offset < Format::c_headerSize || entry.offset > tableOffset ||
            entry.storedSize > tableOffset - entry.offset)
        {
            return damaged(std::format("'{}' points outside the package's data", entry.path));
        }
        if (entry.size > Format::c_maxFileSize ||
            (entry.compression == PackageCompression::None && entry.storedSize != entry.size))
        {
            return damaged(std::format("'{}' has impossible sizes", entry.path));
        }
        entries.push_back(std::move(entry));
    }
    return std::make_shared<const Package>(Token{}, file, std::move(entries));
}

const PackageEntry* Package::find(std::string_view path) const
{
    const auto found = std::ranges::lower_bound(m_entries, path, {}, &PackageEntry::path);
    return found != m_entries.end() && found->path == path ? &*found : nullptr;
}

bool Package::isFolder(std::string_view folder) const
{
    if (folder.empty())
    {
        return true;
    }
    const std::string prefix = std::string{folder} + '/';
    const auto first = std::ranges::lower_bound(m_entries, prefix, {}, &PackageEntry::path);
    return first != m_entries.end() && first->path.starts_with(prefix);
}

Result<std::vector<DirectoryEntry>> Package::list(std::string_view folder) const
{
    if (!isFolder(folder))
    {
        return fail(ErrorCode::NotFound, std::format("'{}' isn't a folder of the package", folder));
    }
    const std::string prefix = folder.empty() ? std::string{} : std::string{folder} + '/';
    std::vector<DirectoryEntry> listed;
    for (auto it = std::ranges::lower_bound(m_entries, prefix, {}, &PackageEntry::path);
         it != m_entries.end() && it->path.starts_with(prefix); ++it)
    {
        const std::string_view rest = std::string_view{it->path}.substr(prefix.size());
        const std::size_t slash = rest.find('/');
        listed.push_back({.name = std::string{rest.substr(0, slash)}, .isDirectory = slash != std::string_view::npos});
    }
    // A folder "x" and a file "x.txt" don't sort next to each other by full path ('.' < '/'), so sort by name and
    // drop the repeats of each folder.
    std::ranges::sort(listed, {}, &DirectoryEntry::name);
    const auto repeats = std::ranges::unique(listed);
    listed.erase(repeats.begin(), repeats.end());
    return listed;
}

Result<std::vector<std::byte>> Package::read(std::string_view path) const
{
    const PackageEntry* entry = find(path);
    if (entry == nullptr)
    {
        return fail(ErrorCode::NotFound, std::format("'{}' isn't in {}", path, displayPath(m_file)));
    }
    return read(*entry);
}

Result<std::vector<std::byte>> Package::read(const PackageEntry& entry) const
{
    std::ifstream stream{m_file, std::ios::binary};
    if (!stream)
    {
        return fail(ErrorCode::IoError, std::format("{} can't be opened", displayPath(m_file)));
    }
    std::vector<std::byte> stored(static_cast<std::size_t>(entry.storedSize));
    if (Result<void> read = readAt(stream, entry.offset, stored); !read)
    {
        return fail(ErrorCode::IoError, std::format("'{}' in {}: {}", entry.path, displayPath(m_file),
                                                    read.error().message));
    }
    if (Format::crc32(stored) != entry.crc)
    {
        return fail(ErrorCode::ParseError,
                    std::format("'{}' in {} is damaged (its checksum doesn't match)", entry.path, displayPath(m_file)));
    }
    if (entry.compression == PackageCompression::None)
    {
        return stored;
    }
    std::vector<std::byte> bytes(static_cast<std::size_t>(entry.size));
    if (Result<void> unpacked = Format::zstdDecompress(stored, bytes); !unpacked)
    {
        return fail(unpacked.error().code,
                    std::format("'{}' in {}: {}", entry.path, displayPath(m_file), unpacked.error().message));
    }
    return bytes;
}
} // namespace Meow2::FileSystem
