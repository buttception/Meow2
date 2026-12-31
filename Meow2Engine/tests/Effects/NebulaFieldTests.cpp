/// @file
/// @brief NebulaNoise and nebulaDensity(): what nebulas are made of.

#include <Meow2/Effects/NebulaField.h>

#include <DirectXMath.h>
#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <memory>
#include <optional>

namespace Meow2::Effects
{
namespace
{
class NebulaField : public ::testing::Test
{
protected:
    static void SetUpTestSuite()
    {
        s_noise = std::make_unique<NebulaNoise>(nullptr);
    }

    static void TearDownTestSuite()
    {
        s_noise.reset();
    }

    /// @brief The volume of a nebula that has one.
    static NebulaVolume place(const Nebula& settings, const DirectX::XMMATRIX& world, double time = 0.0)
    {
        const std::optional<NebulaVolume> volume = placeNebula(settings, matrix(world), time);
        EXPECT_TRUE(volume);
        return volume.value_or(NebulaVolume{});
    }

    static Math::Mat4 matrix(const DirectX::XMMATRIX& value)
    {
        Math::Mat4 out{};
        DirectX::XMStoreFloat4x4(&out, value);
        return out;
    }

    /// The mean density at points spread over a box around the middle.
    static float mean(const NebulaVolume& volume, float reach)
    {
        float sum = 0.0F;
        int count = 0;
        for (int x = -8; x <= 8; ++x)
        {
            for (int y = -8; y <= 8; ++y)
            {
                for (int z = -8; z <= 8; ++z)
                {
                    const auto along = [reach](int i)
                    {
                        return static_cast<float>(i) / 8.0F * reach;
                    };
                    sum += nebulaDensity(
                        *s_noise, volume,
                        {volume.center.x + along(x), volume.center.y + along(y), volume.center.z + along(z)});
                    ++count;
                }
            }
        }
        return sum / static_cast<float>(count);
    }

    // GLOBAL: made once for the suite: it takes a good part of a second in Debug. Only read.
    static inline std::unique_ptr<const NebulaNoise> s_noise;
};
} // namespace

TEST_F(NebulaField, NoiseIsTheSameEveryTime)
{
    const NebulaNoise again(nullptr);
    EXPECT_TRUE(std::ranges::equal(again.texels(), s_noise->texels()));
}

TEST_F(NebulaField, NoiseTilesAndFillsItsRange)
{
    float low = 1.0F;
    float high = 0.0F;
    for (int i = 0; i < 4096; ++i)
    {
        const Math::Vec3 at{static_cast<float>(i % 16) / 16.0F, static_cast<float>(i / 16 % 16) / 16.0F,
                            static_cast<float>(i / 256) / 16.0F};
        const Math::Vec4 here = s_noise->sample(at);
        const Math::Vec4 next = s_noise->sample({at.x + 1.0F, at.y - 2.0F, at.z + 3.0F});
        ASSERT_NEAR(here.x, next.x, 1e-3F);
        ASSERT_NEAR(here.w, next.w, 1e-3F);
        low = std::min(low, here.x);
        high = std::max(high, here.x);
    }
    EXPECT_LT(low, 0.2F);
    EXPECT_GT(high, 0.8F);
    // No seam: across the edge it changes no more than elsewhere.
    float seam = 0.0F;
    float inside = 0.0F;
    for (int i = 0; i < 64; ++i)
    {
        const float y = static_cast<float>(i) / 64.0F;
        seam = std::max(seam, std::abs(s_noise->sample({0.999F, y, 0.3F}).x - s_noise->sample({0.001F, y, 0.3F}).x));
        inside = std::max(inside, std::abs(s_noise->sample({0.502F, y, 0.3F}).x - s_noise->sample({0.5F, y, 0.3F}).x));
    }
    EXPECT_LT(seam, inside * 3.0F + 0.05F);
}

TEST_F(NebulaField, IsNothingOutsideAndThickerInside)
{
    for (const NebulaShape shape : {NebulaShape::Ellipsoid, NebulaShape::Box})
    {
        Nebula settings;
        settings.shape = shape;
        settings.size = {200.0F, 200.0F, 200.0F};
        settings.coverage = 0.8F;
        const NebulaVolume volume = place(settings, DirectX::XMMatrixTranslation(1000.0F, 50.0F, -20.0F));
        EXPECT_FLOAT_EQ(nebulaDensity(*s_noise, volume, {1101.0F, 50.0F, -20.0F}), 0.0F);
        EXPECT_FLOAT_EQ(nebulaDensity(*s_noise, volume, {0.0F, 0.0F, 0.0F}), 0.0F);
        EXPECT_GT(mean(volume, 30.0F), mean(volume, 100.0F));
        EXPECT_GT(mean(volume, 30.0F), 0.1F);
    }
}

TEST_F(NebulaField, FollowsTurnsAndSizes)
{
    Nebula settings;
    settings.size = {400.0F, 40.0F, 40.0F};
    settings.coverage = 1.0F;
    settings.softness = 0.1F;
    const auto along = [&](const NebulaVolume& volume, const Math::Vec3& way)
    {
        float most = 0.0F;
        for (float at = 60.0F; at < 180.0F; at += 2.0F)
        {
            most = std::max(most, nebulaDensity(*s_noise, volume, {way.x * at, way.y * at, way.z * at}));
        }
        return most;
    };
    const NebulaVolume straight = place(settings, DirectX::XMMatrixIdentity());
    EXPECT_GT(along(straight, {1.0F, 0.0F, 0.0F}), 0.0F);
    EXPECT_FLOAT_EQ(along(straight, {0.0F, 1.0F, 0.0F}), 0.0F);
    const NebulaVolume turned = place(settings, DirectX::XMMatrixRotationZ(DirectX::XM_PIDIV2));
    EXPECT_FLOAT_EQ(along(turned, {1.0F, 0.0F, 0.0F}), 0.0F);
    EXPECT_GT(along(turned, {0.0F, 1.0F, 0.0F}), 0.0F);
    const NebulaVolume scaled = place(settings, DirectX::XMMatrixScaling(0.1F, 10.0F, 1.0F));
    EXPECT_FLOAT_EQ(along(scaled, {1.0F, 0.0F, 0.0F}), 0.0F);
    EXPECT_GT(along(scaled, {0.0F, 1.0F, 0.0F}), 0.0F);
}

TEST_F(NebulaField, HidesMoreTheFartherOneLooks)
{
    Nebula settings;
    settings.size = {400.0F, 400.0F, 400.0F};
    settings.visibility = 40.0F;
    settings.coverage = 0.9F;
    const std::array volumes{place(settings, DirectX::XMMatrixIdentity())};
    const Math::Vec3 from{-250.0F, 0.0F, 0.0F};
    float before = 1.0F;
    for (const float x : {-210.0F, -100.0F, 0.0F, 100.0F, 250.0F})
    {
        const float seen = nebulaVisibility(*s_noise, volumes, from, {x, 0.0F, 0.0F});
        EXPECT_LE(seen, before + 0.02F) << x;
        before = seen;
    }
    EXPECT_FLOAT_EQ(nebulaVisibility(*s_noise, volumes, from, {-205.0F, 0.0F, 0.0F}), 1.0F);
    EXPECT_LT(before, 0.3F);
    EXPECT_FLOAT_EQ(nebulaVisibility(*s_noise, volumes, {-250.0F, 300.0F, 0.0F}, {250.0F, 300.0F, 0.0F}), 1.0F);
}

TEST_F(NebulaField, TakesBadNumbers)
{
    constexpr float c_nan = std::numeric_limits<float>::quiet_NaN();
    constexpr float c_infinite = std::numeric_limits<float>::infinity();
    for (const float bad : {c_nan, c_infinite, -c_infinite, 0.0F, -5.0F, 1e30F})
    {
        Nebula settings;
        settings.visibility = bad;
        settings.coverage = bad;
        settings.softness = bad;
        settings.puffSize = bad;
        settings.detail = bad;
        settings.drift = {bad, bad, bad};
        settings.anisotropy = bad;
        settings.size = {bad, 100.0F, bad};
        if (const auto sized = placeNebula(settings, matrix(DirectX::XMMatrixIdentity()), 100.0))
        {
            const float inside = nebulaDensity(*s_noise, *sized, {0.0F, 1.0F, 0.0F});
            EXPECT_TRUE(inside >= 0.0F && inside <= 1.0F) << bad;
        }
        settings.size = {100.0F, 100.0F, 100.0F};
        EXPECT_FALSE(placeNebula(settings, matrix(DirectX::XMMatrixScaling(0.0F, 1.0F, 1.0F)), 100.0)) << "flat";
        const std::array volumes{place(settings, DirectX::XMMatrixIdentity(), 100.0)};
        const float density = nebulaDensity(*s_noise, volumes[0], {0.0F, 1.0F, 0.0F});
        EXPECT_TRUE(density >= 0.0F && density <= 1.0F) << bad;
        const float seen = nebulaVisibility(*s_noise, volumes, {-1.0F, 0.0F, 0.0F}, {1.0F, 0.0F, 0.0F});
        EXPECT_TRUE(seen >= 0.0F && seen <= 1.0F) << bad;
        EXPECT_TRUE(std::isfinite(volumes[0].extinction)) << bad;
        EXPECT_TRUE(std::isfinite(volumes[0].noiseOffset.x)) << bad;
    }
}
} // namespace Meow2::Effects
