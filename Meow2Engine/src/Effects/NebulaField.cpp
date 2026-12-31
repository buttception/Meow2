/// @file
/// @brief The nebulas' noise and density (NebulaField.h).

#include <Meow2/Core/Jobs/JobSystem.h>
#include <Meow2/Effects/NebulaField.h>
#include <Meow2/Math/Random.h>
#include <Meow2/Math/Scalar.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>

namespace Meow2::Effects
{
namespace
{
using Math::Vec3;

constexpr std::uint32_t c_size = NebulaNoise::c_size;
constexpr std::size_t c_texels = std::size_t{c_size} * c_size * c_size;

/// @brief Billows along a side of the noise cube, so a billow's size is a quarter of it.
constexpr float c_billows = 4.0F;

/// @brief How often the tears repeat, and the slow variation, per billow cube. Nebula.hlsli has the same numbers.
constexpr float c_detailScale = 4.0F;
constexpr float c_wideScale = 0.25F;

/// @brief Mixes three whole numbers into 32 random-looking bits (Jarzynski and Olano's pcg3d, one round more mixed).
std::array<std::uint32_t, 3> hash(std::uint32_t x, std::uint32_t y, std::uint32_t z)
{
    x = x * 1664525U + 1013904223U;
    y = y * 1664525U + 1013904223U;
    z = z * 1664525U + 1013904223U;
    x += y * z;
    y += z * x;
    z += x * y;
    x ^= x >> 16U;
    y ^= y >> 16U;
    z ^= z >> 16U;
    x += y * z;
    y += z * x;
    z += x * y;
    return {x, y, z};
}

/// @brief Hashed bits as 0..1.
float unit(std::uint32_t bits)
{
    return static_cast<float>(bits >> 8U) * (1.0F / 16777216.0F);
}

/// @brief How far a point is from the nearest of the points strewn over a grid that repeats, one per cell (Worley
///        1996): 1 at such a point, falling to about 0 between them.
float worley(const Vec3& at, std::uint32_t cells, std::uint32_t kind)
{
    const Vec3 p{at.x * static_cast<float>(cells), at.y * static_cast<float>(cells), at.z * static_cast<float>(cells)};
    const std::array<int, 3> cell{static_cast<int>(p.x), static_cast<int>(p.y), static_cast<int>(p.z)};
    const int count = static_cast<int>(cells);
    float nearest = std::numeric_limits<float>::max();
    for (int z = -1; z <= 1; ++z)
    {
        for (int y = -1; y <= 1; ++y)
        {
            for (int x = -1; x <= 1; ++x)
            {
                const auto wrapped = [count](int value)
                {
                    return static_cast<std::uint32_t>((value + count) % count);
                };
                const auto bits = hash(wrapped(cell[0] + x), wrapped(cell[1] + y), wrapped(cell[2] + z) + kind * 977U);
                const float dx = static_cast<float>(cell[0] + x) + unit(bits[0]) - p.x;
                const float dy = static_cast<float>(cell[1] + y) + unit(bits[1]) - p.y;
                const float dz = static_cast<float>(cell[2] + z) + unit(bits[2]) - p.z;
                nearest = std::min(nearest, dx * dx + dy * dy + dz * dz);
            }
        }
    }
    return 1.0F - std::sqrt(nearest);
}

/// @brief Smooth hills and valleys that repeat (Perlin 2002): slopes in random directions at whole numbers, blended.
float perlin(const Vec3& at, std::uint32_t cells, std::uint32_t kind)
{
    const Vec3 p{at.x * static_cast<float>(cells), at.y * static_cast<float>(cells), at.z * static_cast<float>(cells)};
    const std::array<std::uint32_t, 3> cell{static_cast<std::uint32_t>(p.x), static_cast<std::uint32_t>(p.y),
                                            static_cast<std::uint32_t>(p.z)};
    const Vec3 f{p.x - static_cast<float>(cell[0]), p.y - static_cast<float>(cell[1]),
                 p.z - static_cast<float>(cell[2])};
    const auto fade = [](float t)
    {
        return t * t * t * (t * (t * 6.0F - 15.0F) + 10.0F);
    };
    std::array<float, 8> corners{};
    for (std::uint32_t i = 0; i < 8; ++i)
    {
        const std::uint32_t x = i & 1U;
        const std::uint32_t y = (i >> 1U) & 1U;
        const std::uint32_t z = i >> 2U;
        const auto bits = hash((cell[0] + x) % cells, (cell[1] + y) % cells, (cell[2] + z) % cells + kind * 1013U);
        corners[i] = (unit(bits[0]) * 2.0F - 1.0F) * (f.x - static_cast<float>(x)) +
                     (unit(bits[1]) * 2.0F - 1.0F) * (f.y - static_cast<float>(y)) +
                     (unit(bits[2]) * 2.0F - 1.0F) * (f.z - static_cast<float>(z));
    }
    const float u = fade(f.x);
    const float v = fade(f.y);
    const float w = fade(f.z);
    const float low = Math::lerp(Math::lerp(corners[0], corners[1], u), Math::lerp(corners[2], corners[3], u), v);
    const float high = Math::lerp(Math::lerp(corners[4], corners[5], u), Math::lerp(corners[6], corners[7], u), v);
    return Math::lerp(low, high, w);
}

/// @brief The four kinds at a point, on any scale: makeEven() puts them on theirs.
std::array<float, 4> noiseAt(const Vec3& at)
{
    const float billows = worley(at, 4, 0) * 0.6F + worley(at, 8, 1) * 0.27F + worley(at, 16, 2) * 0.13F;
    const float hills = perlin(at, 4, 0) + perlin(at, 8, 1) * 0.5F + perlin(at, 16, 2) * 0.25F;
    return {billows + hills * 0.55F, worley(at, 8, 3) * 0.65F + worley(at, 16, 4) * 0.35F, worley(at, 16, 5),
            perlin(at, 2, 3) + perlin(at, 4, 4) * 0.5F + perlin(at, 8, 5) * 0.25F};
}

/// @brief Replaces each value by the share of values below it, so all of 0..1 is equally common: "coverage 0.6" then
///        means that 0.6 of the space is filled, whatever the noise is like.
void makeEven(std::span<const float> values, std::span<std::byte> texels, std::size_t channel)
{
    constexpr std::size_t c_bins = 4096;
    const auto [low, high] = std::ranges::minmax(values);
    const float scale = static_cast<float>(c_bins - 1) / std::max(high - low, 1e-6F);
    std::vector<std::uint32_t> below(c_bins + 1, 0);
    for (const float value : values)
    {
        ++below[static_cast<std::size_t>((value - low) * scale) + 1];
    }
    for (std::size_t bin = 1; bin <= c_bins; ++bin)
    {
        below[bin] += below[bin - 1];
    }
    for (std::size_t i = 0; i < values.size(); ++i)
    {
        const auto bin = static_cast<std::size_t>((values[i] - low) * scale);
        const float share = static_cast<float>(below[bin] + below[bin + 1]) * 0.5F / static_cast<float>(values.size());
        texels[i * 4 + channel] = static_cast<std::byte>(share * 255.0F + 0.5F);
    }
}

/// @brief A value in a range, or a fallback for one that isn't a number.
float within(float value, float low, float high, float fallback)
{
    return std::isfinite(value) ? std::clamp(value, low, high) : fallback;
}

/// @brief A colour with no negative or infinite parts, multiplied.
Math::Color light(const Math::Color& color, float most, float strength = 1.0F)
{
    return {within(color.r, 0.0F, most, 0.0F) * strength, within(color.g, 0.0F, most, 0.0F) * strength,
            within(color.b, 0.0F, most, 0.0F) * strength, 1.0F};
}

float dot(const Vec3& a, const Vec3& b)
{
    return a.x * b.x + a.y * b.y + a.z * b.z;
}
} // namespace

NebulaNoise::NebulaNoise(Jobs::JobSystem* jobs)
{
    std::array<std::vector<float>, 4> values;
    for (std::vector<float>& channel : values)
    {
        channel.resize(c_texels);
    }
    const auto fill = [&values](std::uint32_t begin, std::uint32_t end)
    {
        for (std::uint32_t z = begin; z < end; ++z)
        {
            for (std::uint32_t y = 0; y < c_size; ++y)
            {
                for (std::uint32_t x = 0; x < c_size; ++x)
                {
                    constexpr float c_step = 1.0F / static_cast<float>(c_size);
                    const std::array<float, 4> noise =
                        noiseAt({(static_cast<float>(x) + 0.5F) * c_step, (static_cast<float>(y) + 0.5F) * c_step,
                                 (static_cast<float>(z) + 0.5F) * c_step});
                    const std::size_t texel = (std::size_t{z} * c_size + y) * c_size + x;
                    for (std::size_t channel = 0; channel < 4; ++channel)
                    {
                        values[channel][texel] = noise[channel];
                    }
                }
            }
        }
    };
    if (jobs != nullptr)
    {
        Jobs::Job job = jobs->parallelFor(c_size, 1, [&fill](std::uint32_t begin, std::uint32_t end, std::uint32_t)
                                          { fill(begin, end); });
        jobs->wait(job);
    }
    else
    {
        fill(0, c_size);
    }
    std::size_t bytes = 0;
    for (std::uint32_t level = 0; level < c_mipLevels; ++level)
    {
        const std::size_t size = c_size >> level;
        bytes += size * size * size * 4;
    }
    m_texels.resize(bytes);
    for (std::size_t channel = 0; channel < 4; ++channel)
    {
        makeEven(values[channel], std::span{m_texels}.first(c_texels * 4), channel);
    }
    // Each level's texel is the mean of the eight it covers.
    std::size_t source = 0;
    for (std::uint32_t level = 1; level < c_mipLevels; ++level)
    {
        const std::size_t before = c_size >> (level - 1);
        const std::size_t size = c_size >> level;
        const std::size_t target = source + before * before * before * 4;
        for (std::size_t i = 0; i < size * size * size * 4; ++i)
        {
            const std::size_t x = i / 4 % size * 2;
            const std::size_t y = i / 4 / size % size * 2;
            const std::size_t z = i / 4 / size / size * 2;
            std::uint32_t sum = 4; // rounds
            for (std::size_t corner = 0; corner < 8; ++corner)
            {
                const std::size_t texel = ((z + corner / 4) * before + y + corner / 2 % 2) * before + x + corner % 2;
                sum += std::to_integer<std::uint32_t>(m_texels[source + texel * 4 + i % 4]);
            }
            m_texels[target + i] = static_cast<std::byte>(sum / 8);
        }
        source = target;
    }
}

Math::Vec4 NebulaNoise::sample(const Vec3& at) const noexcept
{
    // Texel centres are at halves; the cell between eight of them, and how far into it.
    std::array<std::size_t, 3> first{};
    std::array<std::size_t, 3> second{};
    std::array<float, 3> share{};
    const std::array<float, 3> place{at.x, at.y, at.z};
    for (std::size_t axis = 0; axis < 3; ++axis)
    {
        const float texel = (place[axis] - std::floor(place[axis])) * static_cast<float>(c_size) - 0.5F;
        const float low = std::floor(texel);
        share[axis] = texel - low;
        first[axis] = static_cast<std::size_t>(static_cast<int>(low) + static_cast<int>(c_size)) % c_size;
        second[axis] = (first[axis] + 1) % c_size;
    }
    std::array<float, 4> sum{};
    for (std::size_t corner = 0; corner < 8; ++corner)
    {
        const bool x = (corner & 1U) != 0;
        const bool y = (corner & 2U) != 0;
        const bool z = (corner & 4U) != 0;
        const float weight =
            (x ? share[0] : 1.0F - share[0]) * (y ? share[1] : 1.0F - share[1]) * (z ? share[2] : 1.0F - share[2]);
        const std::size_t texel =
            ((z ? second[2] : first[2]) * c_size + (y ? second[1] : first[1])) * c_size + (x ? second[0] : first[0]);
        for (std::size_t channel = 0; channel < 4; ++channel)
        {
            sum[channel] += weight * static_cast<float>(m_texels[texel * 4 + channel]) / 255.0F;
        }
    }
    return {sum[0], sum[1], sum[2], sum[3]};
}

std::optional<NebulaVolume> placeNebula(const Nebula& settings, const Math::Mat4& world, double time)
{
    if (!settings.enabled)
    {
        return std::nullopt;
    }
    const Nebula defaults{};
    // The entity's axes, made perpendicular one after the other.
    std::array<Vec3, 3> axes{Vec3{world._11, world._12, world._13}, Vec3{world._21, world._22, world._23},
                             Vec3{world._31, world._32, world._33}};
    const std::array<float, 3> size{settings.size.x, settings.size.y, settings.size.z};
    std::array<float, 3> half{};
    for (std::size_t i = 0; i < 3; ++i)
    {
        const float scale = std::sqrt(dot(axes[i], axes[i]));
        half[i] = size[i] * 0.5F * scale;
        for (std::size_t j = 0; j < i; ++j)
        {
            const float along = dot(axes[i], axes[j]);
            axes[i] = {axes[i].x - axes[j].x * along, axes[i].y - axes[j].y * along, axes[i].z - axes[j].z * along};
        }
        const float left = std::sqrt(dot(axes[i], axes[i]));
        if (!(half[i] > 1e-3F) || !std::isfinite(half[i]) || !(left > scale * 1e-3F))
        {
            return std::nullopt; // no size, or flat
        }
        axes[i] = {axes[i].x / left, axes[i].y / left, axes[i].z / left};
    }
    NebulaVolume volume{};
    volume.center = {world._41, world._42, world._43};
    if (!std::isfinite(volume.center.x + volume.center.y + volume.center.z))
    {
        return std::nullopt;
    }
    volume.axisX = axes[0];
    volume.axisY = axes[1];
    volume.axisZ = axes[2];
    volume.half = {half[0], half[1], half[2]};
    volume.box = settings.shape == NebulaShape::Box;
    volume.coverage = within(settings.coverage, 0.0F, 1.0F, defaults.coverage);
    volume.softness = within(settings.softness, 0.0F, 1.0F, defaults.softness);
    volume.detail = within(settings.detail, 0.0F, 1.0F, defaults.detail);
    const float puff = within(settings.puffSize, 0.1F, 1.0e5F, defaults.puffSize);
    volume.noiseScale = 1.0F / (puff * c_billows);
    // The slow variation reads the noise four times larger, so the place in it repeats after four cubes.
    Math::Random random{static_cast<std::uint32_t>(settings.seed), 17};
    const std::array<float, 3> drift{settings.drift.x, settings.drift.y, settings.drift.z};
    std::array<float, 3> offset{};
    for (std::size_t i = 0; i < 3; ++i)
    {
        const double moved = static_cast<double>(within(drift[i], -1.0e4F, 1.0e4F, 0.0F)) * time *
                             static_cast<double>(volume.noiseScale);
        const double place = static_cast<double>(random.nextFloat()) * 4.0 - moved; // billows move with the drift
        offset[i] = static_cast<float>(place - std::floor(place / 4.0) * 4.0);
    }
    volume.noiseOffset = {offset[0], offset[1], offset[2]};
    // "Seen through" ends where a twentieth of the light is left: exp(-3).
    volume.extinction = 3.0F / within(settings.visibility, 0.1F, 1.0e6F, defaults.visibility);
    volume.color = light(settings.color, 1.0F);
    volume.colorDeep = light(settings.colorDeep, 1.0F);
    volume.glow = light(settings.glow, 1000.0F, within(settings.glowStrength, 0.0F, 1000.0F, 0.0F));
    volume.sunlight = within(settings.sunlight, 0.0F, 100.0F, 1.0F);
    volume.anisotropy = within(settings.anisotropy, -0.9F, 0.9F, defaults.anisotropy);
    return volume;
}

float nebulaDensity(const NebulaNoise& noise, const NebulaVolume& nebula, const Vec3& point)
{
    // Step for step as nebulaDensity() in Nebula.hlsl: change both.
    const Vec3 away{point.x - nebula.center.x, point.y - nebula.center.y, point.z - nebula.center.z};
    const Vec3 local{dot(away, nebula.axisX), dot(away, nebula.axisY), dot(away, nebula.axisZ)};
    const Vec3 q{local.x / nebula.half.x, local.y / nebula.half.y, local.z / nebula.half.z};
    const float edge =
        1.0F - (nebula.box ? std::max({std::abs(q.x), std::abs(q.y), std::abs(q.z)}) : std::sqrt(dot(q, q)));
    if (!(edge > 0.0F))
    {
        return 0.0F;
    }
    const float in = std::min(edge / std::max(nebula.softness, 1e-3F), 1.0F);
    const float body = in * in * (3.0F - 2.0F * in);
    const Vec3 at{local.x * nebula.noiseScale + nebula.noiseOffset.x,
                  local.y * nebula.noiseScale + nebula.noiseOffset.y,
                  local.z * nebula.noiseScale + nebula.noiseOffset.z};
    const Math::Vec4 wide = noise.sample({at.x * c_wideScale, at.y * c_wideScale, at.z * c_wideScale});
    const float push = 0.3F * nebula.detail;
    const Vec3 pushed{at.x + (wide.x - 0.5F) * push, at.y + (wide.y - 0.5F) * push, at.z + (wide.z - 0.5F) * push};
    const float billows = noise.sample(pushed).x * 0.7F + wide.w * 0.3F;
    const float empty = 1.0F - nebula.coverage * body;
    const float thick = Math::saturate((billows - empty) / std::max(nebula.coverage * body, 0.05F));
    if (!(thick > 0.0F))
    {
        return 0.0F;
    }
    const Math::Vec4 fine =
        noise.sample({pushed.x * c_detailScale, pushed.y * c_detailScale, pushed.z * c_detailScale});
    const float torn = (fine.y * 0.65F + fine.z * 0.35F) * nebula.detail * (1.0F - 0.7F * thick);
    return Math::saturate(thick - torn);
}

float nebulaVisibility(const NebulaNoise& noise, std::span<const NebulaVolume> nebulas, const Vec3& from,
                       const Vec3& to)
{
    const Vec3 way{to.x - from.x, to.y - from.y, to.z - from.z};
    const float length = std::sqrt(dot(way, way));
    if (!(length > 0.0F) || !std::isfinite(length))
    {
        return 1.0F;
    }
    float lost = 0.0F;
    for (const NebulaVolume& nebula : nebulas)
    {
        // Only the part of the way inside the ball around it.
        const float radius = std::sqrt(dot(nebula.half, nebula.half));
        const Vec3 away{from.x - nebula.center.x, from.y - nebula.center.y, from.z - nebula.center.z};
        const float b = dot(away, way) / length;
        const float inside = b * b - (dot(away, away) - radius * radius);
        if (!(inside > 0.0F))
        {
            continue;
        }
        const float begin = std::max(-b - std::sqrt(inside), 0.0F);
        const float end = std::min(-b + std::sqrt(inside), length);
        if (!(end > begin))
        {
            continue;
        }
        // Four looks per billow, a quarter of the noise cube each.
        const float wanted = (end - begin) * nebula.noiseScale * c_billows * 4.0F;
        const int steps = static_cast<int>(std::clamp(std::ceil(wanted), 4.0F, 64.0F));
        const float step = (end - begin) / static_cast<float>(steps);
        for (int i = 0; i < steps; ++i)
        {
            const float at = (begin + (static_cast<float>(i) + 0.5F) * step) / length;
            lost += nebulaDensity(noise, nebula, {from.x + way.x * at, from.y + way.y * at, from.z + way.z * at}) *
                    nebula.extinction * step;
        }
    }
    return std::exp(-lost);
}
} // namespace Meow2::Effects
