/// @file
/// @brief PackageWriter (PackageWriter.h): streaming files into a `.m2pak`, then its table and header.

#include "Meow2/Platform/FileSystem/PackageWriter.h"

#include "Platform/FileSystem/PackageFormat.h"

#include <algorithm>
#include <format>
#include <fstream>
#include <set>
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
} // namespace

Result<PreparedPackageFile> preparePackageFile(std::string path, std::span<const std::byte> bytes,
                                               PackageCompression compression, int level)
{
    if (!isValidPackagePath(path))
    {
        return fail(ErrorCode::InvalidArgument, std::format("'{}' can't be a path in a package", path));
    }
    if (bytes.size() > Format::c_maxFileSize)
    {
        return fail(ErrorCode::InvalidArgument,
                    std::format("'{}' is larger than a package file may be ({} bytes)", path, Format::c_maxFileSize));
    }
    PreparedPackageFile prepared{.path = std::move(path), .size = bytes.size()};
    if (compression == PackageCompression::Zstd)
    {
        if (level < 1 || level > Format::zstdMaxLevel())
        {
            return fail(ErrorCode::InvalidArgument,
                        std::format("compression level {} isn't between 1 and {}", level, Format::zstdMaxLevel()));
        }
        Result<std::vector<std::byte>> frame = Format::zstdCompress(bytes, level);
        if (!frame)
        {
            return Unexpected<Error>{frame.error()};
        }
        // Kept compressed only when it saves something: unpacking costs time on every load.
        if (frame->size() < bytes.size())
        {
            prepared.stored = std::move(*frame);
            prepared.compression = PackageCompression::Zstd;
        }
    }
    if (prepared.compression == PackageCompression::None)
    {
        prepared.stored.assign(bytes.begin(), bytes.end());
    }
    prepared.crc = Format::crc32(prepared.stored);
    return prepared;
}

/// @brief The file being written and the table so far.
struct PackageWriter::Impl
{
    std::filesystem::path file;             ///< The final name.
    std::filesystem::path temporary;        ///< `<file>.tmp`, renamed into place by finish().
    std::ofstream stream;                   ///< Open on `temporary` until finish().
    std::uint64_t position = 0;             ///< Bytes written so far.
    std::vector<PackageEntry> entries;      ///< In the order added.
    std::set<std::string, std::less<>> paths; ///< For refusing a path twice.
    bool failed = false;                    ///< A write failed: the package is unusable.
    bool finished = false;                  ///< finish() ran (successfully or not).

    /// @brief Writes bytes at the current position.
    bool write(std::span<const std::byte> bytes)
    {
        stream.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        position += bytes.size();
        failed = failed || !stream;
        return !failed;
    }

    /// @brief Deletes the temporary file (after closing it).
    void discard()
    {
        if (stream.is_open())
        {
            stream.close();
        }
        std::error_code ignored;
        std::filesystem::remove(temporary, ignored);
    }
};

PackageWriter::PackageWriter(std::unique_ptr<Impl> impl)
    : m_impl(std::move(impl))
{
}

PackageWriter::PackageWriter(PackageWriter&& other) noexcept = default;
PackageWriter& PackageWriter::operator=(PackageWriter&& other) noexcept
{
    if (this != &other)
    {
        if (m_impl != nullptr && !m_impl->finished)
        {
            m_impl->discard();
        }
        m_impl = std::move(other.m_impl);
    }
    return *this;
}

PackageWriter::~PackageWriter()
{
    if (m_impl != nullptr && !m_impl->finished)
    {
        m_impl->discard();
    }
}

Result<PackageWriter> PackageWriter::create(const std::filesystem::path& file)
{
    auto impl = std::make_unique<Impl>();
    impl->file = file;
    impl->temporary = file;
    impl->temporary += ".tmp";
    impl->stream.open(impl->temporary, std::ios::binary | std::ios::trunc);
    if (!impl->stream)
    {
        return fail(ErrorCode::IoError, std::format("{} can't be written", displayPath(impl->temporary)));
    }
    // The header is filled in by finish(), once the table's place is known.
    const std::array<std::byte, Format::c_headerSize> placeholder{};
    if (!impl->write(placeholder))
    {
        impl->discard();
        return fail(ErrorCode::IoError, std::format("{} can't be written", displayPath(impl->temporary)));
    }
    return PackageWriter{std::move(impl)};
}

Result<void> PackageWriter::add(PreparedPackageFile file)
{
    if (m_impl == nullptr || m_impl->finished)
    {
        return fail(ErrorCode::InvalidArgument, "the package is finished");
    }
    if (!isValidPackagePath(file.path))
    {
        return fail(ErrorCode::InvalidArgument, std::format("'{}' can't be a path in a package", file.path));
    }
    if (file.compression == PackageCompression::None && file.stored.size() != file.size)
    {
        return fail(ErrorCode::InvalidArgument, std::format("'{}': stored and unpacked sizes differ", file.path));
    }
    if (!m_impl->paths.insert(file.path).second)
    {
        return fail(ErrorCode::AlreadyExists, std::format("'{}' is in the package already", file.path));
    }
    // Each file starts on a 16-byte boundary, so a later memory-mapped reader gets aligned data.
    const std::uint64_t padding = (Format::c_dataAlignment - m_impl->position % Format::c_dataAlignment) %
                                  Format::c_dataAlignment;
    const std::array<std::byte, Format::c_dataAlignment> zeros{};
    if (!m_impl->write(std::span{zeros}.first(static_cast<std::size_t>(padding))))
    {
        return fail(ErrorCode::IoError, std::format("{} can't be written", displayPath(m_impl->temporary)));
    }
    const std::uint64_t offset = m_impl->position;
    if (!m_impl->write(file.stored))
    {
        return fail(ErrorCode::IoError, std::format("{} can't be written", displayPath(m_impl->temporary)));
    }
    m_impl->entries.push_back({.path = std::move(file.path),
                               .offset = offset,
                               .storedSize = file.stored.size(),
                               .size = file.size,
                               .crc = file.crc,
                               .compression = file.compression});
    return {};
}

Result<void> PackageWriter::add(std::string path, std::span<const std::byte> bytes, PackageCompression compression,
                                int level)
{
    Result<PreparedPackageFile> prepared = preparePackageFile(std::move(path), bytes, compression, level);
    if (!prepared)
    {
        return Unexpected<Error>{prepared.error()};
    }
    return add(std::move(*prepared));
}

Result<PackageSummary> PackageWriter::finish()
{
    if (m_impl == nullptr || m_impl->finished)
    {
        return fail(ErrorCode::InvalidArgument, "the package is finished");
    }
    Impl& impl = *m_impl;
    impl.finished = true;
    const auto failWith = [&impl](std::string message) -> Result<PackageSummary>
    {
        impl.discard();
        return fail(ErrorCode::IoError, std::move(message));
    };
    if (impl.failed)
    {
        return failWith(std::format("{} couldn't be written", displayPath(impl.temporary)));
    }
    if (impl.entries.size() > Format::c_maxEntries)
    {
        return failWith(std::format("more than {} files", Format::c_maxEntries));
    }

    // The table: records sorted by path (so readers can binary-search it), then the paths.
    std::ranges::sort(impl.entries, {}, &PackageEntry::path);
    std::vector<std::byte> table;
    std::vector<std::byte> paths;
    table.reserve(impl.entries.size() * Format::c_recordSize);
    PackageSummary summary{.files = impl.entries.size()};
    for (const PackageEntry& entry : impl.entries)
    {
        Format::putLe<8>(table, entry.offset);
        Format::putLe<8>(table, entry.storedSize);
        Format::putLe<8>(table, entry.size);
        Format::putLe<4>(table, paths.size());
        Format::putLe<2>(table, entry.path.size());
        Format::putLe<1>(table, static_cast<std::uint8_t>(entry.compression));
        Format::putLe<1>(table, 0);
        Format::putLe<4>(table, entry.crc);
        Format::putLe<4>(table, 0);
        Format::putLe<8>(table, 0);
        const auto* text = reinterpret_cast<const std::byte*>(entry.path.data());
        paths.insert(paths.end(), text, text + entry.path.size());
        summary.size += entry.size;
        summary.storedSize += entry.storedSize;
        summary.compressedFiles += entry.compression == PackageCompression::Zstd ? 1 : 0;
    }
    table.insert(table.end(), paths.begin(), paths.end());
    if (table.size() > Format::c_maxTableSize)
    {
        return failWith("the table of contents is too large");
    }
    const std::uint64_t tableOffset = impl.position;
    if (!impl.write(table))
    {
        return failWith(std::format("{} couldn't be written", displayPath(impl.temporary)));
    }
    summary.packageSize = impl.position;

    std::vector<std::byte> header(Format::c_magic.begin(), Format::c_magic.end());
    Format::putLe<4>(header, Format::c_version);
    Format::putLe<4>(header, 0); // flags
    Format::putLe<8>(header, tableOffset);
    Format::putLe<8>(header, table.size());
    Format::putLe<4>(header, impl.entries.size());
    Format::putLe<4>(header, Format::crc32(table));
    Format::putLe<8>(header, summary.packageSize);
    header.resize(Format::c_headerSize, std::byte{0});
    impl.stream.seekp(0);
    impl.stream.write(reinterpret_cast<const char*>(header.data()), static_cast<std::streamsize>(header.size()));
    impl.stream.flush();
    if (!impl.stream)
    {
        return failWith(std::format("{} couldn't be written", displayPath(impl.temporary)));
    }
    impl.stream.close();

    // Renamed over the old package only now, complete: a crash before this leaves the old one untouched.
    std::error_code error;
    std::filesystem::rename(impl.temporary, impl.file, error);
    if (error)
    {
        return failWith(std::format("{} can't replace {}: {}", displayPath(impl.temporary), displayPath(impl.file),
                                    error.message()));
    }
    return summary;
}
} // namespace Meow2::FileSystem
