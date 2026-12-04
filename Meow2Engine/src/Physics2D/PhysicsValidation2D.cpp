/// @file
/// @brief The shared checks of 2D physics inputs (PhysicsValidation2D.h).

#include "Physics2D/PhysicsValidation2D.h"

#include <cmath>
#include <format>
#include <numbers>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace Meow2::Physics2D
{
namespace
{
/// @brief The most solver sub-steps a world may take per step.
constexpr std::uint32_t c_maxSubSteps = 16;

/// @brief A size that's a finite number above 0.
bool positive(float value)
{
    return std::isfinite(value) && value > 0.0F;
}

/// @brief A vector whose components are both finite numbers.
bool finite(const Math::Vec2& value)
{
    return std::isfinite(value.x) && std::isfinite(value.y);
}

/// @brief The squared distance between two points.
float distanceSquared(const Math::Vec2& a, const Math::Vec2& b)
{
    const float x = a.x - b.x;
    const float y = a.y - b.y;
    return x * x + y * y;
}

/// @brief Whether points enclose an area: not all on one line. A hull of them would be flat, with no mass; Box2D
///        refuses it too, but this says why the same way for every backend.
///
/// Takes the point farthest from the first, then the one farthest from that line; the points span an area when that
/// distance isn't tiny next to the points' size.
bool spansArea(const std::vector<Math::Vec2>& points)
{
    const Math::Vec2& origin = points.front();
    const Math::Vec2* farthest = &origin;
    float size = 0.0F;
    for (const Math::Vec2& point : points)
    {
        if (const float d = distanceSquared(point, origin); d > size)
        {
            size = d;
            farthest = &point;
        }
    }
    const float axisX = farthest->x - origin.x;
    const float axisY = farthest->y - origin.y;
    float area = 0.0F; // twice the largest triangle's area: |axis × (p − origin)|
    for (const Math::Vec2& point : points)
    {
        area = std::fmax(area, std::abs(axisX * (point.y - origin.y) - axisY * (point.x - origin.x)));
    }
    // `size` is a squared length L²; the area term grows like L² too. Box2D welds points closer than 5 mm, so a
    // shape must also be bigger than that.
    return size > 1e-4F && area > 1e-4F * size;
}

Unexpected<Error> invalid(std::string message)
{
    return fail(ErrorCode::InvalidArgument, std::move(message));
}

Result<void> validateConvex(const CompoundPartShape& shape, std::string_view where)
{
    return std::visit(
        [where](const auto& convex) -> Result<void>
        {
            using Shape = std::decay_t<decltype(convex)>;
            if constexpr (std::is_same_v<Shape, CircleShape>)
            {
                if (!positive(convex.radius))
                {
                    return invalid(std::format("{}circle radius must be above 0", where));
                }
            }
            else if constexpr (std::is_same_v<Shape, BoxShape>)
            {
                if (!positive(convex.halfExtents.x) || !positive(convex.halfExtents.y))
                {
                    return invalid(std::format("{}box half extents must be above 0", where));
                }
            }
            else if constexpr (std::is_same_v<Shape, CapsuleShape>)
            {
                if (!positive(convex.halfHeight) || !positive(convex.radius))
                {
                    return invalid(std::format("{}capsule half height and radius must be above 0", where));
                }
            }
            else
            {
                static_assert(std::is_same_v<Shape, PolygonShape>);
                if (convex.points.size() < 3 || convex.points.size() > c_maxPolygonPoints)
                {
                    return invalid(std::format("{}a polygon needs 3 to {} points, not {}", where, c_maxPolygonPoints,
                                               convex.points.size()));
                }
                for (const Math::Vec2& point : convex.points)
                {
                    if (!finite(point))
                    {
                        return invalid(std::format("{}polygon points must be finite", where));
                    }
                }
                if (!spansArea(convex.points))
                {
                    return invalid(std::format("{}a polygon's points must not all be on one line", where));
                }
                if (!(convex.radius >= 0.0F) || !std::isfinite(convex.radius))
                {
                    return invalid(std::format("{}polygon radius must be at least 0", where));
                }
            }
            return {};
        },
        shape);
}
} // namespace

Result<void> validateWorldDesc(const PhysicsWorldDesc& desc)
{
    if (desc.layerCount == 0 || desc.layerCount > c_maxCollisionLayers)
    {
        return invalid(std::format("layerCount must be 1 to {}, not {}", c_maxCollisionLayers, desc.layerCount));
    }
    if (desc.subSteps == 0 || desc.subSteps > c_maxSubSteps)
    {
        return invalid(std::format("subSteps must be 1 to {}, not {}", c_maxSubSteps, desc.subSteps));
    }
    if (desc.maxBodies == 0)
    {
        return invalid("maxBodies must be above 0");
    }
    if (!finite(desc.gravity))
    {
        return invalid("gravity must be finite");
    }
    return {};
}

Result<void> validateShape(const ShapeDesc& shape, MotionType motion)
{
    if (const auto* segment = std::get_if<SegmentShape>(&shape))
    {
        if (motion == MotionType::Dynamic)
        {
            return invalid("a segment can't be on a dynamic body (it has no area, so no mass; use a box or capsule)");
        }
        if (!finite(segment->start) || !finite(segment->end) || distanceSquared(segment->start, segment->end) < 1e-4F)
        {
            return invalid("a segment needs two different, finite ends");
        }
        return {};
    }
    if (const auto* chain = std::get_if<ChainShape>(&shape))
    {
        if (motion != MotionType::Static)
        {
            return invalid("a chain can only be on a static body");
        }
        if (const std::size_t least = chain->loop ? 3 : 2; chain->points.size() < least)
        {
            return invalid(std::format("a chain{} needs at least {} points, not {}", chain->loop ? " loop" : "", least,
                                       chain->points.size()));
        }
        for (std::size_t i = 0; i < chain->points.size(); ++i)
        {
            const Math::Vec2& point = chain->points[i];
            const Math::Vec2& next = chain->points[(i + 1) % chain->points.size()];
            if (!finite(point))
            {
                return invalid("chain points must be finite");
            }
            // The last point's neighbour is the first only in a loop.
            if ((i + 1 < chain->points.size() || chain->loop) && distanceSquared(point, next) < 1e-4F)
            {
                return invalid(
                    std::format("chain points {} and {} are less than 1 cm apart", i, (i + 1) % chain->points.size()));
            }
        }
        return {};
    }
    if (const auto* compound = std::get_if<CompoundShape>(&shape))
    {
        if (compound->parts.empty())
        {
            return invalid("a compound shape needs at least one part");
        }
        for (std::size_t i = 0; i < compound->parts.size(); ++i)
        {
            const CompoundPart& part = compound->parts[i];
            if (!finite(part.position) || !std::isfinite(part.angle))
            {
                return invalid(std::format("compound part {}: position and angle must be finite", i));
            }
            if (Result<void> valid = validateConvex(part.shape, std::format("compound part {}: ", i)); !valid)
            {
                return valid;
            }
        }
        return {};
    }
    return validateQueryShape(shape);
}

Result<void> validateQueryShape(const ShapeDesc& shape)
{
    return std::visit(
        [](const auto& convex) -> Result<void>
        {
            using Shape = std::decay_t<decltype(convex)>;
            if constexpr (std::is_same_v<Shape, CircleShape> || std::is_same_v<Shape, BoxShape> ||
                          std::is_same_v<Shape, CapsuleShape> || std::is_same_v<Shape, PolygonShape>)
            {
                return validateConvex(convex, "");
            }
            else
            {
                return invalid("queries take a circle, box, capsule or polygon");
            }
        },
        shape);
}

Result<void> validateBodyDesc(const BodyDesc& desc, std::uint32_t layerCount)
{
    if (Result<void> shape = validateShape(desc.shape, desc.motion); !shape)
    {
        return shape;
    }
    if (desc.layer >= layerCount)
    {
        return invalid(std::format("layer {} is outside the world's {} layers", desc.layer, layerCount));
    }
    if (!finite(desc.position) || !std::isfinite(desc.angle) || !finite(desc.linearVelocity) ||
        !std::isfinite(desc.angularVelocity))
    {
        return invalid("position, angle and velocities must be finite");
    }
    if (!(desc.density > 0.0F) || !std::isfinite(desc.density) || !(desc.mass >= 0.0F) || !std::isfinite(desc.mass) ||
        !(desc.linearDamping >= 0.0F) || !(desc.angularDamping >= 0.0F) || !(desc.friction >= 0.0F) ||
        !(desc.restitution >= 0.0F && desc.restitution <= 1.0F) || !std::isfinite(desc.gravityScale))
    {
        return invalid("density must be above 0, mass and damping and friction at least 0, restitution 0 to 1");
    }
    if (desc.oneWay &&
        (!finite(desc.oneWayUp) || desc.oneWayUp.x * desc.oneWayUp.x + desc.oneWayUp.y * desc.oneWayUp.y < 1e-6F))
    {
        return invalid("a one-way platform needs a direction (oneWayUp) that isn't zero");
    }
    return {};
}

Result<void> validateJointDesc(const JointDesc& desc)
{
    if (!isSet(desc.bodyA))
    {
        return invalid("a joint needs body A");
    }
    if (desc.bodyA == desc.bodyB)
    {
        return invalid("a joint needs two different bodies (bodyB unset: the world)");
    }
    if (!finite(desc.anchor) || !finite(desc.anchorB) || !finite(desc.axis))
    {
        return invalid("a joint's anchors and axis must be finite");
    }
    if (desc.type == JointType::Slider && desc.axis.x * desc.axis.x + desc.axis.y * desc.axis.y < 1e-8F)
    {
        return invalid("a slider joint needs an axis");
    }
    if (!std::isfinite(desc.minLimit) || !std::isfinite(desc.maxLimit))
    {
        return invalid("a joint's limits must be finite");
    }
    constexpr float c_pi = std::numbers::pi_v<float>;
    switch (desc.type)
    {
        case JointType::Hinge:
            if (desc.limited &&
                !(desc.minLimit >= -c_pi && desc.minLimit <= 0.0F && desc.maxLimit >= 0.0F && desc.maxLimit <= c_pi))
            {
                return invalid("a hinge's limits are radians: min from -pi to 0, max from 0 to pi");
            }
            break;
        case JointType::Slider:
            if (desc.limited && !(desc.minLimit <= 0.0F && desc.maxLimit >= 0.0F))
            {
                return invalid("a slider's limits are metres: min at most 0, max at least 0");
            }
            break;
        case JointType::Distance:
            if (!(desc.minLimit >= 0.0F && desc.maxLimit >= desc.minLimit && desc.maxLimit > 0.0F))
            {
                return invalid("a distance joint needs 0 <= min <= max, max above 0");
            }
            break;
        case JointType::Fixed:
            break;
    }
    return {};
}

Result<void> validateCharacterDesc(const CharacterDesc& desc, std::uint32_t layerCount)
{
    if (!(desc.radius >= c_minCharacterRadius) || !positive(desc.height) || desc.height <= 2.0F * desc.radius)
    {
        return invalid("a character needs a radius of at least 0.02 m and a height above twice it");
    }
    if (!(desc.maxSlope >= 0.0F && desc.maxSlope <= std::numbers::pi_v<float> * 0.5F))
    {
        return invalid("a character's max slope is radians from 0 to pi/2");
    }
    if (!(desc.stepHeight >= 0.0F) || !std::isfinite(desc.stepHeight) || !positive(desc.mass))
    {
        return invalid("a character's step height must be at least 0 and its mass above 0");
    }
    if (!finite(desc.position))
    {
        return invalid("a character's position must be finite");
    }
    if (desc.layer >= layerCount)
    {
        return invalid(std::format("layer {} is outside the world's {} layers", desc.layer, layerCount));
    }
    return {};
}

bool layersCollide(const PhysicsWorldDesc& desc, std::uint32_t a, std::uint32_t b)
{
    return (desc.layerMasks[a] & (1U << b)) != 0 && (desc.layerMasks[b] & (1U << a)) != 0;
}
} // namespace Meow2::Physics2D
