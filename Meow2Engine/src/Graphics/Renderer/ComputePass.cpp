/// @file
/// @brief ComputePass (ComputePass.h).

#include <Meow2/Assets/Shader/ShaderAsset.h>
#include <Meow2/Graphics/Renderer/ComputePass.h>
#include <Meow2/Graphics/Shader/BindlessLayout.h>

#include <algorithm>
#include <cstring>
#include <format>
#include <map>
#include <optional>
#include <utility>

namespace Meow2::Renderer
{
namespace
{
constexpr double c_longestStep = 0.25; ///< Seconds: after frames left out, a simulation shouldn't leap.

/// @brief The prelude's constants up to the program's values (ComputeProgram.cpp, computePrelude()). Plain data.
struct ConstantsGpu
{
    std::array<std::uint32_t, Assets::c_maxComputeBuffers> buffers;
    float time;
    float deltaTime;
    std::uint32_t frame;
    std::uint32_t seed;
    Math::Vec3 origin;
    float padding;
};
static_assert(sizeof(ConstantsGpu) == Assets::c_computeBindingBytes + Assets::c_computeInputBytes);
static_assert(Assets::c_maxComputeBuffers * 4 == Assets::c_computeBindingBytes);

std::uint64_t bytesOf(const Assets::ComputeBuffer& buffer)
{
    return std::uint64_t{buffer.stride} * buffer.count;
}

/// @brief Another number for every program and start, the same in every run of the game (SplitMix64's mixing).
std::uint32_t seedOf(std::uint64_t key, std::uint32_t starts)
{
    std::uint64_t mixed = key * 0x9E3779B97F4A7C15ULL + starts;
    mixed = (mixed ^ (mixed >> 30U)) * 0xBF58476D1CE4E5B9ULL;
    mixed = (mixed ^ (mixed >> 27U)) * 0x94D049BB133111EBULL;
    return static_cast<std::uint32_t>(mixed ^ (mixed >> 31U));
}
} // namespace

ComputePass::ComputePass(RenderDevice& device, Log::Logger& log)
    : m_device(device)
    , m_log(log)
    , m_deviceUser(device.addUser(
          "ComputePass", [this](Rhi::IRhiDevice& old) { release(old); },
          [](Rhi::IRhiDevice&) -> Result<void> { return {}; }))
{
}

ComputePass::~ComputePass()
{
    if (m_device.hasDevice())
    {
        release(m_device.device());
    }
}

void ComputePass::destroyPipelines(Rhi::IRhiDevice& device, Program& program)
{
    for (const Rhi::PipelineHandle pipeline : program.pipelines)
    {
        device.destroy(pipeline); // deferred until the GPU is done with it, like the buffers
    }
    program.pipelines.clear();
    program.steps.clear();
}

void ComputePass::destroyBuffers(Rhi::IRhiDevice& device, Program& program)
{
    for (const Buffer& buffer : program.buffers)
    {
        device.destroy(buffer.buffer);
        for (const Rhi::BufferHandle readback : buffer.readback)
        {
            device.destroy(readback);
        }
    }
    program.buffers.clear();
    for (Rhi::BufferHandle& upload : program.uploads)
    {
        device.destroy(upload);
        upload = {};
    }
    for (Rhi::BufferHandle& constants : program.constants)
    {
        device.destroy(constants);
        constants = {};
    }
}

void ComputePass::release(Rhi::IRhiDevice& device)
{
    for (auto& [key, program] : m_programs)
    {
        destroyPipelines(device, program);
        destroyBuffers(device, program);
    }
    m_programs.clear();
}

void ComputePass::beginFrame(std::uint32_t frameSlot)
{
    Rhi::IRhiDevice& device = m_device.device();
    for (auto& [key, program] : m_programs)
    {
        program.imported = false;
        for (std::size_t i = 0; i < program.buffers.size(); ++i)
        {
            Buffer& buffer = program.buffers[i];
            const std::optional<std::uint32_t> starts = std::exchange(buffer.pending[frameSlot], std::nullopt);
            if (!starts)
            {
                continue;
            }
            const Assets::ComputeBuffer& desc = program.source.program->buffers[i];
            Effects::ComputeResult result{.key = key,
                                          .starts = *starts,
                                          .time = buffer.times[frameSlot],
                                          .buffer = desc.name,
                                          .words = std::vector<std::uint32_t>(bytesOf(desc) / 4)};
            std::memcpy(result.words.data(), device.mappedMemory(buffer.readback[frameSlot]).data(), bytesOf(desc));
            m_results.push_back(std::move(result));
        }
    }
}

std::vector<Effects::ComputeResult> ComputePass::takeResults()
{
    return std::exchange(m_results, {});
}

Result<void> ComputePass::makePipelines(Rhi::IRhiDevice& device, Program& program)
{
    const Shader::ShaderTarget target =
        device.backend() == Rhi::RhiBackend::D3D12 ? Shader::ShaderTarget::Dxil : Shader::ShaderTarget::Spirv;
    std::unordered_map<std::string, Step> made; // steps may share an entry point
    for (const Assets::ComputeStep& step : program.source.program->steps)
    {
        auto found = made.find(step.entry);
        // The group size is read from the SPIR-V, which is cooked for every backend.
        const Result<std::array<std::uint32_t, 3>> groups =
            program.source.shader->bytecode({}, step.entry, Shader::ShaderTarget::Spirv)
                .and_then([](std::span<const std::byte> spirv) { return Assets::computeGroupSize(spirv); })
                .and_then([&](const std::array<std::uint32_t, 3>& size)
                          { return Assets::computeGroups(*program.source.program, step, size); });
        if (!groups)
        {
            return Unexpected<Error>{groups.error()};
        }
        if (found == made.end())
        {
            const Result<std::span<const std::byte>> code = program.source.shader->bytecode({}, step.entry, target);
            if (!code)
            {
                return Unexpected<Error>{code.error()};
            }
            const Result<Rhi::PipelineHandle> pipeline =
                device.createComputePipeline({.code = *code, .entry = step.entry, .name = step.entry});
            if (!pipeline)
            {
                return Unexpected<Error>{pipeline.error()};
            }
            program.pipelines.push_back(*pipeline);
            found = made.emplace(step.entry, Step{.pipeline = *pipeline}).first;
        }
        program.steps.push_back({.pipeline = found->second.pipeline, .groups = *groups});
    }
    return {};
}

Result<void> ComputePass::makeBuffers(Rhi::IRhiDevice& device, Program& program)
{
    const auto make = [&device](Rhi::BufferHandle& out, std::uint64_t size, Rhi::RhiMemory memory,
                                const std::string& name) -> Result<void>
    {
        const Result<Rhi::BufferHandle> buffer =
            device.createBuffer({.size = size, .memory = memory, .tag = Memory::MemTag::Renderer, .name = name});
        if (!buffer)
        {
            return Unexpected<Error>{buffer.error()};
        }
        out = *buffer;
        return {};
    };
    const Assets::ComputeProgram& desc = *program.source.program;
    program.buffers.resize(desc.buffers.size());
    for (std::size_t i = 0; i < desc.buffers.size(); ++i)
    {
        const std::string name = std::format("Compute {}", desc.buffers[i].name);
        if (Result<void> made =
                make(program.buffers[i].buffer, bytesOf(desc.buffers[i]), Rhi::RhiMemory::GpuOnly, name);
            !made)
        {
            return made;
        }
        if (desc.buffers[i].read == Assets::ComputeRead::None)
        {
            continue;
        }
        for (Rhi::BufferHandle& readback : program.buffers[i].readback)
        {
            if (Result<void> made = make(readback, bytesOf(desc.buffers[i]), Rhi::RhiMemory::Readback, name); !made)
            {
                return made;
            }
        }
    }
    const bool writable = std::ranges::any_of(desc.buffers, [](const Assets::ComputeBuffer& buffer)
                                              { return buffer.write != Assets::ComputeRead::None; });
    for (Rhi::BufferHandle& upload : program.uploads)
    {
        if (Result<void> made = writable ? make(upload, std::uint64_t{Assets::c_maxComputeWriteNumbers} * 4,
                                                Rhi::RhiMemory::Upload, "Compute writes")
                                         : Result<void>{};
            !made)
        {
            return made;
        }
    }
    for (Rhi::BufferHandle& constants : program.constants)
    {
        if (Result<void> made = make(constants, Assets::c_computeBindingBytes + Assets::computeInputsSize(desc),
                                     Rhi::RhiMemory::Upload, "Compute constants");
            !made)
        {
            return made;
        }
    }
    return {};
}

void ComputePass::prepare(Rhi::IRhiDevice& device, Program& program, const Effects::ComputeRun& run)
{
    if (program.source.shader == run.source.shader && program.source.program == run.source.program)
    {
        return;
    }
    // Edited while it runs: with the same buffers it goes on with what's in them, so a change shows at once.
    const bool sameLayout =
        !program.failed && program.source.program != nullptr && run.source.program != nullptr &&
        program.source.program->buffers == run.source.program->buffers &&
        Assets::computeInputsSize(*program.source.program) == Assets::computeInputsSize(*run.source.program);
    destroyPipelines(device, program);
    if (!sameLayout)
    {
        destroyBuffers(device, program);
        program.fresh = true;
    }
    program.source = run.source;
    program.failed = true;
    if (run.source.shader == nullptr || run.source.program == nullptr)
    {
        return;
    }
    Result<void> made = makePipelines(device, program);
    if (made && !sameLayout)
    {
        made = makeBuffers(device, program);
    }
    if (!made)
    {
        MEOW2_LOG_ERROR(m_log, "The compute shader {} can't run: {}", run.source.program->shader, made.error());
        destroyPipelines(device, program);
        destroyBuffers(device, program);
        return;
    }
    program.failed = false;
}

void ComputePass::simulate(RenderGraph& graph, std::uint32_t frameSlot, std::span<const Effects::ComputeRun> runs)
{
    Rhi::IRhiDevice& device = m_device.device();
    for (auto& [key, program] : m_programs)
    {
        program.seen = false;
    }
    for (const Effects::ComputeRun& run : runs)
    {
        Program& program = m_programs[run.key];
        program.seen = true;
        prepare(device, program, run);
        if (program.failed)
        {
            continue;
        }
        if (program.starts != run.starts)
        {
            program.starts = run.starts;
            program.fresh = true;
        }
        const Assets::ComputeProgram& desc = *program.source.program;
        for (std::size_t i = 0; i < program.buffers.size(); ++i)
        {
            Buffer& buffer = program.buffers[i];
            buffer.resource = graph.import(buffer.buffer, buffer.state, desc.buffers[i].name);
        }
        program.imported = true;
        if (program.fresh || run.time > program.time) // paused: what was there is drawn again
        {
            addSteps(graph, frameSlot, program, run);
        }
        else
        {
            addWrites(graph, frameSlot, program, run); // it stands still, and what scripts change shows all the same
        }
    }
    std::erase_if(m_programs,
                  [&device](auto& entry)
                  {
                      if (entry.second.seen)
                      {
                          return false;
                      }
                      destroyPipelines(device, entry.second);
                      destroyBuffers(device, entry.second);
                      return true;
                  });
}

void ComputePass::addWrites(RenderGraph& graph, std::uint32_t frameSlot, Program& program,
                            const Effects::ComputeRun& run)
{
    // One number per place, the last one written: copies in one pass may run in any order, so none may overlap.
    std::map<std::pair<std::uint32_t, std::uint32_t>, std::uint32_t> words;
    std::uint64_t last = program.written;
    for (const Effects::ComputeWrite& write : run.writes)
    {
        // The program may have been edited since.
        if (write.number <= program.written || write.buffer >= program.buffers.size() ||
            std::uint64_t{write.word} * 4 + write.words.size() * 4 >
                bytesOf(program.source.program->buffers[write.buffer]))
        {
            last = std::max(last, write.number);
            continue;
        }
        last = std::max(last, write.number);
        for (std::uint32_t i = 0; i < write.words.size(); ++i)
        {
            words[{write.buffer, write.word + i}] = write.words[i];
        }
    }
    if (last == program.written)
    {
        return;
    }
    program.written = last;
    m_results.push_back(
        {.key = run.key, .starts = run.starts, .time = run.time, .buffer = {}, .words = {}, .written = last});

    /// @brief Words that lie side by side. Plain data.
    struct Region
    {
        Rhi::BufferHandle target{};
        std::uint64_t from = 0;
        std::uint64_t to = 0;
        std::uint64_t bytes = 0;
    };
    const Rhi::BufferHandle upload = program.uploads[frameSlot];
    if (!upload.isSet())
    {
        return;
    }
    const std::span<std::byte> mapped = m_device.device().mappedMemory(upload);
    std::vector<Region> regions;
    std::vector<GraphAccess> accesses;
    std::uint64_t at = 0;
    std::optional<std::pair<std::uint32_t, std::uint32_t>> before;
    for (const auto& [place, word] : words)
    {
        if (at + sizeof(word) > mapped.size())
        {
            break; // ComputeScene lets no more wait
        }
        const Buffer& buffer = program.buffers[place.first];
        if (!before || before->first != place.first)
        {
            accesses.push_back({buffer.resource, Rhi::ResourceState::CopyTarget});
        }
        if (!before || before->first != place.first || before->second + 1 != place.second)
        {
            regions.push_back({.target = buffer.buffer, .from = at, .to = std::uint64_t{place.second} * 4});
        }
        std::memcpy(mapped.data() + at, &word, sizeof(word));
        regions.back().bytes += sizeof(word);
        at += sizeof(word);
        before = place;
    }
    if (regions.empty())
    {
        return;
    }
    graph.addPass({.name = "Compute writes",
                   .accesses = std::move(accesses),
                   .record =
                       [upload, regions = std::move(regions)](Rhi::IRhiCommandList& list)
                   {
                       for (const Region& region : regions)
                       {
                           list.copyBuffer(upload, region.target, region.bytes, region.from, region.to);
                       }
                   },
                   .small = true});
}

void ComputePass::addSteps(RenderGraph& graph, std::uint32_t frameSlot, Program& program,
                           const Effects::ComputeRun& run)
{
    using Rhi::ResourceState;
    Rhi::IRhiDevice& device = m_device.device();
    const Assets::ComputeProgram& desc = *program.source.program;
    const bool first = std::exchange(program.fresh, false);
    if (first)
    {
        program.frame = 0;
        program.time = 0.0;
    }

    ConstantsGpu constants{};
    for (std::size_t i = 0; i < program.buffers.size(); ++i)
    {
        constants.buffers[i] = device.bindlessStorageIndex(program.buffers[i].buffer);
    }
    constants.time = static_cast<float>(run.time);
    constants.deltaTime = static_cast<float>(std::clamp(run.time - program.time, 0.0, c_longestStep));
    constants.frame = program.frame++;
    constants.seed = seedOf(run.key, run.starts);
    constants.origin = run.origin;
    program.time = run.time;
    const std::span<std::byte> mapped = device.mappedMemory(program.constants[frameSlot]);
    std::memcpy(mapped.data(), &constants, sizeof(constants));
    // The scene packed them with the same program, so they fit; the check is for a caller that didn't.
    if (!run.values.empty()) // a program without values: memcpy takes no null pointers
    {
        std::memcpy(mapped.data() + sizeof(constants), run.values.data(),
                    std::min(run.values.size(), mapped.size() - sizeof(constants)));
    }
    Shader::PushConstants push{};
    push.userData = device.bindlessIndex(program.constants[frameSlot]);

    std::vector<GraphAccess> cleared;
    std::vector<Rhi::BufferHandle> clears;
    std::vector<GraphAccess> written;
    for (std::size_t i = 0; i < program.buffers.size(); ++i)
    {
        written.push_back({program.buffers[i].resource, ResourceState::ShaderWrite});
        if (first || !desc.buffers[i].keep)
        {
            cleared.push_back({program.buffers[i].resource, ResourceState::CopyTarget});
            clears.push_back(program.buffers[i].buffer);
        }
    }
    if (!clears.empty())
    {
        graph.addPass({.name = "Compute clear",
                       .accesses = std::move(cleared),
                       .record =
                           [clears = std::move(clears)](Rhi::IRhiCommandList& list)
                       {
                           for (const Rhi::BufferHandle buffer : clears)
                           {
                               list.fillBuffer(buffer, 0);
                           }
                       },
                       .small = true});
    }
    bool wrote = false;
    for (std::size_t i = 0; i < program.steps.size(); ++i)
    {
        if (desc.steps[i].once && !first)
        {
            continue;
        }
        if (!desc.steps[i].once && !std::exchange(wrote, true))
        {
            addWrites(graph, frameSlot, program, run); // after what fills the buffers at the start
        }
        // Every step may write every buffer, so each waits for the one before: no shader has to think about that.
        graph.addPass({.name = std::format("Compute {}", desc.steps[i].entry),
                       .accesses = written,
                       .record =
                           [step = program.steps[i], push](Rhi::IRhiCommandList& list)
                       {
                           list.setPipeline(step.pipeline);
                           list.setPushConstants(push);
                           list.dispatch(step.groups[0], step.groups[1], step.groups[2]);
                       },
                       .small = true});
    }
    if (!wrote)
    {
        addWrites(graph, frameSlot, program, run);
    }
    for (std::size_t i = 0; i < program.buffers.size(); ++i)
    {
        Buffer& buffer = program.buffers[i];
        if (desc.buffers[i].read == Assets::ComputeRead::None)
        {
            continue;
        }
        const GraphResource target =
            graph.import(buffer.readback[frameSlot], ResourceState::Undefined, "Compute readback");
        graph.addPass({.name = "Compute readback",
                       .accesses = {{buffer.resource, ResourceState::CopySource}, {target, ResourceState::CopyTarget}},
                       .record =
                           [from = buffer.buffer, to = buffer.readback[frameSlot],
                            bytes = bytesOf(desc.buffers[i])](Rhi::IRhiCommandList& list)
                       {
                           list.copyBuffer(from, to, bytes);
                           list.barrier(to, ResourceState::CopyTarget, ResourceState::HostRead);
                       },
                       .small = true});
        buffer.pending[frameSlot] = program.starts;
        buffer.times[frameSlot] = run.time;
    }
}

std::optional<SwarmSource> ComputePass::drawn(std::uint64_t key) const
{
    const auto found = m_programs.find(key);
    if (found == m_programs.end() || found->second.failed || !found->second.imported ||
        !found->second.source.program->draw)
    {
        return std::nullopt;
    }
    const std::uint32_t index = *found->second.source.program->draw;
    const Assets::ComputeBuffer& desc = found->second.source.program->buffers[index];
    const Buffer& buffer = found->second.buffers[index];
    return SwarmSource{.resource = buffer.resource,
                       .heapIndex = m_device.device().bindlessIndex(buffer.buffer),
                       .stride = desc.stride,
                       .count = desc.count};
}

void ComputePass::endFrame(const RenderGraph& graph)
{
    for (auto& [key, program] : m_programs)
    {
        if (!std::exchange(program.imported, false))
        {
            continue;
        }
        for (Buffer& buffer : program.buffers)
        {
            buffer.state = graph.finalState(buffer.resource);
        }
    }
}
} // namespace Meow2::Renderer
