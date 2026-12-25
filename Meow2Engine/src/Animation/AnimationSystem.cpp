/// @file
/// @brief AnimationSystem (AnimationSystem.h).

#include <Meow2/Animation/AnimationSystem.h>
#include <Meow2/Core/Assert.h>
#include <Meow2/Core/Jobs/JobSystem.h>
#include <Meow2/Core/Profiling/Profile.h>

#include <DirectXMath.h>

#include <algorithm>
#include <cmath>
#include <optional>
#include <string_view>
#include <utility>

namespace Meow2::Animation
{
namespace
{
entt::entity parentOf(const Scene::Scene::Registry& registry, entt::entity entity)
{
    const auto* parent = registry.try_get<Scene::Parent>(entity);
    return parent != nullptr ? parent->entity : entt::entity{entt::null};
}

std::string_view nameOf(const Scene::Scene::Registry& registry, entt::entity entity)
{
    const auto* name = registry.try_get<Scene::NameComponent>(entity);
    return name != nullptr ? std::string_view{name->name} : std::string_view{};
}

/// @brief A time within a clip: wrapped around when looping, else clamped to it.
float within(float time, float duration, bool loop)
{
    if (!std::isfinite(time) || !(duration > 0.0F))
    {
        return 0.0F;
    }
    if (!loop)
    {
        return std::clamp(time, 0.0F, duration);
    }
    const float wrapped = std::fmod(time, duration);
    return wrapped < 0.0F ? wrapped + duration : wrapped;
}

/// @brief How far a layer covers the ones below: 0..1, eased at both ends.
float coverage(float faded, float fade)
{
    const float t = fade > 0.0F ? std::clamp(faded / fade, 0.0F, 1.0F) : 1.0F;
    return t * t * (3.0F - 2.0F * t);
}

/// @brief The two animations of a blend around a value: indices, and how much of the second.
struct Neighbours
{
    std::size_t low = 0;
    std::size_t high = 0;
    float t = 0.0F;
};

/// @brief Finds a blend's animations around a value among those `usable` accepts (loaded ones).
/// @return Nothing when none is.
template <typename Usable>
std::optional<Neighbours> neighboursOf(const AnimationBlend& blend, float value, const Usable& usable)
{
    const auto position = [&blend](std::size_t i)
    {
        return i < blend.positions.size() ? blend.positions[i] : 0.0F;
    };
    std::optional<std::size_t> low;
    std::optional<std::size_t> high;
    for (std::size_t i = 0; i < blend.animations.size(); ++i)
    {
        if (!usable(blend.animations[i]))
        {
            continue;
        }
        if (position(i) <= value && (!low || position(i) > position(*low)))
        {
            low = i;
        }
        if (position(i) >= value && (!high || position(i) < position(*high)))
        {
            high = i;
        }
    }
    if (!low && !high)
    {
        return std::nullopt;
    }
    if (!low || !high)
    {
        return Neighbours{.low = low ? *low : *high, .high = low ? *low : *high};
    }
    const float span = position(*high) - position(*low);
    return Neighbours{.low = *low, .high = *high, .t = span > 0.0F ? (value - position(*low)) / span : 0.0F};
}

/// @brief The most animations one Animator fades between; the oldest go first.
constexpr std::size_t c_maxLayers = 8;

/// @brief The most rounds of a looping animation whose events one update reports, after a very long frame.
constexpr int c_maxRounds = 8;

/// @brief The fewest Animators worth a job of their own: a pose takes some microseconds.
constexpr std::uint32_t c_animatorsPerJob = 8;
} // namespace

AnimationSystem::AnimationSystem(Scene::Scene& scene, Scene::TransformHierarchy& hierarchy,
                                 const AnimationLibrary& library, Jobs::JobSystem& jobs)
    : m_scene(scene)
    , m_hierarchy(hierarchy)
    , m_library(library)
    , m_jobs(jobs)
    , m_scratch(jobs.threadCount())
{
    scene.registerComponent<Animator>();
    scene.registerComponent<AnimationBlend>();
    scene.registerComponent<SkinnedMesh>();
}

void AnimationSystem::update(float seconds)
{
    MEOW2_PROFILE_ZONE_NAMED("Animation");
    m_events.clear();
    ++m_updates;
    const Scene::Scene::Registry& registry = m_scene.registry();
    bool added = false;
    // In turn: time, events and what each one mixes. Then the poses on jobs, and in turn again, writing them.
    std::size_t count = 0;
    for (const auto [entity, animator] : m_scene.registry().view<Animator>().each())
    {
        const auto* blend = registry.try_get<AnimationBlend>(entity);
        const auto [found, fresh] = m_states.try_emplace(entity);
        added = added || fresh;
        State& state = found->second;
        if (fresh)
        {
            state.turn = m_nextTurn++;
        }
        const bool started = followFields(animator, blend, state);
        if (state.layers.empty())
        {
            continue;
        }
        // The first update shows where an animation starts; time passes from the next one on.
        advance(entity, animator, blend, state, seconds, started);

        // Standing still, it leaves its entities to whatever else moves them.
        const Layer& top = state.layers.back();
        const float value = state.blendValue.value_or(0.0F);
        const bool still = state.posed && !state.behind && state.layers.size() == 1 &&
                           animator.time == state.writtenTime && (top.clip != nullptr || value == state.posedValue);
        const float shown =
            top.clip != nullptr ? top.time : top.time * (blend != nullptr ? blendLength(*blend, value) : 0.0F);
        if (!still || shown != state.writtenTime)
        {
            // Turns are counted, not taken from the entity's number: the characters of a crowd made from one model are
            // evenly apart in those, and could all get the same one.
            state.behind = state.posed && (m_updates + state.turn) % state.rate.interval != 0;
            if (!state.behind)
            {
                if (count == m_work.size())
                {
                    m_work.emplace_back();
                }
                count += mixLayers(entity, blend, state, m_work[count]) ? 1U : 0U;
            }
        }
        animator.time = shown;
        state.writtenTime = shown;
    }
    pose(count);
    if (added)
    {
        forgetGone();
    }
}

bool AnimationSystem::mixLayers(entt::entity entity, const AnimationBlend* blend, State& state, Work& work)
{
    // What each layer adds: it covers what's below, so the older ones get what the newer leave.
    work.sources.clear();
    float left = 1.0F;
    std::size_t covered = 0; // layers below this one are hidden
    for (std::size_t i = state.layers.size(); i-- > 0;)
    {
        const Layer& layer = state.layers[i];
        const float cover = i == 0 ? 1.0F : coverage(layer.faded, layer.fade);
        addSources(layer, blend, state, left * cover, work.sources);
        left *= 1.0F - cover;
        covered = cover >= 1.0F && covered == 0 ? i : covered;
    }
    for (Source& source : work.sources)
    {
        source.entities = bind(source.clip->rig, entity).entities;
    }
    // Only now: posed once more without them, what only they moved is at rest.
    state.layers.erase(state.layers.begin(), state.layers.begin() + static_cast<std::ptrdiff_t>(covered));
    state.posed = true;
    state.posedValue = state.blendValue.value_or(0.0F);
    state.posedAt = m_updates;
    state.behind = false;
    return !work.sources.empty();
}

void AnimationSystem::pose(std::size_t count)
{
    const auto workOutRange = [this](std::uint32_t begin, std::uint32_t end, std::uint32_t threadIndex)
    {
        for (std::uint32_t i = begin; i < end; ++i)
        {
            workOut(m_work[i], m_scratch[threadIndex]);
        }
    };
    const auto poses = static_cast<std::uint32_t>(count);
    if (poses <= c_animatorsPerJob)
    {
        workOutRange(0, poses, m_jobs.threadIndex());
    }
    else
    {
        Jobs::Job job = m_jobs.parallelFor(poses, c_animatorsPerJob, workOutRange);
        m_jobs.wait(job);
    }
    for (std::size_t i = 0; i < count; ++i)
    {
        apply(m_work[i].posed);
        m_work[i].sources.clear(); // lets go of the clips
    }
}

void AnimationSystem::setRate(entt::entity entity, const PoseRate& rate)
{
    if (const auto found = m_states.find(entity); found != m_states.end())
    {
        PoseRate& kept = found->second.rate;
        kept = rate;
        kept.interval = std::max(rate.interval, 1U);
        kept.hold = std::clamp(rate.hold, 1U, kept.interval);
    }
}

std::size_t AnimationSystem::catchUp(std::span<const entt::entity> entities)
{
    const Scene::Scene::Registry& registry = m_scene.registry();
    std::size_t count = 0;
    for (const entt::entity entity : entities)
    {
        const auto found = m_states.find(entity);
        if (found == m_states.end() || !found->second.behind || !registry.valid(entity))
        {
            continue;
        }
        if (count == m_work.size())
        {
            m_work.emplace_back();
        }
        count += mixLayers(entity, registry.try_get<AnimationBlend>(entity), found->second, m_work[count]) ? 1U : 0U;
    }
    pose(count);
    return count;
}

std::optional<PoseTurn> AnimationSystem::turnOf(entt::entity entity) const
{
    const auto found = m_states.find(entity);
    if (found == m_states.end() || found->second.rate == PoseRate{})
    {
        return std::nullopt;
    }
    const State& state = found->second;
    if (!state.behind && m_updates - state.posedAt >= state.rate.interval)
    {
        return std::nullopt; // it stands still, and something else may move its entities
    }
    return PoseTurn{.rate = state.rate, .posedAt = state.posedAt, .now = m_updates, .place = state.turn};
}

bool AnimationSystem::followFields(const Animator& animator, const AnimationBlend* blend, State& state)
{
    // Clips of a model that was loaded again are others with the same IDs.
    for (Layer& layer : state.layers)
    {
        if (layer.animation.isValid())
        {
            std::shared_ptr<const Clip> clip = m_library.clip(layer.animation);
            if (clip != nullptr && clip != layer.clip)
            {
                layer.clip = std::move(clip);
                state.posed = false;
            }
        }
    }
    if (blend == nullptr)
    {
        state.blendValue.reset();
        if (std::erase_if(state.layers, [](const Layer& layer) { return layer.clip == nullptr; }) > 0)
        {
            state.posed = false;
        }
    }
    const bool wantsBlend = !animator.animation.isValid();
    std::shared_ptr<const Clip> clip = wantsBlend ? nullptr : m_library.clip(animator.animation);
    if (wantsBlend ? blend == nullptr : clip == nullptr)
    {
        if (wantsBlend)
        {
            state.layers.clear(); // nothing to play
            state.posed = false;
        }
        return false; // or not loaded yet: what plays goes on
    }
    Layer* top = state.layers.empty() ? nullptr : &state.layers.back();
    const bool starts = top == nullptr || top->animation != animator.animation || state.restart;
    if (starts)
    {
        const bool set = top == nullptr || animator.time != state.writtenTime || state.restart;
        const float start = wantsBlend || !set ? 0.0F : animator.time;
        state.layers.push_back({.animation = animator.animation,
                                .clip = clip,
                                .time = start,
                                .fade = top == nullptr ? 0.0F : std::max(animator.fade, 0.0F)});
        if (state.layers.size() > c_maxLayers)
        {
            state.layers.erase(state.layers.begin());
        }
        top = &state.layers.back();
        state.posed = false;
        if (clip != nullptr)
        {
            state.lastRig = clip->rig;
        }
    }
    else if (animator.time != state.writtenTime) // set by hand
    {
        const float length =
            blend != nullptr && wantsBlend ? blendLength(*blend, state.blendValue.value_or(blend->value)) : 0.0F;
        top->time = !wantsBlend ? animator.time : (length > 0.0F ? animator.time / length : 0.0F);
        state.posed = false;
    }
    state.restart = false;
    top->speed = animator.speed;
    top->loop = animator.loop || wantsBlend;
    top->playing = animator.playing;
    return starts;
}

void AnimationSystem::advance(entt::entity entity, Animator& animator, const AnimationBlend* blend, State& state,
                              float seconds, bool started)
{
    if (blend != nullptr)
    {
        // Smoothed towards the value, however long the frames are; close enough is there.
        const float old = state.blendValue.value_or(blend->value);
        const float step = blend->smoothing > 0.0F ? 1.0F - std::exp(-seconds / blend->smoothing) : 1.0F;
        const float next = old + (blend->value - old) * step;
        const float close = 1e-4F * std::max(1.0F, std::abs(blend->value));
        state.blendValue = std::abs(blend->value - next) <= close || !std::isfinite(next) ? blend->value : next;
    }
    for (std::size_t i = 0; i < state.layers.size(); ++i)
    {
        Layer& layer = state.layers[i];
        const bool top = i + 1 == state.layers.size();
        const bool first = top && started;
        const float passed = first ? 0.0F : seconds;
        layer.faded += passed;
        const float step = layer.playing ? passed * layer.speed : 0.0F;
        if (layer.clip == nullptr)
        {
            const float value = state.blendValue.value_or(0.0F);
            const float length = blendLength(*blend, value);
            const float moved = layer.time + (length > 0.0F ? step / length : 0.0F);
            const auto usable = [this](AssetId id)
            {
                return m_library.clip(id) != nullptr;
            };
            if (const std::optional<Neighbours> around = neighboursOf(*blend, value, usable); around && top)
            {
                const AssetId heaviest = blend->animations[around->t < 0.5F ? around->low : around->high];
                const std::shared_ptr<const Clip> clip = m_library.clip(heaviest);
                passMarks(entity, heaviest, *clip, layer.time * clip->duration, moved * clip->duration, true,
                          first && layer.playing);
            }
            layer.time = within(moved, 1.0F, true);
            continue;
        }
        const float moved = layer.time + step;
        if (top)
        {
            passMarks(entity, layer.animation, *layer.clip, layer.time, moved, layer.loop, first && layer.playing);
        }
        const float duration = layer.clip->duration;
        const bool ended =
            !layer.loop && layer.playing && ((step > 0.0F && moved >= duration) || (step < 0.0F && moved <= 0.0F));
        layer.time = within(moved, duration, layer.loop);
        if (!ended)
        {
            continue;
        }
        layer.playing = false;
        if (!top)
        {
            continue;
        }
        m_events.push_back({.entity = entity,
                            .animation = layer.animation,
                            .kind = AnimationEventKind::End,
                            .name = layer.clip->name});
        animator.playing = false;
        if (blend != nullptr && animator.returnToBlend)
        {
            animator.animation = {}; // the next update starts the blend over this last pose
            animator.playing = true;
            animator.loop = true;
            animator.speed = state.blendSpeed;
        }
    }
}

float AnimationSystem::blendLength(const AnimationBlend& blend, float value) const
{
    const auto usable = [this](AssetId id)
    {
        return m_library.clip(id) != nullptr;
    };
    const std::optional<Neighbours> around = neighboursOf(blend, value, usable);
    if (!around)
    {
        return 0.0F;
    }
    const float low = m_library.clip(blend.animations[around->low])->duration;
    const float high = m_library.clip(blend.animations[around->high])->duration;
    return low + (high - low) * around->t;
}

void AnimationSystem::passMarks(entt::entity entity, AssetId animation, const Clip& clip, float from, float to,
                                bool loop, bool first)
{
    const std::span<const Assets::AnimationEventMark> marks = m_library.events(animation);
    if (marks.empty() || (from == to && !first))
    {
        return;
    }
    const float duration = clip.duration;
    const auto note = [&](const Assets::AnimationEventMark& mark)
    {
        m_events.push_back(
            {.entity = entity, .animation = animation, .kind = AnimationEventKind::Mark, .name = mark.name});
    };
    // Each round is the clip's own time moved by a whole number of lengths. A mark counts once, when time reaches it:
    // the end of one round and the start of the next are different moments of the file.
    const bool forwards = to >= from;
    const float low = std::min(from, to);
    const float high = std::max(from, to);
    const bool rounds = loop && duration > 0.0F;
    const int lastRound = rounds ? static_cast<int>(std::clamp(std::floor(high / duration), -1e6F, 1e6F)) : 0;
    const int firstRound = rounds ? std::max(static_cast<int>(std::clamp(std::floor(low / duration), -1e6F, 1e6F)),
                                             lastRound - c_maxRounds)
                                  : 0;
    const auto passed = [&](float at)
    {
        return (first && at == from) || (forwards ? at > from && at <= to : at < from && at >= to);
    };
    const int count = lastRound - firstRound + 1;
    for (int i = 0; i < count; ++i)
    {
        const int round = forwards ? firstRound + i : lastRound - i;
        const float offset = static_cast<float>(round) * duration;
        for (std::size_t k = 0; k < marks.size(); ++k)
        {
            const Assets::AnimationEventMark& mark = marks[forwards ? k : marks.size() - 1 - k];
            // A mark past the end (the animation got shorter) sounds at the end.
            if (passed(std::clamp(mark.time, 0.0F, duration) + offset))
            {
                note(mark);
            }
        }
    }
}

void AnimationSystem::addSources(const Layer& layer, const AnimationBlend* blend, const State& state, float weight,
                                 std::vector<Source>& sources) const
{
    if (layer.clip != nullptr)
    {
        sources.push_back({.clip = layer.clip, .time = layer.time, .weight = weight, .entities = {}});
        return;
    }
    const auto usable = [this](AssetId id)
    {
        return m_library.clip(id) != nullptr;
    };
    const std::optional<Neighbours> around = neighboursOf(*blend, state.blendValue.value_or(blend->value), usable);
    if (!around)
    {
        return;
    }
    for (std::size_t i = 0; i < blend->animations.size(); ++i)
    {
        std::shared_ptr<const Clip> clip = m_library.clip(blend->animations[i]);
        if (clip == nullptr)
        {
            continue;
        }
        // The others too, at no weight: what only they move goes back to rest when the value leaves them.
        const float share = (i == around->low ? 1.0F - around->t : 0.0F) + (i == around->high ? around->t : 0.0F);
        const float time = layer.time * clip->duration;
        sources.push_back({.clip = std::move(clip), .time = time, .weight = weight * share, .entities = {}});
    }
}

void AnimationSystem::workOut(Work& work, Scratch& scratch)
{
    work.posed.clear();
    if (work.sources.size() == 1)
    {
        workOutSingle(work.sources.front(), work.posed, scratch);
    }
    else
    {
        workOutMixed(work.sources, work.posed, scratch);
    }
}

void AnimationSystem::workOutSingle(const Source& source, std::vector<Posed>& out, Scratch& scratch)
{
    const std::size_t nodes = source.clip->rig->nodes.size();
    scratch.locals.assign(nodes, {});
    scratch.moved.assign(nodes, {});
    for (const Assets::ImportedChannel& channel : source.clip->channels)
    {
        const auto node = static_cast<std::size_t>(channel.node);
        const entt::entity entity = source.entities[node];
        if (entity == entt::null)
        {
            continue;
        }
        if (channel.path == Assets::AnimationPath::Weights)
        {
            Posed& posed = out.emplace_back();
            posed.entity = entity;
            posed.moved[static_cast<std::size_t>(channel.path)] = true;
            Assets::sampleWeights(channel, source.time, posed.morphs);
            continue;
        }
        scratch.moved[node][static_cast<std::size_t>(channel.path)] = true;
        Assets::applyChannel(channel, source.time, scratch.locals[node]);
    }
    for (std::size_t node = 0; node < nodes; ++node)
    {
        if (std::ranges::find(scratch.moved[node], true) != scratch.moved[node].end())
        {
            out.push_back({.entity = source.entities[node],
                           .local = scratch.locals[node],
                           .morphs = {},
                           .moved = scratch.moved[node]});
        }
    }
}

void AnimationSystem::workOutMixed(std::span<const Source> sources, std::vector<Posed>& out, Scratch& scratch)
{
    scratch.mixed.clear();
    scratch.mixedOf.clear();
    // Nearly always every source is of one model, and an entity's place is its node.
    const bool oneRig = std::ranges::all_of(sources, [&sources](const Source& source)
                                            { return source.clip->rig == sources.front().clip->rig; });
    if (oneRig)
    {
        scratch.mixed.resize(sources.front().clip->rig->nodes.size());
    }
    const auto mixedOf = [&scratch, oneRig](std::size_t node, entt::entity entity) -> Mixed&
    {
        std::size_t place = node;
        if (!oneRig)
        {
            place = scratch.mixedOf.try_emplace(entity, scratch.mixed.size()).first->second;
            scratch.mixed.resize(std::max(scratch.mixed.size(), place + 1));
        }
        scratch.mixed[place].entity = entity;
        return scratch.mixed[place];
    };
    for (const Source& source : sources)
    {
        const Rig& rig = *source.clip->rig;
        // The source's whole pose: rest, and over it what the animation moves.
        scratch.locals.resize(rig.nodes.size());
        scratch.moved.assign(rig.nodes.size(), {});
        for (std::size_t node = 0; node < rig.nodes.size(); ++node)
        {
            scratch.locals[node] = rig.nodes[node].rest;
        }
        for (const Assets::ImportedChannel& channel : source.clip->channels)
        {
            const auto node = static_cast<std::size_t>(channel.node);
            scratch.moved[node][static_cast<std::size_t>(channel.path)] = true;
            if (channel.path != Assets::AnimationPath::Weights && source.weight > 0.0F)
            {
                Assets::applyChannel(channel, source.time, scratch.locals[node]);
            }
        }
        for (std::size_t node = 0; node < rig.nodes.size(); ++node)
        {
            if (source.entities[node] == entt::null)
            {
                continue;
            }
            Mixed& mixed = mixedOf(node, source.entities[node]);
            for (std::size_t path = 0; path < mixed.moved.size(); ++path)
            {
                mixed.moved[path] = mixed.moved[path] || scratch.moved[node][path];
            }
            // At least a trace of each, so an entity only weightless sources know still has a pose: its rest.
            const float weight = std::max(source.weight, 1e-6F);
            const Math::Transform& local = scratch.locals[node];
            const Math::Quat& q = local.rotation;
            // q and -q are the same rotation; summed, they'd cancel out.
            const float side =
                mixed.rotation.x * q.x + mixed.rotation.y * q.y + mixed.rotation.z * q.z + mixed.rotation.w * q.w;
            const float turn = side < 0.0F ? -weight : weight;
            mixed.weight += weight;
            mixed.position = {mixed.position.x + weight * local.position.x,
                              mixed.position.y + weight * local.position.y,
                              mixed.position.z + weight * local.position.z};
            mixed.rotation = {mixed.rotation.x + turn * q.x, mixed.rotation.y + turn * q.y,
                              mixed.rotation.z + turn * q.z, mixed.rotation.w + turn * q.w};
            mixed.scale = {mixed.scale.x + weight * local.scale.x, mixed.scale.y + weight * local.scale.y,
                           mixed.scale.z + weight * local.scale.z};
            std::vector<float> morphs = rig.nodes[node].weights;
            if (scratch.moved[node][static_cast<std::size_t>(Assets::AnimationPath::Weights)] && source.weight > 0.0F)
            {
                for (const Assets::ImportedChannel& channel : source.clip->channels)
                {
                    if (channel.path == Assets::AnimationPath::Weights &&
                        static_cast<std::size_t>(channel.node) == node)
                    {
                        Assets::sampleWeights(channel, source.time, morphs);
                    }
                }
            }
            mixed.morphs.resize(std::max(mixed.morphs.size(), morphs.size()));
            for (std::size_t morph = 0; morph < morphs.size(); ++morph)
            {
                mixed.morphs[morph] += weight * morphs[morph];
            }
        }
    }
    for (Mixed& mixed : scratch.mixed)
    {
        if (mixed.entity == entt::null || std::ranges::find(mixed.moved, true) == mixed.moved.end())
        {
            continue;
        }
        const float scale = 1.0F / mixed.weight;
        for (float& morph : mixed.morphs)
        {
            morph *= scale;
        }
        out.push_back(
            {.entity = mixed.entity,
             .local = {.position = {mixed.position.x * scale, mixed.position.y * scale, mixed.position.z * scale},
                       .rotation = Math::normalize(
                           Math::Quat{mixed.rotation.x, mixed.rotation.y, mixed.rotation.z, mixed.rotation.w}),
                       .scale = {mixed.scale.x * scale, mixed.scale.y * scale, mixed.scale.z * scale}},
             .morphs = std::move(mixed.morphs),
             .moved = mixed.moved});
    }
}

void AnimationSystem::apply(std::vector<Posed>& posed)
{
    Scene::Scene::Registry& registry = m_scene.registry();
    for (Posed& pose : posed)
    {
        const auto moved = [&pose](Assets::AnimationPath path)
        {
            return pose.moved[static_cast<std::size_t>(path)];
        };
        if (moved(Assets::AnimationPath::Weights))
        {
            if (auto* skinned = registry.try_get<SkinnedMesh>(pose.entity))
            {
                skinned->weights = std::move(pose.morphs);
            }
        }
        if (!(moved(Assets::AnimationPath::Translation) || moved(Assets::AnimationPath::Rotation) ||
              moved(Assets::AnimationPath::Scale)))
        {
            continue;
        }
        // A script or the Inspector may have taken the joint's transform away.
        if (const auto* placed = registry.try_get<Scene::LocalTransform>(pose.entity))
        {
            Math::Transform local = placed->value;
            local.position = moved(Assets::AnimationPath::Translation) ? pose.local.position : local.position;
            local.rotation = moved(Assets::AnimationPath::Rotation) ? pose.local.rotation : local.rotation;
            local.scale = moved(Assets::AnimationPath::Scale) ? pose.local.scale : local.scale;
            m_hierarchy.setLocal(pose.entity, local);
        }
    }
}

void AnimationSystem::play(entt::entity entity, AssetId animation, const PlayOptions& options)
{
    auto& animator = m_scene.registry().get<Animator>(entity);
    State& state = m_states[entity];
    const std::shared_ptr<const Clip> clip = m_library.clip(animation);
    if (!animator.animation.isValid())
    {
        state.blendSpeed = animator.speed;
    }
    const bool again = animator.animation == animation && animator.playing && !options.restart;
    if (!again)
    {
        animator.animation = animation;
        animator.time = options.speed < 0.0F && clip != nullptr ? clip->duration : 0.0F;
        animator.playing = true;
        state.restart = true;
    }
    animator.loop = options.loop;
    animator.speed = options.speed;
    animator.fade = options.fade.value_or(animator.fade);
    animator.returnToBlend = options.returnToBlend;
}

void AnimationSystem::stop(entt::entity entity, std::optional<float> fade)
{
    auto& animator = m_scene.registry().get<Animator>(entity);
    animator.fade = fade.value_or(animator.fade);
    if (!m_scene.registry().all_of<AnimationBlend>(entity))
    {
        animator.playing = false;
        return;
    }
    if (animator.animation.isValid())
    {
        animator.animation = {};
        animator.playing = true;
        animator.loop = true;
        animator.speed = m_states[entity].blendSpeed;
    }
}

std::shared_ptr<const Rig> AnimationSystem::rigOf(entt::entity entity) const
{
    const Scene::Scene::Registry& registry = m_scene.registry();
    if (const auto* animator = registry.try_get<Animator>(entity))
    {
        if (const std::shared_ptr<const Clip> clip = m_library.clip(animator->animation))
        {
            return clip->rig;
        }
    }
    if (const auto* blend = registry.try_get<AnimationBlend>(entity))
    {
        for (const AssetId animation : blend->animations)
        {
            if (const std::shared_ptr<const Clip> clip = m_library.clip(animation))
            {
                return clip->rig;
            }
        }
    }
    const auto state = m_states.find(entity);
    return state != m_states.end() ? state->second.lastRig : nullptr;
}

void AnimationSystem::setPreview(entt::entity entity, AssetId animation, float time)
{
    const Scene::Scene::Registry& registry = m_scene.registry();
    if (m_previewRoot != entity && m_previewRoot != entt::null && registry.valid(m_previewRoot) &&
        registry.all_of<Scene::LocalTransform>(m_previewRoot))
    {
        m_hierarchy.markDirty(m_previewRoot); // the next update puts everything below it back
    }
    m_previewRoot = entity;
    m_previewAnimation = animation;
    m_previewTime = time;
    m_previewWeights.clear();
}

void AnimationSystem::applyPreview()
{
    if (m_previewRoot == entt::null)
    {
        return;
    }
    using namespace DirectX;
    Scene::Scene::Registry& registry = m_scene.registry();
    const std::shared_ptr<const Clip> clip = m_library.clip(m_previewAnimation);
    if (!registry.valid(m_previewRoot) || !registry.all_of<Scene::WorldTransform>(m_previewRoot))
    {
        m_previewRoot = entt::null;
        return;
    }
    if (clip == nullptr)
    {
        return; // its model isn't loaded yet
    }
    std::unordered_map<entt::entity, Math::Transform> locals;
    const Binding& binding = bind(clip->rig, m_previewRoot);
    m_previewWeights.clear();
    for (const Assets::ImportedChannel& channel : clip->channels)
    {
        const entt::entity entity = binding.entities[static_cast<std::size_t>(channel.node)];
        if (entity == entt::null)
        {
            continue;
        }
        if (channel.path == Assets::AnimationPath::Weights)
        {
            Assets::sampleWeights(channel, m_previewTime, m_previewWeights[entity]);
        }
        else if (const auto* placed = registry.try_get<Scene::LocalTransform>(entity))
        {
            Assets::applyChannel(channel, m_previewTime, locals.try_emplace(entity, placed->value).first->second);
        }
    }
    // Everything below the root, not only the model's nodes: a sword in its hand moves too.
    listChildren();
    std::vector<entt::entity> open{m_previewRoot};
    while (!open.empty())
    {
        const entt::entity parent = open.back();
        open.pop_back();
        const XMMATRIX parentWorld = XMLoadFloat4x4(&registry.get<Scene::WorldTransform>(parent).matrix);
        for (entt::entity child = firstChild(parent); child != entt::null;
             child = m_nextSibling[entt::to_entity(child)])
        {
            if (!registry.all_of<Scene::WorldTransform>(child))
            {
                continue;
            }
            const auto moved = locals.find(child);
            const Math::Transform& local =
                moved != locals.end() ? moved->second : registry.get<Scene::LocalTransform>(child).value;
            XMStoreFloat4x4(&registry.get<Scene::WorldTransform>(child).matrix,
                            XMMatrixMultiply(Math::toMatrix(local), parentWorld));
            open.push_back(child);
        }
    }
}

std::span<const float> AnimationSystem::weightsOf(entt::entity entity, const SkinnedMesh& skinned) const
{
    const auto preview = m_previewWeights.find(entity);
    return preview != m_previewWeights.end() ? std::span<const float>{preview->second}
                                             : std::span<const float>{skinned.weights};
}

void AnimationSystem::jointMatrices(const SkinnedMesh& skinned, const std::shared_ptr<const Rig>& rig,
                                    std::vector<Math::Mat4>& out)
{
    using namespace DirectX;
    out.clear();
    if (rig == nullptr || skinned.skin < 0 || static_cast<std::size_t>(skinned.skin) >= rig->skins.size())
    {
        return;
    }
    const Scene::Scene::Registry& registry = m_scene.registry();
    const bool rooted = skinned.root != entt::null && registry.valid(skinned.root);
    const Binding& binding = bind(rig, rooted ? skinned.root : entt::entity{entt::null});
    const auto worldOf = [&registry](entt::entity entity, FXMMATRIX fallback)
    {
        const auto* world =
            entity != entt::null && registry.valid(entity) ? registry.try_get<Scene::WorldTransform>(entity) : nullptr;
        return world != nullptr ? XMLoadFloat4x4(&world->matrix) : fallback;
    };
    const XMMATRIX root = worldOf(binding.root, XMMatrixIdentity());
    const auto parentWorld = [&](std::size_t node)
    {
        const std::int32_t parent = rig->nodes[node].parent;
        return parent < 0 ? root : XMLoadFloat4x4(&m_nodeWorlds[static_cast<std::size_t>(parent)]);
    };
    // Parents come first, so a node without an entity can hang at rest under its parent.
    m_nodeWorlds.resize(rig->nodes.size());
    for (std::size_t node = 0; node < rig->nodes.size(); ++node)
    {
        const entt::entity entity = binding.entities[node];
        const XMMATRIX world = entity != entt::null
                                   ? worldOf(entity, root)
                                   : XMMatrixMultiply(Math::toMatrix(rig->nodes[node].rest), parentWorld(node));
        XMStoreFloat4x4(&m_nodeWorlds[node], world);
    }
    const Assets::ImportedSkin& skin = rig->skins[static_cast<std::size_t>(skinned.skin)];
    out.resize(skin.joints.size());
    for (std::size_t joint = 0; joint < skin.joints.size(); ++joint)
    {
        const std::int32_t node = skin.joints[joint];
        // A joint outside the model's scene: the vertices it holds stay where they were modelled.
        const XMMATRIX matrix = node < 0
                                    ? root
                                    : XMMatrixMultiply(XMLoadFloat4x4(&skin.inverseBinds[joint]),
                                                       XMLoadFloat4x4(&m_nodeWorlds[static_cast<std::size_t>(node)]));
        XMStoreFloat4x4(&out[joint], matrix);
    }
}

const AnimationSystem::Binding& AnimationSystem::bind(const std::shared_ptr<const Rig>& rig, entt::entity root)
{
    std::vector<Binding>& bindings = m_bindings[root];
    auto found = std::ranges::find(bindings, rig, &Binding::rig);
    if (found == bindings.end())
    {
        // Rigs only this holds are from models that were loaded again.
        std::erase_if(bindings, [](const Binding& binding) { return binding.rig.use_count() == 1; });
        bindings.push_back({.rig = rig, .root = root, .entities = {}, .parents = {}});
        found = bindings.end() - 1;
    }
    // Nothing below any entity changed since: as good as it was.
    if (found->version != m_hierarchy.structureVersion())
    {
        if (!isCurrent(*found))
        {
            findEntities(*found);
        }
        found->version = m_hierarchy.structureVersion();
    }
    return *found;
}

bool AnimationSystem::isCurrent(const Binding& binding) const
{
    const Scene::Scene::Registry& registry = m_scene.registry();
    if (binding.entities.size() != binding.rig->nodes.size() || !binding.complete)
    {
        return false;
    }
    for (std::size_t i = 0; i < binding.entities.size(); ++i)
    {
        const entt::entity entity = binding.entities[i];
        if (entity != entt::null && (!registry.valid(entity) || parentOf(registry, entity) != binding.parents[i]))
        {
            return false;
        }
    }
    return true;
}

void AnimationSystem::listChildren()
{
    if (m_childrenVersion == m_hierarchy.structureVersion())
    {
        return;
    }
    MEOW2_PROFILE_ZONE_NAMED("List children");
    m_childrenVersion = m_hierarchy.structureVersion();
    m_firstChild.assign(m_firstChild.size(), entt::null);
    m_firstRoot = entt::null;
    const auto grow = [](std::vector<entt::entity>& list, std::size_t index)
    {
        if (index >= list.size())
        {
            list.resize(std::max(index + 1, list.size() * 2), entt::null);
        }
    };
    const Scene::Scene::Registry& registry = m_scene.registry();
    for (const auto [entity, local] : registry.view<Scene::LocalTransform>().each())
    {
        const entt::entity parent = parentOf(registry, entity);
        const std::size_t index = entt::to_entity(entity);
        grow(m_nextSibling, index);
        if (parent == entt::null)
        {
            m_nextSibling[index] = m_firstRoot;
            m_firstRoot = entity;
            continue;
        }
        const std::size_t parentIndex = entt::to_entity(parent);
        grow(m_firstChild, parentIndex);
        m_nextSibling[index] = m_firstChild[parentIndex];
        m_firstChild[parentIndex] = entity;
    }
}

entt::entity AnimationSystem::firstChild(entt::entity parent) const
{
    if (parent == entt::null)
    {
        return m_firstRoot;
    }
    const std::size_t index = entt::to_entity(parent);
    return index < m_firstChild.size() ? m_firstChild[index] : entt::entity{entt::null};
}

void AnimationSystem::findEntities(Binding& binding)
{
    const Scene::Scene::Registry& registry = m_scene.registry();
    const Rig& rig = *binding.rig;
    listChildren();
    // Children in the order they were made (IDs sort by time), as loading a scene also orders them: so of two children
    // with one name, the first is the model's first.
    const auto order = [this](entt::entity a, entt::entity b)
    {
        const EntityId idA = m_scene.idOf(a);
        const EntityId idB = m_scene.idOf(b);
        return idA != idB ? idA < idB : entt::to_integral(a) < entt::to_integral(b);
    };
    binding.entities.assign(rig.nodes.size(), entt::null);
    binding.parents.assign(rig.nodes.size(), entt::null);
    binding.complete = true;
    for (std::size_t node = 0; node < rig.nodes.size(); ++node)
    {
        const std::int32_t parentNode = rig.nodes[node].parent;
        const entt::entity parent =
            parentNode < 0 ? binding.root : binding.entities[static_cast<std::size_t>(parentNode)];
        entt::entity match = entt::null;
        if (parentNode < 0 || parent != entt::null)
        {
            // The first one with the name that no earlier node took.
            for (entt::entity child = firstChild(parent); child != entt::null;
                 child = m_nextSibling[entt::to_entity(child)])
            {
                if (nameOf(registry, child) == rig.nodes[node].name && (match == entt::null || order(child, match)) &&
                    std::ranges::find(binding.entities, child) == binding.entities.end())
                {
                    match = child;
                }
            }
        }
        binding.entities[node] = match;
        binding.parents[node] = parent;
        binding.complete = binding.complete && match != entt::null;
    }
}

void AnimationSystem::forgetGone()
{
    const Scene::Scene::Registry& registry = m_scene.registry();
    std::erase_if(m_states, [&registry](const auto& entry) { return !registry.valid(entry.first); });
    std::erase_if(m_bindings,
                  [&registry](const auto& entry) { return entry.first != entt::null && !registry.valid(entry.first); });
}

void addModelAnimation(Scene::Scene& scene, const Assets::ImportedModel& model, std::span<const entt::entity> entities,
                       entt::entity root, std::span<const AssetId> animationIds)
{
    MEOW2_ASSERT(entities.size() == model.nodes.size(), "One entity per node");
    scene.registerComponent<Animator>();
    scene.registerComponent<AnimationBlend>();
    scene.registerComponent<SkinnedMesh>();
    for (std::size_t i = 0; i < entities.size(); ++i)
    {
        const Assets::ImportedNode& node = model.nodes[i];
        if (node.skin >= 0 || !node.weights.empty())
        {
            scene.registry().emplace<SkinnedMesh>(
                entities[i], SkinnedMesh{.root = root, .skin = node.skin, .weights = node.weights});
        }
    }
    if (root != entt::null && !animationIds.empty())
    {
        scene.registry().emplace<Animator>(root, Animator{.animation = animationIds.front()});
    }
}
} // namespace Meow2::Animation
