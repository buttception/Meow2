/// @file
/// @brief The package format's helpers (PackageFormat.h): CRC-32 and zstd.

#include "Platform/FileSystem/PackageFormat.h"

#include "Meow2/Core/Memory/GlobalTracking.h"

#define ZSTD_STATIC_LINKING_ONLY // ZSTD_customMem: the engine's tracker allocates for zstd
#include <zstd.h>

#include <format>
#include <memory>
#include <new>

namespace Meow2::FileSystem::PackageFormat
{
namespace
{
/// @brief The CRC-32 table (reflected polynomial 0xEDB88320), built at compile time.
constexpr std::array<std::uint32_t, 256> c_crcTable = []
{
    std::array<std::uint32_t, 256> table{};
    for (std::uint32_t i = 0; i < 256; ++i)
    {
        std::uint32_t value = i;
        for (int bit = 0; bit < 8; ++bit)
        {
            value = (value & 1U) != 0 ? 0xEDB88320U ^ (value >> 1) : value >> 1;
        }
        table[i] = value;
    }
    return table;
}();

// zstd's allocation hooks: its contexts are counted under MemTag::Assets (techstack.md §6). The tracker throws
// std::bad_alloc, which must not cross into C: a failed allocation is a null pointer to zstd, which reports it.
// [[maybe_unused]]: without memory tracking (Release, sanitizer builds) zstd's own malloc is used.
[[maybe_unused]] void* zstdAllocate(void* /*opaque*/, std::size_t size)
{
    try
    {
        return Memory::globalTracker().allocateTagged(size, alignof(std::max_align_t), Memory::MemTag::Assets);
    }
    catch (const std::bad_alloc&)
    {
        return nullptr;
    }
}

[[maybe_unused]] void zstdFree(void* /*opaque*/, void* block)
{
    if (block != nullptr)
    {
        Memory::globalTracker().deallocateUnsized(block);
    }
}

/// @brief The allocator zstd's contexts use: the tracker's when it tracks memory, zstd's own else.
ZSTD_customMem customMemory()
{
    if constexpr (Memory::c_memoryTrackingAvailable)
    {
        return ZSTD_customMem{.customAlloc = zstdAllocate, .customFree = zstdFree, .opaque = nullptr};
    }
    else
    {
        return ZSTD_customMem{.customAlloc = nullptr, .customFree = nullptr, .opaque = nullptr};
    }
}

/// @brief Frees a context when it goes out of scope.
struct CCtxDeleter
{
    void operator()(ZSTD_CCtx* context) const noexcept
    {
        ZSTD_freeCCtx(context);
    }
};

/// @brief Frees a context when it goes out of scope.
struct DCtxDeleter
{
    void operator()(ZSTD_DCtx* context) const noexcept
    {
        ZSTD_freeDCtx(context);
    }
};
} // namespace

std::uint32_t crc32(std::span<const std::byte> bytes, std::uint32_t crc) noexcept
{
    crc = ~crc;
    for (const std::byte value : bytes)
    {
        crc = c_crcTable[(crc ^ static_cast<std::uint32_t>(value)) & 0xFFU] ^ (crc >> 8);
    }
    return ~crc;
}

Result<std::vector<std::byte>> zstdCompress(std::span<const std::byte> bytes, int level)
{
    const std::unique_ptr<ZSTD_CCtx, CCtxDeleter> context{ZSTD_createCCtx_advanced(customMemory())};
    if (context == nullptr)
    {
        return fail(ErrorCode::OutOfMemory, "zstd: no memory for a compression context");
    }
    std::vector<std::byte> frame(ZSTD_compressBound(bytes.size()));
    const std::size_t written =
        ZSTD_compressCCtx(context.get(), frame.data(), frame.size(), bytes.data(), bytes.size(), level);
    if (ZSTD_isError(written) != 0U)
    {
        return fail(ErrorCode::InvalidArgument, std::format("zstd: {}", ZSTD_getErrorName(written)));
    }
    frame.resize(written);
    return frame;
}

Result<void> zstdDecompress(std::span<const std::byte> frame, std::span<std::byte> out)
{
    // The frame records its own size; it must be the one the package's table gives, or the table or the data is
    // damaged.
    const unsigned long long recorded = ZSTD_getFrameContentSize(frame.data(), frame.size());
    if (recorded == ZSTD_CONTENTSIZE_ERROR || recorded == ZSTD_CONTENTSIZE_UNKNOWN || recorded != out.size())
    {
        return fail(ErrorCode::ParseError, "zstd: the frame's size doesn't match the package's table");
    }
    const std::unique_ptr<ZSTD_DCtx, DCtxDeleter> context{ZSTD_createDCtx_advanced(customMemory())};
    if (context == nullptr)
    {
        return fail(ErrorCode::OutOfMemory, "zstd: no memory for a decompression context");
    }
    const std::size_t written = ZSTD_decompressDCtx(context.get(), out.data(), out.size(), frame.data(), frame.size());
    if (ZSTD_isError(written) != 0U)
    {
        return fail(ErrorCode::ParseError, std::format("zstd: {}", ZSTD_getErrorName(written)));
    }
    if (written != out.size())
    {
        return fail(ErrorCode::ParseError, "zstd: the frame unpacked to fewer bytes than recorded");
    }
    return {};
}

int zstdMaxLevel() noexcept
{
    return ZSTD_maxCLevel();
}
} // namespace Meow2::FileSystem::PackageFormat
