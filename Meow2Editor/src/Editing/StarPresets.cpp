/// @file
/// @brief The ready-made stars (StarPresets.h).

#include "Editing/StarPresets.h"

#include <array>

namespace Meow2::Editor
{
namespace
{
using Scene::Star;

constexpr std::array c_kinds{
    StarKind{"yellowStar", "Yellow star"},
    StarKind{"orangeStar", "Orange star"},
    StarKind{"redDwarf", "Red dwarf"},
    StarKind{"whiteDwarf", "White dwarf"},
    StarKind{"brownDwarf", "Brown dwarf"},
    StarKind{"blueGiant", "Blue giant"},
    StarKind{"redGiant", "Red giant"},
    StarKind{"neutronStar", "Neutron star"},
    StarKind{"binary", "Two stars, close together"},
    StarKind{"trinary", "Three stars, close together"},
    StarKind{"distantSuns", "Three suns, far apart"},
};

// Colours are those of glowing gas at each type's temperature, more saturated than real ones, which all look nearly
// white. Sizes are a game's, not the real ones: what matters is how they compare.
constexpr Star c_yellow{};
constexpr Star c_orange{.color = {1.0F, 0.6F, 0.28F, 1.0F}, .radius = 85.0F, .intensity = 2.5F};
constexpr Star c_redDwarf{.color = {1.0F, 0.35F, 0.12F, 1.0F}, .radius = 40.0F, .intensity = 1.5F, .activity = 0.8F};
constexpr Star c_whiteDwarf{
    .color = {0.82F, 0.9F, 1.0F, 1.0F}, .radius = 12.0F, .intensity = 2.0F, .glow = 1.2F, .activity = 0.1F};
constexpr Star c_brownDwarf{
    .color = {0.7F, 0.15F, 0.1F, 1.0F}, .radius = 25.0F, .intensity = 0.4F, .glow = 0.5F, .activity = 1.0F};
constexpr Star c_blueGiant{
    .color = {0.45F, 0.65F, 1.0F, 1.0F}, .radius = 220.0F, .intensity = 6.0F, .glow = 1.3F, .activity = 0.3F};
constexpr Star c_redGiant{.color = {1.0F, 0.3F, 0.1F, 1.0F}, .radius = 350.0F, .intensity = 3.0F, .activity = 0.7F};
constexpr Star c_neutronStar{
    .color = {0.6F, 0.8F, 1.0F, 1.0F}, .radius = 5.0F, .intensity = 4.0F, .glow = 2.0F, .activity = 0.0F};

/// @brief A star that lights things only near it: `distance` metres away with its own intensity.
constexpr Star near(Star star, float distance)
{
    star.falloffDistance = distance;
    return star;
}

/// @brief Only a place: not turned or scaled.
Math::Transform at(float x, float y, float z)
{
    Math::Transform transform;
    transform.position = {x, y, z};
    return transform;
}
} // namespace

std::span<const StarKind> starKinds()
{
    return c_kinds;
}

std::vector<StarPart> starParts(std::string_view kind)
{
    // Ahead and a little up, where a new star is seen from the middle of the scene.
    const Math::Transform ahead = at(0.0F, 200.0F, 1500.0F);
    const auto one = [&ahead](std::string_view name, const Star& star)
    {
        return std::vector<StarPart>{{.name = name, .transform = ahead, .star = star}};
    };
    if (kind == "yellowStar")
    {
        return one("Yellow star", c_yellow);
    }
    if (kind == "orangeStar")
    {
        return one("Orange star", c_orange);
    }
    if (kind == "redDwarf")
    {
        return one("Red dwarf", c_redDwarf);
    }
    if (kind == "whiteDwarf")
    {
        return one("White dwarf", c_whiteDwarf);
    }
    if (kind == "brownDwarf")
    {
        return one("Brown dwarf", c_brownDwarf);
    }
    if (kind == "blueGiant")
    {
        return one("Blue giant", c_blueGiant);
    }
    if (kind == "redGiant")
    {
        return one("Red giant", c_redGiant);
    }
    if (kind == "neutronStar")
    {
        return one("Neutron star", c_neutronStar);
    }
    if (kind == "binary")
    {
        // Each as far from the root as the other is heavy, so turning the root makes them circle each other.
        return {{.name = "Two stars", .transform = ahead},
                {.name = "Yellow star", .transform = at(-140.0F, 0.0F, 0.0F), .star = c_yellow},
                {.name = "Red dwarf", .transform = at(320.0F, 30.0F, 0.0F), .star = c_redDwarf}};
    }
    if (kind == "trinary")
    {
        return {{.name = "Three stars", .transform = ahead},
                {.name = "Orange star", .transform = at(-160.0F, 0.0F, 0.0F), .star = c_orange},
                {.name = "White dwarf", .transform = at(110.0F, 60.0F, -40.0F), .star = c_whiteDwarf},
                {.name = "Red dwarf", .transform = at(520.0F, -60.0F, 200.0F), .star = c_redDwarf}};
    }
    if (kind == "distantSuns")
    {
        return {
            {.name = "Distant suns"},
            {.name = "Yellow star", .transform = at(0.0F, 400.0F, 4000.0F), .star = near(c_yellow, 3000.0F)},
            {.name = "Blue giant", .transform = at(16000.0F, 1500.0F, -3000.0F), .star = near(c_blueGiant, 4000.0F)},
            {.name = "Red giant", .transform = at(-15000.0F, -1000.0F, -6000.0F), .star = near(c_redGiant, 4000.0F)}};
    }
    return {};
}
} // namespace Meow2::Editor
