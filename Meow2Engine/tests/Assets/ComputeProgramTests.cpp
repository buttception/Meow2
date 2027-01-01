/// @file
/// @brief Tests for ComputeProgram: reading `.m2compute` files, refusing what can't run, and values as text.

#include <Meow2/Assets/Shader/ComputeProgram.h>

#include <gtest/gtest.h>

#include <array>
#include <cstdint>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

namespace Meow2::Assets
{
namespace
{
constexpr std::string_view c_boids = R"(version = 1
shader = "Boids.hlsl"
[[buffer]]
name = "boids"
stride = 48
count = 1000
write = "float"
[[buffer]]
name = "cells"
count = 512
keep = false
[[buffer]]
name = "caught"
read = "uint"
[[value]]
name = "speed"
default = 8
[[value]]
name = "targets"
type = "float4"
count = 2
default = [1, 2, 3, 4, 5, 6, 7, 8]
[[value]]
name = "mode"
type = "int"
[[step]]
entry = "csSpawn"
over = "boids"
once = true
[[step]]
entry = "csMove"
over = "boids"
[[step]]
entry = "csSum"
groups = [2, 3]
[draw]
buffer = "boids"
)";

TEST(ComputeProgramTest, ReadsAFile)
{
    const Result<ComputeProgram> program = parseComputeProgram(c_boids, "Boids.m2compute");
    ASSERT_TRUE(program) << program.error().message;
    EXPECT_EQ(program->shader, "Boids.hlsl");
    ASSERT_EQ(program->buffers.size(), 3U);
    EXPECT_EQ(program->buffers[0], (ComputeBuffer{.name = "boids",
                                                  .stride = 48,
                                                  .count = 1000,
                                                  .keep = true,
                                                  .read = ComputeRead::None,
                                                  .write = ComputeRead::Float}));
    EXPECT_EQ(program->buffers[1], (ComputeBuffer{.name = "cells",
                                                  .stride = 4,
                                                  .count = 512,
                                                  .keep = false,
                                                  .read = ComputeRead::None,
                                                  .write = ComputeRead::None}));
    EXPECT_EQ(program->buffers[2].read, ComputeRead::UInt);
    ASSERT_EQ(program->values.size(), 3U);
    EXPECT_EQ(program->values[0].defaults, std::vector<double>{8.0});
    EXPECT_EQ(program->values[1].type, ComputeValueType::Float4);
    EXPECT_EQ(program->values[1].defaults.size(), 8U);
    EXPECT_EQ(program->values[2].defaults, std::vector<double>{0.0}); // zero when nothing is said
    ASSERT_EQ(program->steps.size(), 3U);
    EXPECT_TRUE(program->steps[0].once);
    EXPECT_EQ(program->steps[1].over, 0U);
    EXPECT_EQ(program->steps[2].groups, (std::array<std::uint32_t, 3>{2, 3, 1}));
    EXPECT_EQ(program->draw, 0U);
    EXPECT_EQ(computeShaderPath(*program, "game/Assets/Swarm/Boids.m2compute"), "game/Assets/Swarm/Boids.hlsl");
}

TEST(ComputeProgramTest, RefusesWhatCantRun)
{
    const std::string head = "shader = \"A.hlsl\"\n";
    const std::string step = "[[step]]\nentry = \"csMain\"\ngroups = 1\n";
    const std::string buffer = "[[buffer]]\nname = \"b\"\n";
    const std::vector<std::pair<std::string, std::string>> cases{
        {step, "needs shader"},
        {head, "no [[step]]"},
        {"version = 9\n" + head + step, "version 9"},
        {"shader = \"A.txt\"\n" + step, ".hlsl"},
        {"shader = 'A\"\\n.hlsl'\n" + step, "relative"},
        {"shader = \"/A.hlsl\"\n" + step, "relative"},
        {head + "speed = 3\n" + step, "no setting \"speed\""},
        {head + "[[buffer]]\nname = \"b\"\nstrid = 8\n" + step, "no setting \"strid\""},
        {head + "[[buffer]]\n" + step, "needs name"},
        {head + "[[buffer]]\nname = \"2b\"\n" + step, "can't be a name"},
        {head + "[[buffer]]\nname = \"float3\"\n" + step, "taken"},
        {head + "[[buffer]]\nname = \"meow2Buffer\"\n" + step, "taken"},
        {head + buffer + buffer + step, "two things"},
        {head + buffer + "stride = 6\n" + step, "multiple of 4"},
        {head + buffer + "count = 0\n" + step, "from 1"},
        {head + buffer + "stride = 1024\ncount = 1000000\n" + step, "MB"},
        {head + buffer + "count = 4096\nread = \"float\"\n" + step, "1024 numbers"},
        {head + buffer + "read = \"text\"\n" + step, "read must be"},
        {head + buffer + "write = \"half\"\n" + step, "write must be"},
        {head + "[[value]]\nname = \"v\"\ntype = \"bool\"\n" + step, "type must be"},
        {head + "[[value]]\nname = \"v\"\ntype = \"float3\"\ndefault = [1, 2]\n" + step, "needs 3 numbers, not 2"},
        {head + "[[value]]\nname = \"v\"\ntype = \"int\"\ndefault = 1.5\n" + step, "whole number"},
        {head + "[[value]]\nname = \"v\"\ndefault = \"fast\"\n" + step, "must be a number"},
        {head + "[[value]]\nname = \"v\"\ntype = \"float4\"\ncount = 1000\n" + step, "4000 numbers"},
        {head + "[[step]]\nentry = \"csMain\"\n", "either over"},
        {head + "[[step]]\nentry = \"csMain\"\nover = \"nothing\"\n", "no buffer called \"nothing\""},
        {head + "[[step]]\nentry = \"cs main\"\ngroups = 1\n", "name of a function"},
        {head + "[[step]]\nentry = \"csMain\"\ngroups = [1, 2, 3, 4]\n", "one to three"},
        {head + "[step]\nentry = \"csMain\"\ngroups = 1\n", "[[step]]"},
        {head + buffer + step + "[draw]\nbuffer = \"b\"\n", "at least 32"},
        {head + step + "[draw]\nbuffer = \"b\"\n", "no buffer"},
        {head + "[[step", "error"},
    };
    for (const auto& [text, expected] : cases)
    {
        const Result<ComputeProgram> program = parseComputeProgram(text, "A.m2compute");
        ASSERT_FALSE(program) << text;
        EXPECT_NE(program.error().message.find(expected), std::string::npos)
            << text << "\n-> " << program.error().message;
        EXPECT_TRUE(program.error().message.starts_with("A.m2compute:")) << program.error().message;
    }
    // The line is the entry's own.
    const Result<ComputeProgram> lined = parseComputeProgram(head + buffer + "stride = 6\n" + step, "A.m2compute");
    EXPECT_TRUE(lined.error().message.starts_with("A.m2compute:4: error:")) << lined.error().message;
}

TEST(ComputeProgramTest, ValuesAreReadAndPacked)
{
    const ComputeValue speed{.name = "speed", .type = ComputeValueType::Float, .count = 1, .defaults = {0.0}};
    const ComputeValue place{.name = "place", .type = ComputeValueType::Float3, .count = 1, .defaults = {0, 0, 0}};
    const ComputeValue mode{.name = "mode", .type = ComputeValueType::Int, .count = 1, .defaults = {0.0}};
    EXPECT_EQ(parseComputeNumbers(speed, " 2.5 ").value(), std::vector<double>{2.5});
    EXPECT_EQ(parseComputeNumbers(place, "1, -2,3e1").value(), (std::vector<double>{1.0, -2.0, 30.0}));
    for (const auto& [value, text] : std::vector<std::pair<ComputeValue, std::string>>{{speed, ""},
                                                                                       {speed, "fast"},
                                                                                       {speed, "1, 2"},
                                                                                       {speed, "1e300"},
                                                                                       {speed, "nan"},
                                                                                       {speed, "1 2"},
                                                                                       {place, "1, 2"},
                                                                                       {place, "1, 2,"},
                                                                                       {mode, "1.5"},
                                                                                       {mode, "1e12"}})
    {
        const Result<std::vector<double>> read = parseComputeNumbers(value, text);
        ASSERT_FALSE(read) << text;
        EXPECT_EQ(read.error().code, ErrorCode::InvalidArgument);
        EXPECT_TRUE(read.error().message.starts_with(value.name)) << read.error().message;
    }
    EXPECT_EQ(computeNumbersText(std::vector<double>{1.0, 0.1, -2.5, 4096.0}), "1, 0.1, -2.5, 4096");

    // Where each lies in the shader's Inputs: packed one after the other, behind the 32 bytes every program has.
    const Result<ComputeProgram> program = parseComputeProgram(c_boids, "Boids.m2compute");
    ASSERT_TRUE(program);
    EXPECT_EQ(computeValueOffset(*program, 0), 32U);
    EXPECT_EQ(computeValueOffset(*program, 1), 36U);
    EXPECT_EQ(computeValueOffset(*program, 2), 68U);
    EXPECT_EQ(computeInputsSize(*program), 72U);
}

TEST(ComputeProgramTest, ThreadGroupsCoverTheBuffer)
{
    const Result<ComputeProgram> program = parseComputeProgram(c_boids, "Boids.m2compute");
    ASSERT_TRUE(program);
    using Size = std::array<std::uint32_t, 3>;
    EXPECT_EQ(computeGroups(*program, program->steps[1], {64, 1, 1}).value(), (Size{16, 1, 1})); // 1000 / 64, up
    EXPECT_EQ(computeGroups(*program, program->steps[2], {8, 8, 1}).value(), (Size{2, 3, 1}));
    EXPECT_FALSE(computeGroups(*program, program->steps[1], {8, 8, 1}));
    ComputeProgram large = *program;
    large.buffers[0].count = 1'000'000;
    const Result<Size> tooSmall = computeGroups(large, large.steps[1], {1, 1, 1});
    ASSERT_FALSE(tooSmall);
    EXPECT_NE(tooSmall.error().message.find("use 16 or more"), std::string::npos) << tooSmall.error().message;

    // Bytes that aren't a module never read past their end.
    EXPECT_FALSE(computeGroupSize({}));
    std::array<std::uint32_t, 7> words{0x07230203, 0, 0, 0, 0, (200U << 16) | 16U, 0};
    std::array<std::byte, sizeof(words)> bytes{};
    std::memcpy(bytes.data(), words.data(), sizeof(words));
    EXPECT_FALSE(computeGroupSize(bytes));
}
} // namespace
} // namespace Meow2::Assets
