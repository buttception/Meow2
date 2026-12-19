/// @file
/// @brief The shadow atlas's squares (ShadowAtlas.h).

#include "Meow2/Graphics/Renderer/ShadowAtlas.h"

#include <Meow2/Core/Assert.h>

#include <algorithm>
#include <bit>

namespace Meow2::Renderer
{
ShadowAtlas::ShadowAtlas(const ShadowAtlasSettings& settings)
    : m_settings(settings)
{
    MEOW2_ASSERT(std::has_single_bit(settings.size) && std::has_single_bit(settings.minTile) &&
                     std::has_single_bit(settings.maxTile),
                 "A shadow atlas's sizes are powers of two");
    MEOW2_ASSERT(settings.minTile <= settings.maxTile && settings.maxTile <= settings.size,
                 "minTile <= maxTile <= size");
    clear();
}

void ShadowAtlas::clear()
{
    m_entries.clear();
    m_free.assign(levelOf(m_settings.minTile) + 1, {});
    m_free[0].emplace(0U, 0U);
}

std::size_t ShadowAtlas::levelOf(std::uint32_t size) const
{
    return static_cast<std::size_t>(std::countr_zero(m_settings.size) - std::countr_zero(size));
}

bool ShadowAtlas::take(std::uint32_t size, ShadowTile& out)
{
    const std::size_t wanted = levelOf(size);
    std::size_t level = wanted + 1;
    while (level > 0 && m_free[level - 1].empty())
    {
        --level; // nothing that small is free: look for a larger one to cut up
    }
    if (level == 0)
    {
        return false;
    }
    --level;
    const auto [x, y] = *m_free[level].begin();
    m_free[level].erase(m_free[level].begin());
    while (level < wanted)
    {
        // Cut in four: keep the first quarter, the other three are free.
        ++level;
        const std::uint32_t half = m_settings.size >> level;
        m_free[level].emplace(x + half, y);
        m_free[level].emplace(x, y + half);
        m_free[level].emplace(x + half, y + half);
    }
    out = {.x = x, .y = y, .size = size};
    return true;
}

void ShadowAtlas::give(const ShadowTile& tile)
{
    std::uint32_t x = tile.x;
    std::uint32_t y = tile.y;
    std::uint32_t size = tile.size;
    std::size_t level = levelOf(size);
    while (level > 0)
    {
        // The square it was cut from, and that one's other three quarters.
        const std::uint32_t px = x & ~(size * 2 - 1);
        const std::uint32_t py = y & ~(size * 2 - 1);
        const std::array<std::pair<std::uint32_t, std::uint32_t>, 4> quarters{
            {{px, py}, {px + size, py}, {px, py + size}, {px + size, py + size}}};
        std::set<std::pair<std::uint32_t, std::uint32_t>>& free = m_free[level];
        const bool whole = std::ranges::all_of(quarters, [&](const auto& quarter)
                                               { return quarter == std::pair{x, y} || free.contains(quarter); });
        if (!whole)
        {
            break;
        }
        for (const auto& quarter : quarters)
        {
            free.erase(quarter);
        }
        x = px;
        y = py;
        size *= 2;
        --level;
    }
    m_free[level].emplace(x, y);
}

bool ShadowAtlas::place(std::uint64_t key, std::uint32_t faces, std::uint32_t size)
{
    Entry entry{.placement = {.faces = faces}, .wanted = true};
    for (std::uint32_t face = 0; face < faces; ++face)
    {
        if (!take(size, entry.placement.tiles[face]))
        {
            for (std::uint32_t taken = 0; taken < face; ++taken)
            {
                give(entry.placement.tiles[taken]);
            }
            return false;
        }
    }
    m_entries[key] = entry;
    return true;
}

template <class Predicate>
void ShadowAtlas::release(Predicate&& drop)
{
    for (auto entry = m_entries.begin(); entry != m_entries.end();)
    {
        if (!drop(entry->second))
        {
            ++entry;
            continue;
        }
        for (std::uint32_t face = 0; face < entry->second.placement.faces; ++face)
        {
            give(entry->second.placement.tiles[face]);
        }
        entry = m_entries.erase(entry);
    }
}

std::uint32_t ShadowAtlas::update(std::span<const ShadowRequest> requests)
{
    for (auto& [key, entry] : m_entries)
    {
        entry.wanted = false;
    }
    std::vector<ShadowRequest> lights(requests.begin(), requests.end());
    std::sort(lights.begin(), lights.end(), [](const ShadowRequest& a, const ShadowRequest& b)
              { return a.importance != b.importance ? a.importance > b.importance : a.key < b.key; });

    // A light without room gives up what it had, so find() tells the truth.
    const auto forget = [this](std::uint64_t key)
    {
        if (const auto entry = m_entries.find(key); entry != m_entries.end())
        {
            for (std::uint32_t face = 0; face < entry->second.placement.faces; ++face)
            {
                give(entry->second.placement.tiles[face]);
            }
            m_entries.erase(entry);
        }
    };
    std::uint32_t faces = 0;
    std::uint64_t area = 0;
    std::vector<ShadowRequest> kept;
    for (ShadowRequest& light : lights)
    {
        MEOW2_ASSERT(light.faces > 0 && light.faces <= c_maxShadowFaces, "A light has 1 to 6 shadow maps");
        if (faces + light.faces > m_settings.maxFaces)
        {
            forget(light.key);
            continue; // a light with fewer maps may still fit
        }
        light.size = std::bit_ceil(std::clamp(light.size, m_settings.minTile, m_settings.maxTile));
        const ShadowPlacement* const placed = find(light.key);
        if (placed != nullptr && placed->faces == light.faces && placed->tiles[0].size == light.size * 2)
        {
            light.size *= 2; // one step too large is fine: no redrawing each time it crosses the line between sizes
        }
        faces += light.faces;
        area += std::uint64_t{light.size} * light.size * light.faces;
        kept.push_back(light);
    }

    const std::uint64_t room = std::uint64_t{m_settings.size} * m_settings.size;
    while (area > room)
    {
        // The largest maps are halved, the least important light's first; with all at the smallest, it goes.
        auto shrink = kept.end();
        for (auto light = kept.begin(); light != kept.end(); ++light)
        {
            if (light->size > m_settings.minTile && (shrink == kept.end() || light->size >= shrink->size))
            {
                shrink = light;
            }
        }
        if (shrink == kept.end())
        {
            const ShadowRequest& last = kept.back();
            area -= std::uint64_t{last.size} * last.size * last.faces;
            forget(last.key);
            kept.pop_back();
            continue;
        }
        area -= std::uint64_t{shrink->size} * shrink->size * shrink->faces * 3 / 4;
        shrink->size /= 2;
    }

    // Who stays where they are; the others are placed from large to small.
    std::vector<ShadowRequest> moving;
    for (const ShadowRequest& light : kept)
    {
        const auto entry = m_entries.find(light.key);
        if (entry != m_entries.end() && entry->second.placement.faces == light.faces &&
            entry->second.placement.tiles[0].size == light.size)
        {
            entry->second.wanted = true;
            continue;
        }
        forget(light.key);
        moving.push_back(light);
    }
    const auto bySize = [](const ShadowRequest& a, const ShadowRequest& b)
    {
        return a.size > b.size;
    };
    std::stable_sort(moving.begin(), moving.end(), bySize);
    bool fits = true;
    for (const ShadowRequest& light : moving)
    {
        if (place(light.key, light.faces, light.size))
        {
            continue;
        }
        release([](const Entry& entry) { return !entry.wanted; }); // lights out of view make room
        if (!place(light.key, light.faces, light.size))
        {
            fits = false;
            break;
        }
    }
    if (!fits)
    {
        // Room enough, but in pieces: everything is placed afresh, which always fits (see the class).
        clear();
        std::stable_sort(kept.begin(), kept.end(), bySize);
        for (const ShadowRequest& light : kept)
        {
            [[maybe_unused]] const bool placed = place(light.key, light.faces, light.size);
            MEOW2_ASSERT(placed, "Power-of-two squares placed from large to small fit");
        }
    }
    return static_cast<std::uint32_t>(requests.size() - kept.size());
}

const ShadowPlacement* ShadowAtlas::find(std::uint64_t key) const
{
    const auto entry = m_entries.find(key);
    return entry != m_entries.end() ? &entry->second.placement : nullptr;
}
} // namespace Meow2::Renderer
