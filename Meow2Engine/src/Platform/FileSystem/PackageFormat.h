/// @file
/// @brief The `.m2pak` file layout (version 1), shared by Package and PackageWriter; private to the FileSystem module.
///
/// Everything is little-endian, written byte by byte (never by copying a struct), so the layout is the same whatever
/// the compiler's padding or the machine's byte order:
///
/// ```
/// offset 0   header, 64 bytes
///              0  magic "M2PAK\x1A\r\n"    8 bytes
///              8  version                 u32   (1)
///             12  flags                   u32   (0)
///             16  table offset            u64
///             24  table size              u64   (records + paths)
///             32  entry count             u32
///             36  table CRC-32            u32
///             40  file size               u64   (the whole package: a truncated copy is caught at once)
///             48  reserved                16 bytes, zero
/// offset 64  the files' bytes, each starting on a 16-byte boundary (zero padding between them)
/// table      entry count × 48-byte records, sorted by path (byte order), then the paths, UTF-8, back to back
///              0  data offset             u64
///              8  stored size             u64   (bytes in the package)
///             16  size                    u64   (bytes once unpacked)
///             24  path offset             u32   (into the paths)
///             28  path length             u16
///             30  compression             u8    (PackageCompression)
///             31  reserved                u8
///             32  CRC-32 of the stored bytes   u32
///             36  reserved                12 bytes, zero
/// ```
///
/// The table comes last, so the writer can stream files without knowing how many there will be, then write the table
/// and go back to fill in the header.

#pragma once

#include "Meow2/Core/Result.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace Meow2::FileSystem::PackageFormat
{
/// @brief The first 8 bytes. The `\x1A\r\n` tail (as in PNG's signature) shows a package damaged by a text-mode copy
///        (which turns `\r\n` into `\n`) or read by a tool that stops at Ctrl+Z.
inline constexpr std::array<std::byte, 8> c_magic{std::byte{'M'}, std::byte{'2'},  std::byte{'P'},  std::byte{'A'},
                                                  std::byte{'K'}, std::byte{0x1A}, std::byte{'\r'}, std::byte{'\n'}};
inline constexpr std::uint32_t c_version = 1;                 ///< The layout this engine reads and writes.
inline constexpr std::size_t c_headerSize = 64;               ///< Bytes before the first file.
inline constexpr std::size_t c_recordSize = 48;               ///< Bytes per table record.
inline constexpr std::size_t c_dataAlignment = 16;            ///< Each file starts on a multiple of this.
inline constexpr std::uint32_t c_maxEntries = 1U << 20;       ///< More files than this is a damaged table.
inline constexpr std::uint64_t c_maxTableSize = 256ULL << 20; ///< Bytes; the same.
/// @brief The largest file a package may hold once unpacked, so a damaged size can't ask for an absurd allocation.
inline constexpr std::uint64_t c_maxFileSize = 4ULL << 30;
inline constexpr std::size_t c_maxPathLength = 0xFFFF; ///< The record's u16.

/// @brief Appends a little-endian unsigned number of `Size` bytes.
template <std::size_t Size>
void putLe(std::vector<std::byte>& out, std::uint64_t value)
{
    for (std::size_t i = 0; i < Size; ++i)
    {
        out.push_back(static_cast<std::byte>((value >> (8 * i)) & 0xFF));
    }
}

/// @brief Reads a little-endian unsigned number of `Size` bytes at `offset`.
/// @pre `offset + Size <= bytes.size()`.
template <std::size_t Size>
[[nodiscard]] std::uint64_t getLe(std::span<const std::byte> bytes, std::size_t offset)
{
    std::uint64_t value = 0;
    for (std::size_t i = 0; i < Size; ++i)
    {
        value |= static_cast<std::uint64_t>(bytes[offset + i]) << (8 * i);
    }
    return value;
}

/// @brief The CRC-32 (IEEE 802.3, the one zip and PNG use) of some bytes, continuing from `crc`.
/// @param bytes The bytes.
/// @param crc   The CRC of what came before; 0 to start.
/// @return The CRC.
[[nodiscard]] std::uint32_t crc32(std::span<const std::byte> bytes, std::uint32_t crc = 0) noexcept;

/// @brief Compresses bytes into one zstd frame (which records the original size).
/// @param bytes The bytes.
/// @param level 1 (fastest) to 22 (smallest).
/// @return The frame, or an OutOfMemory/InvalidArgument error from zstd.
/// @par Thread safety
/// Thread-safe: each call has its own context.
[[nodiscard]] Result<std::vector<std::byte>> zstdCompress(std::span<const std::byte> bytes, int level);

/// @brief Unpacks one zstd frame into exactly `out.size()` bytes.
/// @param frame The frame.
/// @param out   Where the bytes go; its size is the size the package records.
/// @return Nothing, or a ParseError when the frame is damaged or unpacks to another size.
/// @par Thread safety
/// Thread-safe: each call has its own context.
[[nodiscard]] Result<void> zstdDecompress(std::span<const std::byte> frame, std::span<std::byte> out);

/// @brief The highest level zstdCompress() takes.
[[nodiscard]] int zstdMaxLevel() noexcept;
} // namespace Meow2::FileSystem::PackageFormat
