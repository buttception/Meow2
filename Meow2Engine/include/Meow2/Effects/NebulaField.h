/// @file
/// @brief How thick a nebula is at a point: the noise its billows are made of, and the formula, the same on the CPU
/// (for
///        lightning and scripts) as in shaders/Nebula.hlsli (for the picture).
/// @see docs/wiki/Nebulas.md

#pragma once

#include <Meow2/Effects/Nebula.h>
#include <Meow2/Math/Color.h>
#include <Meow2/Math/Types.h>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace Meow2::Jobs
{
class JobSystem;
} // namespace Meow2::Jobs

namespace Meow2::Effects
{
/// @brief A cube of noise that fits onto itself on every side, in four kinds: billows (r), tears in their edges (g, b)
///        and slow variation (a). Every value from 0 to 1 is equally common in each, so a share of the noise is a share
///        of the space. The same on every computer.
/// @par Thread safety
/// Immutable after construction: any thread may read.
class NebulaNoise
{
public:
    /// @brief Texels along each side.
    static constexpr std::uint32_t c_size = 64;

    /// @brief Mip levels, down to one texel.
    static constexpr std::uint32_t c_mipLevels = 7;

    /// @brief Works it out: some tens of milliseconds on all cores.
    /// @param jobs Shares the work out; null: the calling thread does it all.
    explicit NebulaNoise(Jobs::JobSystem* jobs = nullptr);

    /// @brief The texels as a 3D texture takes them: RGBA8, every mip level after the one before it, tightly packed.
    /// @return The bytes.
    [[nodiscard]] std::span<const std::byte> texels() const noexcept
    {
        return m_texels;
    }

    /// @brief Reads it between texels, as the GPU does with a linear sampler.
    /// @param at Where; the cube repeats at every whole number.
    /// @return The four kinds, 0..1.
    [[nodiscard]] Math::Vec4 sample(const Math::Vec3& at) const noexcept;

private:
    std::vector<std::byte> m_texels;
};

/// @brief A nebula ready to be drawn and asked: its component with nonsense replaced, placed in the world. Plain data.
struct NebulaVolume
{
    std::uint64_t key = 0;    ///< Names it from frame to frame; not 0.
    Math::Vec3 center{};      ///< Its middle, world space.
    Math::Vec3 axisX{};       ///< Its axes, length 1, at right angles.
    Math::Vec3 axisY{};       ///< Ditto.
    Math::Vec3 axisZ{};       ///< Ditto.
    Math::Vec3 half{};        ///< Half its size along them, metres; > 0.
    bool box = false;         ///< Its outline: a box, or an ellipsoid.
    float coverage = 0.0F;    ///< Nebula::coverage.
    float softness = 0.0F;    ///< Nebula::softness.
    float detail = 0.0F;      ///< Nebula::detail.
    float noiseScale = 0.0F;  ///< Noise cubes per metre.
    Math::Vec3 noiseOffset{}; ///< Where in the noise its middle is, seed and drift included, 0..4.
    float extinction = 0.0F;  ///< The share of light lost per metre where it's thickest.
    Math::Color color{};      ///< Nebula::color.
    Math::Color colorDeep{};  ///< Nebula::colorDeep.
    Math::Color glow{};       ///< Nebula::glow, strength included.
    float sunlight = 0.0F;    ///< Nebula::sunlight.
    float anisotropy = 0.0F;  ///< Nebula::anisotropy.
};

/// @brief Places a nebula.
/// @param settings The component; values that make no sense are replaced.
/// @param world    The entity's transform; a skewed one is taken as the nearest without skew.
/// @param time     How long its billows have been moving, seconds.
/// @return The nebula, its `key` left 0; nothing if it's off or has no size.
[[nodiscard]] std::optional<NebulaVolume> placeNebula(const Nebula& settings, const Math::Mat4& world, double time);

/// @brief How thick a nebula is at a point.
/// @param noise  The noise.
/// @param nebula The nebula.
/// @param point  Where, world space.
/// @return 0 (nothing there) to 1 (its thickest).
[[nodiscard]] float nebulaDensity(const NebulaNoise& noise, const NebulaVolume& nebula, const Math::Vec3& point);

/// @brief How much of the light from one point reaches another through nebulas. Looks at up to 64 points on the way.
/// @param noise   The noise.
/// @param nebulas The nebulas.
/// @param from    One point, world space.
/// @param to      The other.
/// @return 1 (all of it) to 0 (none).
[[nodiscard]] float nebulaVisibility(const NebulaNoise& noise, std::span<const NebulaVolume> nebulas,
                                     const Math::Vec3& from, const Math::Vec3& to);
} // namespace Meow2::Effects
