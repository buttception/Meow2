/// @file
/// @brief Tests for ComputePass on a real GPU: a project's compute shaders run in order, keep what they wrote, and what
///        scripts read comes back.

#include "Graphics/Renderer/ComputeTestProgram.h"
#include "Graphics/Rhi/RhiTestBackend.h"

#include <Meow2/Core/Id/UuidGenerator.h>
#include <Meow2/Core/Log/LogSystem.h>
#include <Meow2/Graphics/Renderer/ComputePass.h>

#include <gtest/gtest.h>

#include <bit>
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace Meow2::Renderer
{
namespace
{
// `log` holds what each step found, so a step that ran before the one in front of it had finished would show.
constexpr std::string_view c_program = R"(
[[buffer]]
name = "numbers"
write = "uint"
count = 1000
[[buffer]]
name = "sums"
count = 4
keep = false
read = "uint"
[[buffer]]
name = "kept"
count = 4
write = "float"
read = "float"
[[value]]
name = "scale"
default = 2
[[value]]
name = "shift"
type = "int"
[[step]]
entry = "csFirst"
over = "numbers"
once = true
[[step]]
entry = "csDouble"
over = "numbers"
[[step]]
entry = "csSum"
over = "numbers"
[[step]]
entry = "csKeep"
groups = 1
)";

constexpr std::string_view c_shader = R"(
[numthreads(64, 1, 1)]
void csFirst(uint3 id : SV_DispatchThreadID)
{
    numbers.write(id.x, 1u);
}

[numthreads(64, 1, 1)]
void csDouble(uint3 id : SV_DispatchThreadID)
{
    if (id.x < numbers.count()) numbers.write(id.x, numbers.read<uint>(id.x) * 2);
}

[numthreads(32, 1, 1)]
void csSum(uint3 id : SV_DispatchThreadID)
{
    if (id.x < numbers.count()) sums.add(0, numbers.read<uint>(id.x));
}

[numthreads(1, 1, 1)]
void csKeep()
{
    sums.write(1, sums.read<uint>(0) + uint(inputs().shift));
    sums.write(2, inputs().frame);
    kept.write(0, kept.read<float>(0) + inputs().scale);
    kept.write(1, inputs().time);
    kept.write(2, inputs().deltaTime);
    kept.write(3, inputs().origin.y);
}
)";

class ComputePassTest : public ::testing::Test
{
protected:
    void SetUp() override
    {
        Result<std::unique_ptr<RenderDevice>> device = RenderDevice::create({.backend = Rhi::c_testBackend,
                                                                             .appName = "Meow2 tests",
                                                                             .validation = true,
                                                                             .presentation = false,
                                                                             .recordingThreads = 2},
                                                                            m_log);
        ASSERT_TRUE(device) << device.error().message;
        m_render = std::move(*device);
        m_pass = std::make_unique<ComputePass>(*m_render, m_log);
        m_run.key = 7;
        m_run.source = m_project.compile("Sum", c_program, c_shader);
        ASSERT_NE(m_run.source.program, nullptr);
        m_run.origin = {1.0F, 5.0F, 2.0F};
        m_run.values = Effects::packComputeValues(*m_run.source.program, {}, {});
    }

    void TearDown() override
    {
        m_pass.reset();
        m_render->device().waitIdle();
        EXPECT_EQ(m_render->device().validationErrorCount(), 0U);
    }

    /// @brief Runs a frame this much later and, since it waits for the GPU, has its results at once.
    void frame(double seconds, bool present = true)
    {
        m_run.time += seconds;
        Rhi::IRhiDevice& device = m_render->device();
        ASSERT_TRUE(device.beginFrame());
        RenderGraph graph;
        const std::uint32_t slot = device.frameSlot();
        m_pass->beginFrame(slot);
        m_pass->simulate(graph, slot, present ? std::span{&m_run, 1} : std::span<const Effects::ComputeRun>{});
        graph.compile();
        m_passes = graph.passes().size();
        Result<std::vector<Rhi::IRhiCommandList*>> lists = graph.execute(device, m_jobs);
        ASSERT_TRUE(lists) << lists.error().message;
        m_pass->endFrame(graph);
        ASSERT_TRUE(device.endFrame(*lists));
        device.waitIdle();
        m_pass->beginFrame(slot);
        for (Effects::ComputeResult& result : m_pass->takeResults())
        {
            if (result.buffer.empty())
            {
                m_written = result.written;
                continue;
            }
            EXPECT_DOUBLE_EQ(result.time, m_run.time);
            m_read[result.buffer] = std::move(result.words);
        }
    }

    [[nodiscard]] float kept(std::size_t index)
    {
        return std::bit_cast<float>(m_read.at("kept").at(index));
    }

    Log::LogSystem m_logSystem{{.appName = "Test", .directory = {}, .console = true}};
    Log::Logger m_log{m_logSystem.createLogger("RHI")};
    Jobs::JobSystem m_jobs{{.threadCount = 2}, m_log};
    FileSystem::FileSystem m_files{m_log};
    UuidGenerator m_ids;
    Assets::AssetManager m_assets{m_files, m_ids, m_log};
    ComputeTestProject m_project{m_files, m_assets, m_jobs, m_log};
    std::unique_ptr<RenderDevice> m_render;
    std::unique_ptr<ComputePass> m_pass;
    Effects::ComputeRun m_run;
    std::map<std::string, std::vector<std::uint32_t>> m_read; ///< What each buffer held last.
    std::uint64_t m_written = 0;                              ///< ComputeResult::written.
    std::size_t m_passes = 0;
};
} // namespace

// T8: each step sees what the one before wrote, in the same frame; values, time and place arrive.
TEST_F(ComputePassTest, StepsRunInOrder)
{
    m_run.values = Effects::packComputeValues(*m_run.source.program, {.values = {"scale=0.5"}}, {{"shift", {-3.0}}});
    frame(0.1);
    ASSERT_TRUE(m_read.contains("sums") && m_read.contains("kept"));
    EXPECT_FALSE(m_read.contains("numbers")) << "only buffers with `read` come back";
    EXPECT_EQ(m_read["sums"][0], 2000U) << "1000 ones, doubled, then summed";
    EXPECT_EQ(m_read["sums"][1], 1997U);
    EXPECT_FLOAT_EQ(kept(0), 0.5F);
    EXPECT_FLOAT_EQ(kept(1), 0.1F);
    EXPECT_FLOAT_EQ(kept(2), 0.1F);
    EXPECT_FLOAT_EQ(kept(3), 5.0F);
    frame(3.0);
    EXPECT_EQ(m_read["sums"][0], 4000U) << "the first step ran only once";
    EXPECT_FLOAT_EQ(kept(1), 3.1F);
    EXPECT_FLOAT_EQ(kept(2), 0.25F) << "a long gap doesn't make it leap";
}

// T9: kept buffers persist, the others are zero each frame, a pause changes nothing, and a restart starts over.
TEST_F(ComputePassTest, BuffersKeepTheirContents)
{
    for (std::uint32_t i = 0; i < 4; ++i)
    {
        frame(0.01);
        EXPECT_EQ(m_read["sums"][0], 1000U << (i + 1)) << "without the sum of the frame before";
        EXPECT_EQ(m_read["sums"][2], i);
        EXPECT_FLOAT_EQ(kept(0), 2.0F * static_cast<float>(i + 1));
    }
    m_read.clear();
    frame(0.0);
    EXPECT_TRUE(m_read.empty()) << "paused";
    EXPECT_EQ(m_passes, 0U);

    ++m_run.starts;
    m_run.time = 0.0;
    frame(0.01);
    EXPECT_EQ(m_read["sums"][0], 2000U);
    EXPECT_EQ(m_read["sums"][2], 0U);
    EXPECT_FLOAT_EQ(kept(0), 2.0F);

    // Edited while it runs: the same buffers, so it goes on; with others it starts over.
    std::string edited{c_shader};
    edited.replace(edited.find("* 2"), 3, "* 3");
    m_run.source = m_project.compile("Edited", c_program, edited);
    frame(0.01);
    EXPECT_EQ(m_read["sums"][0], 6000U);
    std::string larger{c_program};
    larger.replace(larger.find("count = 1000"), 12, "count = 2000");
    m_run.source = m_project.compile("Larger", larger, c_shader);
    frame(0.01);
    EXPECT_EQ(m_read["sums"][0], 4000U);

    EXPECT_EQ(m_pass->programCount(), 1U);
    frame(0.01, false);
    EXPECT_EQ(m_pass->programCount(), 0U) << "released with its entity";
}
// #370 T11: numbers from scripts are in the buffers before the steps, after those that fill them; once each, in the
// order written, and while it stands still too.
TEST_F(ComputePassTest, ScriptsWriteElements)
{
    constexpr std::uint32_t c_half = 0x3F000000U;
    m_run.writes = {{.number = 1, .buffer = 0, .word = 10, .words = {101, 102}},
                    {.number = 2, .buffer = 0, .word = 11, .words = {3}},
                    {.number = 3, .buffer = 2, .word = 0, .words = {c_half}},
                    {.number = 4, .buffer = 0, .word = 999, .words = {7, 7}}};
    frame(0.1);
    EXPECT_EQ(m_read["sums"][0], 2U * (998 + 101 + 3)) << "1000 ones, two of them replaced; the last doesn't fit";
    EXPECT_FLOAT_EQ(kept(0), 2.5F);
    EXPECT_EQ(m_written, 4U);

    frame(0.1); // still in the run: it hasn't heard yet that they're in
    EXPECT_EQ(m_read["sums"][0], 4U * (998 + 101 + 3)) << "used once";
    EXPECT_FLOAT_EQ(kept(0), 4.5F);

    m_run.writes = {{.number = 5, .buffer = 2, .word = 0, .words = {c_half}}};
    m_read.clear();
    frame(0.0);
    EXPECT_TRUE(m_read.empty()) << "paused";
    EXPECT_EQ(m_written, 5U);
    EXPECT_EQ(m_passes, 1U);
    m_run.writes.clear();
    frame(0.1);
    EXPECT_FLOAT_EQ(kept(0), 2.5F);
}
} // namespace Meow2::Renderer
