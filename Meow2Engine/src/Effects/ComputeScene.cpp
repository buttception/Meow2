/// @file
/// @brief ComputeScene (ComputeScene.h).

#include <Meow2/Effects/ComputeScene.h>
#include <Meow2/Scene/TransformHierarchy.h>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <format>
#include <limits>
#include <optional>
#include <utility>

namespace Meow2::Effects
{
namespace
{
const Assets::ComputeValue* findValue(const Assets::ComputeProgram& program, std::string_view name)
{
    const auto found = std::ranges::find(program.values, name, &Assets::ComputeValue::name);
    return found == program.values.end() ? nullptr : &*found;
}

/// @brief The component's text for a value, if it has any.
std::optional<std::string_view> textOf(const ComputeEffect& effect, std::string_view name)
{
    for (const std::string_view entry : effect.values)
    {
        const std::size_t equals = entry.find('=');
        if (equals != std::string_view::npos && entry.substr(0, equals) == name)
        {
            return entry.substr(equals + 1);
        }
    }
    return std::nullopt;
}
} // namespace

std::vector<std::byte> packComputeValues(const Assets::ComputeProgram& program, const ComputeEffect& effect,
                                         const std::unordered_map<std::string, std::vector<double>>& set)
{
    std::vector<std::byte> out;
    for (const Assets::ComputeValue& value : program.values)
    {
        std::vector<double> numbers = value.defaults;
        // Checked again here: the program may have been edited since the value was set.
        if (const auto found = set.find(value.name);
            found != set.end() && Assets::checkComputeNumbers(value, found->second))
        {
            numbers = found->second;
        }
        else if (const std::optional<std::string_view> text = textOf(effect, value.name))
        {
            if (Result<std::vector<double>> parsed = Assets::parseComputeNumbers(value, *text))
            {
                numbers = std::move(*parsed);
            }
        }
        for (const double number : numbers)
        {
            const std::uint32_t word = value.type == Assets::ComputeValueType::Int
                                           ? static_cast<std::uint32_t>(static_cast<std::int32_t>(number))
                                           : std::bit_cast<std::uint32_t>(static_cast<float>(number));
            const std::size_t at = out.size();
            out.resize(at + sizeof(word));
            std::memcpy(out.data() + at, &word, sizeof(word));
        }
    }
    return out;
}

ComputeScene::ComputeScene(ComputeLookup lookup)
    : m_lookup(std::move(lookup))
{
}

ComputeScene::State& ComputeScene::stateOf(entt::entity entity, AssetId program)
{
    State& state = m_states[entity];
    if (state.key == 0 || state.program != program)
    {
        // A new entity, one whose handle was used before, or one given another program.
        state = State{};
        state.key = m_nextKey++;
        state.program = program;
    }
    return state;
}

void ComputeScene::update(Scene::Scene& scene, const ComputeUpdate& update)
{
    m_runs.clear();
    if (!update.playing)
    {
        return;
    }
    for (auto& [entity, state] : m_states)
    {
        state.seen = false;
    }
    for (const auto [entity, effect] : scene.registry().view<const ComputeEffect>().each())
    {
        if (!effect.program.isValid())
        {
            continue;
        }
        State& state = stateOf(entity, effect.program);
        state.seen = true;
        ComputeSource source = m_lookup(effect.program);
        if (source.program == nullptr)
        {
            continue; // the one who looks it up has said why
        }
        if (effect.playing)
        {
            state.time += static_cast<double>(std::max(update.seconds, 0.0F));
        }
        Math::Vec3 origin{};
        if (const auto* world = scene.registry().try_get<Scene::WorldTransform>(entity))
        {
            origin = {world->matrix._41, world->matrix._42, world->matrix._43};
        }
        const float radius = std::isfinite(effect.boundsRadius) ? std::max(effect.boundsRadius, 0.0F) : 0.0F;
        std::vector<std::byte> values = packComputeValues(*source.program, effect, state.values);
        std::vector<ComputeWrite> writes;
        writes.reserve(state.writes.size());
        for (const auto& [place, write] : state.writes)
        {
            writes.push_back(write);
        }
        std::ranges::sort(writes, {}, &ComputeWrite::number);
        m_runs.push_back({.key = state.key,
                          .starts = state.starts,
                          .entity = entity,
                          .source = std::move(source),
                          .time = state.time,
                          .origin = origin,
                          .boundsRadius = radius,
                          .values = std::move(values),
                          .writes = std::move(writes)});
    }
    std::erase_if(m_states, [](const auto& entry) { return !entry.second.seen; });
    // The registry's order changes as components come and go; the renderer's work shouldn't.
    std::ranges::sort(m_runs, {}, &ComputeRun::key);
}

void ComputeScene::setResults(std::span<const ComputeResult> results)
{
    for (const ComputeResult& result : results)
    {
        for (auto& [entity, state] : m_states)
        {
            if (state.key != result.key)
            {
                continue;
            }
            std::erase_if(state.writes,
                          [&](const auto& entry)
                          {
                              const bool in = entry.second.number <= result.written;
                              state.waiting -= in ? entry.second.words.size() : 0;
                              return in;
                          });
            if (state.starts == result.starts && !result.buffer.empty())
            {
                state.results[result.buffer] = {.time = result.time, .words = result.words};
            }
        }
    }
}

Result<ComputeSource> ComputeScene::sourceOf(const Scene::Scene& scene, entt::entity entity) const
{
    const auto* effect = scene.registry().valid(entity) ? scene.registry().try_get<ComputeEffect>(entity) : nullptr;
    if (effect == nullptr || !effect->program.isValid())
    {
        return fail(ErrorCode::NotFound, "the entity has no ComputeEffect with a program");
    }
    ComputeSource source = m_lookup(effect->program);
    if (source.program == nullptr)
    {
        return fail(ErrorCode::NotFound, "the entity's compute program couldn't be loaded");
    }
    return source;
}

Result<void> ComputeScene::setValue(const Scene::Scene& scene, entt::entity entity, std::string_view name,
                                    std::span<const double> numbers)
{
    const Result<ComputeSource> source = sourceOf(scene, entity);
    if (!source)
    {
        return fail(source.error().code, source.error().message);
    }
    const Assets::ComputeValue* value = findValue(*source->program, name);
    if (value == nullptr)
    {
        return fail(ErrorCode::NotFound, std::format("the compute program has no value called \"{}\"", name));
    }
    if (Result<void> checked = Assets::checkComputeNumbers(*value, numbers); !checked)
    {
        return checked;
    }
    State& state = stateOf(entity, scene.registry().get<ComputeEffect>(entity).program);
    state.values[std::string{name}].assign(numbers.begin(), numbers.end());
    return {};
}

Result<std::uint32_t> ComputeScene::bufferOf(const ComputeSource& source, std::string_view name)
{
    const auto& buffers = source.program->buffers;
    const auto found = std::ranges::find(buffers, name, &Assets::ComputeBuffer::name);
    if (found == buffers.end())
    {
        return fail(ErrorCode::NotFound, std::format("the compute program has no buffer called \"{}\"", name));
    }
    return static_cast<std::uint32_t>(found - buffers.begin());
}

Result<void> ComputeScene::write(const Scene::Scene& scene, entt::entity entity, std::string_view name,
                                 std::int64_t element, std::span<const double> numbers, std::int64_t first)
{
    const Result<ComputeSource> source = sourceOf(scene, entity);
    const Result<std::uint32_t> index =
        source ? bufferOf(*source, name) : Result<std::uint32_t>{Unexpected<Error>{source.error()}};
    if (!index)
    {
        return Unexpected<Error>{index.error()};
    }
    const Assets::ComputeBuffer& buffer = source->program->buffers[*index];
    if (buffer.write == Assets::ComputeRead::None)
    {
        return fail(ErrorCode::InvalidArgument,
                    std::format("the buffer \"{}\" can't be written: give it a `write` in the .m2compute file", name));
    }
    if (element < 0 || element >= std::int64_t{buffer.count})
    {
        return fail(ErrorCode::InvalidArgument,
                    std::format("\"{}\" has elements 0 to {}, not {}", name, buffer.count - 1, element));
    }
    const std::int64_t size = buffer.stride / 4;
    if (numbers.empty() || first < 0 || first >= size || static_cast<std::int64_t>(numbers.size()) > size - first)
    {
        return fail(ErrorCode::InvalidArgument,
                    std::format("an element of \"{}\" has {} numbers; {} from number {} don't fit", name, size,
                                numbers.size(), first));
    }
    ComputeWrite write{.buffer = *index, .word = static_cast<std::uint32_t>(element * size + first), .words = {}};
    for (const double number : numbers)
    {
        // Checked, because casting a number the type can't hold is undefined.
        const bool whole = buffer.write != Assets::ComputeRead::Float;
        const double least = !whole ? -static_cast<double>(std::numeric_limits<float>::max())
                             : buffer.write == Assets::ComputeRead::Int
                                 ? static_cast<double>(std::numeric_limits<std::int32_t>::min())
                                 : 0.0;
        const double most = !whole ? static_cast<double>(std::numeric_limits<float>::max())
                            : buffer.write == Assets::ComputeRead::Int
                                ? static_cast<double>(std::numeric_limits<std::int32_t>::max())
                                : static_cast<double>(std::numeric_limits<std::uint32_t>::max());
        if (!(number >= least && number <= most))
        {
            return fail(ErrorCode::InvalidArgument, std::format("{} doesn't fit into \"{}\"", number, name));
        }
        write.words.push_back(!whole ? std::bit_cast<std::uint32_t>(static_cast<float>(number))
                              : buffer.write == Assets::ComputeRead::Int
                                  ? static_cast<std::uint32_t>(static_cast<std::int32_t>(number))
                                  : static_cast<std::uint32_t>(number));
    }
    State& state = stateOf(entity, scene.registry().get<ComputeEffect>(entity).program);
    const WritePlace place{write.buffer, write.word, write.words.size()};
    if (!state.writes.contains(place))
    {
        if (state.waiting + write.words.size() > Assets::c_maxComputeWriteNumbers)
        {
            return fail(ErrorCode::InvalidArgument,
                        std::format("{} numbers wait to be written already: write fewer each frame", state.waiting));
        }
        state.waiting += write.words.size();
    }
    write.number = state.nextWrite++;
    state.writes.insert_or_assign(place, std::move(write));
    return {};
}

Result<std::optional<double>> ComputeScene::age(const Scene::Scene& scene, entt::entity entity,
                                                std::string_view name) const
{
    if (const Result<std::vector<double>> numbers = read(scene, entity, name); !numbers)
    {
        return Unexpected<Error>{numbers.error()};
    }
    const auto state = m_states.find(entity);
    if (state == m_states.end())
    {
        return std::optional<double>{};
    }
    const auto found = state->second.results.find(std::string{name});
    return found == state->second.results.end() ? std::optional<double>{}
                                                : std::max(state->second.time - found->second.time, 0.0);
}

Result<std::vector<double>> ComputeScene::read(const Scene::Scene& scene, entt::entity entity,
                                               std::string_view name) const
{
    const Result<ComputeSource> source = sourceOf(scene, entity);
    if (!source)
    {
        return fail(source.error().code, source.error().message);
    }
    const Result<std::uint32_t> index = bufferOf(*source, name);
    if (!index)
    {
        return Unexpected<Error>{index.error()};
    }
    const Assets::ComputeBuffer* buffer = &source->program->buffers[*index];
    if (buffer->read == Assets::ComputeRead::None)
    {
        return fail(ErrorCode::InvalidArgument,
                    std::format("the buffer \"{}\" can't be read: give it a `read` in the .m2compute file", name));
    }
    std::vector<double> numbers;
    const auto state = m_states.find(entity);
    if (state == m_states.end())
    {
        return numbers;
    }
    const auto found = state->second.results.find(std::string{name});
    if (found == state->second.results.end())
    {
        return numbers;
    }
    numbers.reserve(found->second.words.size());
    for (const std::uint32_t word : found->second.words)
    {
        switch (buffer->read)
        {
            case Assets::ComputeRead::Float:
                numbers.push_back(static_cast<double>(std::bit_cast<float>(word)));
                break;
            case Assets::ComputeRead::Int:
                numbers.push_back(static_cast<double>(static_cast<std::int32_t>(word)));
                break;
            case Assets::ComputeRead::UInt:
            case Assets::ComputeRead::None:
                numbers.push_back(static_cast<double>(word));
                break;
        }
    }
    return numbers;
}

bool ComputeScene::restart(const Scene::Scene& scene, entt::entity entity)
{
    const auto* effect = scene.registry().valid(entity) ? scene.registry().try_get<ComputeEffect>(entity) : nullptr;
    if (effect == nullptr || !effect->program.isValid())
    {
        return false;
    }
    State& state = stateOf(entity, effect->program);
    ++state.starts;
    state.time = 0.0;
    state.results.clear();
    state.writes.clear();
    state.waiting = 0;
    return true;
}

void ComputeScene::clear()
{
    m_states.clear();
    m_runs.clear();
}

void registerComputeComponents(Scene::ComponentRegistry& registry)
{
    using Scene::component;
    using Scene::field;
    using C = ComputeEffect;
    registry.add(
        component<C>("ComputeEffect", 1,
                     {Scene::withAssetKind(field<C>("program", [](C& c) -> auto& { return c.program; }), "compute"),
                      field<C>("playing", [](C& c) -> auto& { return c.playing; }),
                      field<C>("values", [](C& c) -> auto& { return c.values; }),
                      field<C>("boundsRadius", [](C& c) -> auto& { return c.boundsRadius; })}));
}
} // namespace Meow2::Effects
