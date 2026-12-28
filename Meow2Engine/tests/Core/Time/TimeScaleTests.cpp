/// @file
/// @brief Tests for TimeScale: slow motion that holds, fades back and never speeds the game up.

#include <Meow2/Core/Time/TimeScale.h>

#include <gtest/gtest.h>

using Meow2::Time::TimeScale;

TEST(TimeScale, IsNormalUntilTold)
{
    TimeScale time;
    time.advance(1.0F);
    EXPECT_FLOAT_EQ(time.scale(), 1.0F);
    EXPECT_FALSE(time.frozen());
    EXPECT_FLOAT_EQ(time.scaled(0.02F), 0.02F);
}

TEST(TimeScale, SlowHoldsThenFadesBack)
{
    TimeScale time;
    time.slow(0.2F, 0.5F, 0.4F);
    EXPECT_FLOAT_EQ(time.scale(), 0.2F) << "at once";
    time.advance(0.45F);
    EXPECT_FLOAT_EQ(time.scale(), 0.2F);
    EXPECT_FLOAT_EQ(time.scaled(0.1F), 0.02F);
    EXPECT_FLOAT_EQ(time.realSeconds(), 0.1F);
    time.advance(0.25F); // 0.05 s left to hold, then half the fade
    EXPECT_NEAR(time.scale(), 0.6F, 1e-3F);
    float last = time.scale();
    for (int i = 0; i < 10; ++i)
    {
        time.advance(0.02F);
        EXPECT_GE(time.scale(), last) << "the way back never slows down again";
        last = time.scale();
    }
    time.advance(0.01F);
    EXPECT_FLOAT_EQ(time.scale(), 1.0F);
}

TEST(TimeScale, WithoutFadeJumpsBack)
{
    TimeScale time;
    time.slow(0.0F, 0.1F, 0.0F);
    EXPECT_TRUE(time.frozen());
    EXPECT_FLOAT_EQ(time.scaled(0.02F), 0.0F);
    time.advance(0.05F);
    EXPECT_TRUE(time.frozen());
    time.advance(0.06F);
    EXPECT_FLOAT_EQ(time.scale(), 1.0F);
}

TEST(TimeScale, TheSlowestWins)
{
    TimeScale time;
    time.slow(0.3F, 2.0F, 0.0F);
    time.slow(0.0F, 0.1F, 0.0F); // a freeze inside the slow motion
    EXPECT_TRUE(time.frozen());
    time.advance(0.2F);
    EXPECT_FLOAT_EQ(time.scale(), 0.3F) << "the freeze didn't end the slow motion";
    time.setScale(0.1F, 0.0F);
    EXPECT_FLOAT_EQ(time.scale(), 0.1F);
    time.advance(5.0F);
    EXPECT_FLOAT_EQ(time.scale(), 0.1F) << "setScale stays";
}

TEST(TimeScale, SetScaleFadesFromWhereItIs)
{
    TimeScale time;
    time.setScale(0.0F, 1.0F);
    time.advance(0.5F);
    EXPECT_NEAR(time.scale(), 0.5F, 1e-3F);
    time.setScale(1.0F, 1.0F);
    EXPECT_NEAR(time.scale(), 0.5F, 1e-3F) << "turning round doesn't jump";
    time.advance(1.0F);
    EXPECT_FLOAT_EQ(time.scale(), 1.0F);
}

TEST(TimeScale, StaysBetweenStillAndNormal)
{
    TimeScale time;
    time.setScale(4.0F, 0.0F);
    EXPECT_FLOAT_EQ(time.scale(), 1.0F);
    time.slow(-1.0F, -1.0F, -1.0F); // no time at all: over at the next frame
    time.advance(0.001F);
    EXPECT_FLOAT_EQ(time.scale(), 1.0F);
    time.advance(-1.0F);
    EXPECT_FLOAT_EQ(time.scale(), 1.0F);
}
