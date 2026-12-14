/// @file
/// @brief Writing game packages (`.m2pak`, Package.h): files are prepared (compressed) on any thread, then written in
///        order by one PackageWriter.
/// @see docs/wiki/Packaging.md

#pragma once

#include "Meow2/Core/Result.h"
#include "Meow2/Platform/FileSystem/Package.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace Meow2::FileSystem
{
/// @brief The zstd level packages use unless told otherwise: slow to pack, no slower to unpack than a fast level.
inline constexpr int c_defaultPackageCompressionLevel = 19;

/// @brief A file ready to be written into a package: its bytes as they'll be stored. Plain data.
struct PreparedPackageFile
{
    std::string path{};                                        ///< Its path inside the package (isValidPackagePath()).
    std::vector<std::byte> stored{};                           ///< The bytes as stored (compressed or not).
    std::uint64_t size = 0;                                    ///< Bytes once unpacked.
    std::uint32_t crc = 0;                                     ///< CRC-32 of `stored`.
    PackageCompression compression = PackageCompression::None; ///< How `stored` is kept.
};

/// @brief Prepares a file for a package: compresses it when asked, and keeps it as it is when compressing doesn't make
///        it smaller.
/// @param path        Its path inside the package.
/// @param bytes       Its contents.
/// @param compression The compression wanted.
/// @param level       zstd's level, 1 to 22 (with PackageCompression::Zstd).
/// @return The prepared file; InvalidArgument for a bad path or level; zstd's error.
/// @par Thread safety
/// Thread-safe: it only uses its arguments, so files can be compressed in parallel (the slow part of packing).
[[nodiscard]] Result<PreparedPackageFile> preparePackageFile(std::string path, std::span<const std::byte> bytes,
                                                             PackageCompression compression,
                                                             int level = c_defaultPackageCompressionLevel);

/// @brief What a finished package holds. Plain data.
struct PackageSummary
{
    std::size_t files = 0;           ///< Files in it.
    std::uint64_t size = 0;          ///< Their bytes once unpacked.
    std::uint64_t storedSize = 0;    ///< Their bytes as stored.
    std::uint64_t packageSize = 0;   ///< The package file's size (data, padding, header and table).
    std::size_t compressedFiles = 0; ///< Files stored compressed.
};

/// @brief Writes a package: create(), add() each file, then finish().
///
/// The package is written to `<file>.tmp` and renamed over `file` by finish(), so a failed or abandoned package never
/// leaves a half-written file under the real name (a writer destroyed before finish() deletes its temporary file).
/// Files may be added in any order; the table is sorted when it's written.
/// @par Thread safety
/// Not thread-safe: one thread adds and finishes (prepare files in parallel with preparePackageFile()).
class PackageWriter
{
public:
    /// @brief Starts a package.
    /// @param file Where it goes; its folder must exist. An existing file is replaced by finish().
    /// @return The writer; IoError when the temporary file can't be made.
    [[nodiscard]] static Result<PackageWriter> create(const std::filesystem::path& file);

    /// @brief Takes over the package being written.
    /// @param other Left empty: destroying it deletes nothing.
    PackageWriter(PackageWriter&& other) noexcept;

    /// @brief Takes over the package being written; one this writer had unfinished is abandoned (its file deleted).
    /// @param other Left empty.
    /// @return This writer.
    PackageWriter& operator=(PackageWriter&& other) noexcept;

    PackageWriter(const PackageWriter&) = delete;            ///< Not copyable: one file being written.
    PackageWriter& operator=(const PackageWriter&) = delete; ///< Not copyable: one file being written.

    /// @brief Deletes the temporary file unless finish() succeeded.
    ~PackageWriter();

    /// @brief Appends a prepared file.
    /// @param file The file (from preparePackageFile(), or filled in by hand with a matching CRC).
    /// @return Nothing; InvalidArgument for a bad path; AlreadyExists for a path added before; IoError when writing
    ///         fails (the package is then unusable: finish() fails too).
    [[nodiscard]] Result<void> add(PreparedPackageFile file);

    /// @brief Prepares and appends a file (preparePackageFile() and add() in one).
    /// @param path        Its path inside the package.
    /// @param bytes       Its contents.
    /// @param compression The compression wanted.
    /// @param level       zstd's level.
    /// @return As preparePackageFile() and add().
    [[nodiscard]] Result<void> add(std::string path, std::span<const std::byte> bytes,
                                   PackageCompression compression = PackageCompression::Zstd,
                                   int level = c_defaultPackageCompressionLevel);

    /// @brief Writes the table and the header, and renames the package into place.
    /// @return What it holds; IoError when it can't be written or renamed (the temporary file is then deleted).
    /// @post The writer is done: add() and finish() fail.
    [[nodiscard]] Result<PackageSummary> finish();

private:
    struct Impl;
    explicit PackageWriter(std::unique_ptr<Impl> impl);

    std::unique_ptr<Impl> m_impl; ///< Null once moved from.
};
} // namespace Meow2::FileSystem
