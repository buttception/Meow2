/// @file
/// @brief The IDs of a prefab copy's entities (PrefabLink.h).

#include <Meow2/Core/Assert.h>
#include <Meow2/Scene/PrefabLink.h>

#include <cstdint>

namespace Meow2::Scene
{
namespace
{
/// @brief SplitMix64's finaliser: every input bit reaches every output bit. Fixed here rather than std::hash, whose
///        result may differ between standard libraries, because these IDs are saved in files.
constexpr std::uint64_t mix(std::uint64_t value)
{
    value ^= value >> 30U;
    value *= 0xBF58476D1CE4E5B9ULL;
    value ^= value >> 27U;
    value *= 0x94D049BB133111EBULL;
    value ^= value >> 31U;
    return value;
}
} // namespace

EntityId prefabEntityId(EntityId root, EntityId source)
{
    MEOW2_ASSERT(root.isValid() && source.isValid(), "a copy's entity needs its root and its source");
    std::uint64_t hash = 0x9E3779B97F4A7C15ULL;
    for (const std::uint64_t part : {root.uuid().high(), root.uuid().low(), source.uuid().high(), source.uuid().low()})
    {
        hash = mix(hash ^ part) + 0x9E3779B97F4A7C15ULL;
    }
    const std::uint64_t second = mix(hash);
    // The layout of techstack.md §24: the root's time, version 8, 12 hashed bits; the variant, the kind, 54 hashed
    // bits. 66 bits of hash per millisecond: two alike are as unlikely as two generators choosing the same node.
    const std::uint64_t high = (root.uuid().unixMilliseconds() << 16U) | (8ULL << 12U) | (second & 0xFFFULL);
    const std::uint64_t low = (0b10ULL << 62U) | (static_cast<std::uint64_t>(IdKind::Entity) << 54U) |
                              (mix(second ^ hash) & ((1ULL << 54U) - 1U));
    return EntityId{Uuid::fromParts(high, low)};
}
} // namespace Meow2::Scene
