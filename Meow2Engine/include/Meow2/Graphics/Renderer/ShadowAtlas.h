#pragma once

/// @file
/// @brief ShadowAtlas: which square of one big depth texture each light's shadow map is in.

#include <array>
#include <cstddef>
#include <cstdint>
#include <set>
#include <span>
#include <unordered_map>
#include <utility>
#include <vector>

namespace Meow2::Renderer
{
/// @brief The most maps one light has: a point light's six cube faces.
inline constexpr std::uint32_t c_maxShadowFaces = 6;

/// @brief A square of the atlas, in texels. Plain data.
struct ShadowTile
{
    std::uint32_t x = 0;    ///< Left edge.
    std::uint32_t y = 0;    ///< Top edge.
    std::uint32_t size = 0; ///< Width and height; a power of two, and x and y are multiples of it.

    /// @brief Whether two tiles are the same square.
    /// @param other The other tile.
    /// @return True if they are.
    bool operator==(const ShadowTile& other) const = default;
};

/// @brief A light that wants shadow maps this frame. Plain data.
struct ShadowRequest
{
    std::uint64_t key = 0;   ///< Names the light from frame to frame.
    std::uint32_t faces = 1; ///< Maps it needs: 1 (a cone) or 6 (a cube), all of one size.
    std::uint32_t size = 0;  ///< The size each should have; rounded up to a power of two and kept in range.
    float importance = 0.0F; ///< Who keeps their shadow when there isn't room for everyone: the larger.
};

/// @brief Where a light's maps are. Plain data.
struct ShadowPlacement
{
    std::uint32_t faces = 0;                          ///< How many of `tiles` are used.
    std::array<ShadowTile, c_maxShadowFaces> tiles{}; ///< Each face's square.
};

/// @brief The sizes a ShadowAtlas works with. Plain data.
struct ShadowAtlasSettings
{
    std::uint32_t size = 4096;    ///< Width and height of the texture; a power of two.
    std::uint32_t minTile = 128;  ///< The smallest map; a power of two.
    std::uint32_t maxTile = 1024; ///< The largest map; a power of two, at most `size`.
    std::uint32_t maxFaces = 256; ///< The most maps handed out in one update().
};

/// @brief Hands out squares of a shadow atlas to lights, frame after frame.
///
/// A light keeps its squares as long as its size stays right, so a map drawn once can be used for many frames; lights
/// that go out of view keep theirs too, until the room is needed. When everything asked for doesn't fit, the largest
/// maps are halved (the least important light's first), and only when all are at the smallest size do lights lose their
/// shadow, the least important first.
///
/// Squares are powers of two cut from larger ones (a buddy allocator in two dimensions). Power-of-two squares placed
/// from large to small always fit if their areas add up to no more than the atlas, so when the free space is too
/// broken up, update() places everything afresh and that always works.
/// @par Thread safety
/// Not thread-safe.
class ShadowAtlas
{
public:
    /// @brief Creates an empty atlas.
    /// @param settings Its sizes (powers of two, asserted).
    explicit ShadowAtlas(const ShadowAtlasSettings& settings = {});

    /// @brief Places this frame's lights.
    /// @param requests The lights in view that want shadows; keys are unique.
    /// @return How many got no room (their find() is null).
    std::uint32_t update(std::span<const ShadowRequest> requests);

    /// @brief Where a light's maps are.
    /// @param key The light's ShadowRequest::key.
    /// @return Its squares, until the next update(); null if it has none.
    [[nodiscard]] const ShadowPlacement* find(std::uint64_t key) const;

    /// @brief Forgets every light (the texture was made again).
    void clear();

    /// @brief The sizes it was made with.
    /// @return The settings.
    [[nodiscard]] const ShadowAtlasSettings& settings() const
    {
        return m_settings;
    }

private:
    /// @brief A light that has squares.
    struct Entry
    {
        ShadowPlacement placement{}; ///< Its squares.
        bool wanted = false;         ///< Asked for in the current update().
    };

    /// @brief The free list of a size.
    [[nodiscard]] std::size_t levelOf(std::uint32_t size) const;
    /// @brief Takes a free square, cutting up a larger one if needed. @return False if there's none.
    bool take(std::uint32_t size, ShadowTile& out);
    /// @brief Gives a square back, joining it with its three neighbours while all four are free.
    void give(const ShadowTile& tile);
    /// @brief Takes all of a light's squares, or none. @return False if they don't fit.
    bool place(std::uint64_t key, std::uint32_t faces, std::uint32_t size);
    /// @brief Gives back every square of the lights a test picks.
    template <class Predicate>
    void release(Predicate&& drop);

    ShadowAtlasSettings m_settings;
    /// Free squares by size (level 0 is the whole atlas, each level half the one before), ordered so the same requests
    /// always give the same places.
    std::vector<std::set<std::pair<std::uint32_t, std::uint32_t>>> m_free;
    std::unordered_map<std::uint64_t, Entry> m_entries;
};
} // namespace Meow2::Renderer
