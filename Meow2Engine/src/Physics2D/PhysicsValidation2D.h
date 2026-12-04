#pragma once

/// @file
/// @brief Checks of 2D physics inputs that every backend shares, so they all refuse the same things the same way.

#include <Meow2/Core/Result.h>
#include <Meow2/Physics2D/PhysicsTypes2D.h>

#include <cstdint>

namespace Meow2::Physics2D
{
/// @brief Checks a world description: 1 to c_maxCollisionLayers layers, 1 to 16 sub-steps, room for at least one
///        body, finite gravity.
/// @param desc The description.
/// @return Nothing, or ErrorCode::InvalidArgument naming the problem.
[[nodiscard]] Result<void> validateWorldDesc(const PhysicsWorldDesc& desc);

/// @brief Checks a shape: finite sizes above 0, a polygon of 3 to c_maxPolygonPoints points spanning an area, a
///        segment of some length, a chain of at least 2 points (3 for a loop) without neighbours closer than 1 cm, a
///        compound with parts, and segments and chains only on bodies that may have them.
/// @param shape  The shape.
/// @param motion How the body moves: segments can't be on a dynamic body, chains only on a static one.
/// @return Nothing, or ErrorCode::InvalidArgument naming the problem.
[[nodiscard]] Result<void> validateShape(const ShapeDesc& shape, MotionType motion);

/// @brief Checks a shape used in a query (castShape(), overlap()): a circle, box, capsule or polygon, and valid.
/// @param shape The shape.
/// @return Nothing, or ErrorCode::InvalidArgument.
[[nodiscard]] Result<void> validateQueryShape(const ShapeDesc& shape);

/// @brief Checks a body description: its shape, a layer below the world's count, a finite position and angle,
///        density, mass and damping not below 0, friction and restitution in range, a one-way direction that isn't
///        zero.
/// @param desc       The body.
/// @param layerCount The world's PhysicsWorldDesc::layerCount.
/// @return Nothing, or ErrorCode::InvalidArgument naming the problem.
[[nodiscard]] Result<void> validateBodyDesc(const BodyDesc& desc, std::uint32_t layerCount);

/// @brief Checks a joint description: body A set and different from body B, finite anchors and axis, a slider's
///        axis not zero, finite limits in range (a hinge's in radians, min −π..0 and max 0..π; a slider's min ≤ 0 ≤
///        max; a distance's 0 ≤ min ≤ max with max above 0). Whether the bodies exist is the world's to check.
/// @param desc The joint.
/// @return Nothing, or ErrorCode::InvalidArgument naming the problem.
[[nodiscard]] Result<void> validateJointDesc(const JointDesc& desc);

/// @brief The smallest radius a character may have: Box2D's mover needs more than twice its linear slop.
inline constexpr float c_minCharacterRadius = 0.02F;

/// @brief Checks a character description: a radius of at least c_minCharacterRadius and a height above twice it, a
///        slope of 0 to π/2, a step height of at least 0, a mass above 0, a finite position and a layer below the
///        world's count.
/// @param desc       The character.
/// @param layerCount The world's PhysicsWorldDesc::layerCount.
/// @return Nothing, or ErrorCode::InvalidArgument naming the problem.
[[nodiscard]] Result<void> validateCharacterDesc(const CharacterDesc& desc, std::uint32_t layerCount);

/// @brief Whether two layers collide under a world's masks (both directions must allow it).
/// @param desc The world's description.
/// @param a    One layer.
/// @param b    The other.
/// @return True if bodies in them collide.
[[nodiscard]] bool layersCollide(const PhysicsWorldDesc& desc, std::uint32_t a, std::uint32_t b);
} // namespace Meow2::Physics2D
