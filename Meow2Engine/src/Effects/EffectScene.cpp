/// @file
/// @brief EffectScene (EffectScene.h).

#include <Meow2/Core/Profiling/Profile.h>
#include <Meow2/Effects/EffectScene.h>
#include <Meow2/Math/Random.h>
#include <Meow2/Scene/Environment.h>
#include <Meow2/Scene/TransformHierarchy.h>

#include <DirectXMath.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <iterator>
#include <utility>

namespace Meow2::Effects
{
namespace
{
using namespace DirectX;

constexpr float c_gravity = 9.81F;
constexpr std::int32_t c_mostParticles = 100'000;
constexpr float c_longestLife = 60.0F;
constexpr std::size_t c_mostTrailPoints = 1024; ///< Per strip; the oldest go first.
constexpr std::size_t c_arcSegments = 32; ///< Of a beam that strays; a power of two (it's halved again and again).
constexpr double c_previewPause = 0.75;   ///< Seconds between the shows of a selected effect that doesn't loop.

/// @brief A setting a file, a script or an agent may have made nonsense of.
float inRange(float value, float least, float most)
{
    return std::isfinite(value) ? std::clamp(value, least, most) : least;
}

Math::Color inRange(const Math::Color& color, float brightness)
{
    constexpr float c_brightest = 60'000.0F; // what a half float holds
    const auto channel = [brightness](float value)
    {
        return inRange(value * brightness, 0.0F, c_brightest);
    };
    return {channel(color.r), channel(color.g), channel(color.b), inRange(color.a, 0.0F, 1.0F)};
}

/// @brief The settings with every number usable; the brightness is multiplied into the colours.
ParticleEmitter cleaned(const ParticleEmitter& from)
{
    constexpr float c_far = 1.0e5F;
    ParticleEmitter to = from;
    to.duration = inRange(from.duration, 0.01F, 3600.0F);
    to.rate = inRange(from.rate, 0.0F, 1.0e6F);
    to.ratePerMetre = inRange(from.ratePerMetre, 0.0F, 1.0e4F);
    to.maxParticles = std::clamp(from.maxParticles, 1, c_mostParticles);
    to.burst = std::clamp(from.burst, 0, to.maxParticles);
    to.radius = inRange(from.radius, 0.0F, c_far);
    to.coneAngle = inRange(from.coneAngle, 0.0F, 90.0F);
    to.boxSize = {inRange(from.boxSize.x, 0.0F, c_far), inRange(from.boxSize.y, 0.0F, c_far),
                  inRange(from.boxSize.z, 0.0F, c_far)};
    to.lifetimeMin = inRange(from.lifetimeMin, 0.01F, c_longestLife);
    to.lifetimeMax = inRange(from.lifetimeMax, to.lifetimeMin, c_longestLife);
    to.speedMin = inRange(from.speedMin, -c_far, c_far);
    to.speedMax = inRange(from.speedMax, to.speedMin, c_far);
    to.inheritVelocity = inRange(from.inheritVelocity, -10.0F, 10.0F);
    to.gravity = std::isfinite(from.gravity) ? std::clamp(from.gravity, -100.0F, 100.0F) : 0.0F;
    to.drag = inRange(from.drag, 0.0F, 1000.0F);
    to.turbulence = inRange(from.turbulence, 0.0F, c_far);
    to.turbulenceSize = inRange(from.turbulenceSize, 0.001F, c_far);
    to.sizeStart = inRange(from.sizeStart, 0.0F, c_far);
    to.sizeEnd = inRange(from.sizeEnd, 0.0F, c_far);
    to.sizeVariation = inRange(from.sizeVariation, 0.0F, 1.0F);
    to.brightness = 1.0F;
    const float brightness = inRange(from.brightness, 0.0F, c_far);
    to.colorStart = inRange(from.colorStart, brightness);
    to.colorEnd = inRange(from.colorEnd, brightness);
    to.fadeIn = inRange(from.fadeIn, 0.0F, 1.0F);
    to.spin = inRange(from.spin, 0.0F, 36'000.0F);
    to.stretch = inRange(from.stretch, 0.0F, 100.0F);
    to.cloudiness = inRange(from.cloudiness, 0.0F, 1.0F);
    to.columns = std::clamp(from.columns, 1, 256);
    to.rows = std::clamp(from.rows, 1, 256);
    to.softness = inRange(from.softness, 0.0F, c_far);
    return to;
}

Trail cleaned(const Trail& from)
{
    Trail to = from;
    to.duration = inRange(from.duration, 0.01F, 60.0F);
    to.widthStart = inRange(from.widthStart, 0.0F, 1.0e5F);
    to.widthEnd = inRange(from.widthEnd, 0.0F, 1.0e5F);
    const float brightness = inRange(from.brightness, 0.0F, 1.0e5F);
    to.colorStart = inRange(from.colorStart, brightness);
    to.colorEnd = inRange(from.colorEnd, brightness);
    to.minDistance = inRange(from.minDistance, 0.001F, 1.0e5F);
    to.textureLength = inRange(from.textureLength, 0.0F, 1.0e5F);
    to.softness = inRange(from.softness, 0.0F, 1.0e5F);
    return to;
}

bool isFinite(const Math::Mat4& matrix)
{
    const float* values = &matrix._11;
    return std::all_of(values, values + 16, [](float value) { return std::isfinite(value); });
}

Math::Vec3 positionOf(const Math::Mat4& matrix)
{
    return {matrix._41, matrix._42, matrix._43};
}

/// @brief One number for a scale that may differ per axis: its average.
float scaleOf(const Math::Mat4& matrix)
{
    const auto length = [](float x, float y, float z)
    {
        return std::sqrt(x * x + y * y + z * z);
    };
    return (length(matrix._11, matrix._12, matrix._13) + length(matrix._21, matrix._22, matrix._23) +
            length(matrix._31, matrix._32, matrix._33)) /
           3.0F;
}

float distance(const Math::Vec3& a, const Math::Vec3& b)
{
    return XMVectorGetX(XMVector3Length(XMVectorSubtract(XMLoadFloat3(&a), XMLoadFloat3(&b))));
}

Math::Vec3 mix(const Math::Vec3& a, const Math::Vec3& b, float t)
{
    return {std::lerp(a.x, b.x, t), std::lerp(a.y, b.y, t), std::lerp(a.z, b.z, t)};
}

Math::Color mix(const Math::Color& a, const Math::Color& b, float t)
{
    return {std::lerp(a.r, b.r, t), std::lerp(a.g, b.g, t), std::lerp(a.b, b.b, t), std::lerp(a.a, b.a, t)};
}

/// @brief The way a ribbon runs at each of its points: from the one before to the one after.
void setTangents(std::span<RibbonPoint> points)
{
    for (std::size_t i = 0; i < points.size(); ++i)
    {
        const Math::Vec3& from = points[i > 0 ? i - 1 : 0].position;
        const Math::Vec3& to = points[std::min(i + 1, points.size() - 1)].position;
        const XMVECTOR way = XMVectorSubtract(XMLoadFloat3(&to), XMLoadFloat3(&from));
        if (XMVectorGetX(XMVector3LengthSq(way)) > 0.0F)
        {
            XMStoreFloat3(&points[i].tangent, XMVector3Normalize(way));
        }
        else
        {
            points[i].tangent = {0.0F, 1.0F, 0.0F}; // both in one place: any way will do
        }
    }
}

/// @brief Where an entity is; null if it isn't placed yet or its transform is broken. Looked up rather than viewed with
///        the component: EnTT views several types only with an allocator that can be made from nothing.
const Math::Mat4* placeOf(const Scene::Scene::Registry& registry, entt::entity entity)
{
    const auto* world = registry.try_get<Scene::WorldTransform>(entity);
    return world != nullptr && isFinite(world->matrix) ? &world->matrix : nullptr;
}

bool isUnder(const Scene::Scene::Registry& registry, entt::entity entity, std::span<const entt::entity> roots)
{
    for (entt::entity at = entity; at != entt::null && registry.valid(at);)
    {
        if (std::ranges::find(roots, at) != roots.end())
        {
            return true;
        }
        const auto* parent = registry.try_get<Scene::Parent>(at);
        at = parent != nullptr ? parent->entity : entt::null;
    }
    return false;
}

/// @brief Calls `visit(entity, component)` for a component of an entity and of those under it.
/// @return Whether there was any.
template <class Component, class Registry, class Visit>
bool forEachUnder(Registry& registry, entt::entity entity, const Visit& visit)
{
    bool any = false;
    const std::array roots{entity};
    for (auto [each, component] : registry.template view<Component>().each())
    {
        if (isUnder(registry, each, roots))
        {
            visit(each, component);
            any = true;
        }
    }
    return any;
}
} // namespace

void EffectScene::clear()
{
    m_emitters.clear();
    m_trails.clear();
    m_beams.clear();
    m_finished.clear();
    m_frame = {};
}

void EffectScene::update(Scene::Scene& scene, const EffectUpdate& update)
{
    MEOW2_PROFILE_ZONE_NAMED("Effects");
    m_frame.emitters.clear();
    m_frame.ribbons.clear();
    m_frame.points.clear();
    m_finished.clear();
    EffectUpdate clean = update;
    clean.seconds = inRange(update.seconds, 0.0F, 1.0F);
    updateEmitters(scene, clean);
    updateTrails(scene, clean);
    updateBeams(scene, clean);
    if (clean.playing)
    {
        findFinished(scene);
    }
}

void EffectScene::updateEmitters(Scene::Scene& scene, const EffectUpdate& update)
{
    auto& registry = scene.registry();
    const bool twoD = Scene::is2D(scene);
    for (auto& [entity, state] : m_emitters)
    {
        state.seen = false;
    }
    for (auto [entity, emitter] : registry.view<ParticleEmitter>().each())
    {
        const Math::Mat4* world = placeOf(registry, entity);
        if (world == nullptr)
        {
            continue;
        }
        EmitterState& state = m_emitters[entity];
        if (state.key == 0)
        {
            state.key = m_nextKey++;
        }
        state.seen = true;
        // While editing, a one-off effect shows only when it's what's being worked on.
        const bool on =
            emitter.playing && (update.playing || emitter.loop || isUnder(registry, entity, update.selected));
        advance(state, cleaned(emitter), *world, on, update.playing, twoD, static_cast<double>(update.seconds));
        if (update.playing && state.ended && emitter.playing)
        {
            emitter.playing = false; // over, as an Animator's is; scripts and the Inspector see it
            state.wasOn = false;
        }
    }
    for (auto it = m_emitters.begin(); it != m_emitters.end();)
    {
        EmitterState& state = it->second;
        if (!state.seen)
        {
            if (update.playing && state.placed)
            {
                state.requested = 0;
                advance(state, state.last.settings, state.last.now, false, true, state.last.twoD,
                        static_cast<double>(update.seconds));
            }
            if (!update.playing || state.firstAlive == state.spawned)
            {
                it = m_emitters.erase(it);
                continue;
            }
        }
        if (state.spawned > state.firstAlive)
        {
            m_frame.emitters.push_back(state.last);
        }
        ++it;
    }
    // In the order they were made, not the map's, so every run draws the same picture.
    std::ranges::sort(m_frame.emitters, {}, &ParticleBatch::key);
}

void EffectScene::advance(EmitterState& state, const ParticleEmitter& settings, const Math::Mat4& now, bool on,
                          bool playing, bool twoD, double seconds)
{
    if (on && (state.restart || !state.wasOn))
    {
        state.started = true;
        state.ended = false;
        state.cycle = 0.0;
        state.owed = 0.0;
        state.placed = false; // from where it is now, not on the way from where it was last on
    }
    if (!on)
    {
        state.started = false;
        state.ended = false;
    }
    const bool fresh = on && (state.restart || !state.wasOn);
    state.restart = false;
    state.wasOn = on;
    if (!state.placed)
    {
        state.before = now;
        state.placed = true;
    }
    state.time += seconds;

    const Math::Vec3 from = positionOf(state.before);
    const Math::Vec3 to = positionOf(now);
    const float moved = distance(from, to);
    std::uint64_t steady = 0;
    std::uint64_t burst = state.requested;
    state.requested = 0;
    if (fresh)
    {
        burst += static_cast<std::uint64_t>(settings.burst);
    }
    if (state.started && !state.ended)
    {
        double making = seconds; // how much of this step particles are made in
        state.cycle += seconds;
        if (state.cycle >= static_cast<double>(settings.duration))
        {
            if (settings.loop)
            {
                const double cycles = std::floor(state.cycle / static_cast<double>(settings.duration));
                state.cycle -= cycles * static_cast<double>(settings.duration);
                burst += static_cast<std::uint64_t>(cycles) * static_cast<std::uint64_t>(settings.burst);
            }
            else
            {
                making = std::max(0.0, seconds - (state.cycle - static_cast<double>(settings.duration)));
                state.ended = true;
            }
        }
        state.owed += making * static_cast<double>(settings.rate);
        state.owed += seconds > 0.0
                          ? static_cast<double>(moved) * static_cast<double>(settings.ratePerMetre) * making / seconds
                          : 0.0;
        const double whole = std::floor(state.owed);
        state.owed -= whole;
        steady = static_cast<std::uint64_t>(whole);
    }
    else if (state.ended)
    {
        // Selected in the editor and over: shown again after everything is gone and a pause.
        state.cycle += seconds;
        if (!playing && state.firstAlive == state.spawned &&
            state.cycle > static_cast<double>(settings.duration + settings.lifetimeMax) + c_previewPause)
        {
            state.wasOn = false;
        }
    }
    const auto most = static_cast<std::uint64_t>(settings.maxParticles);
    burst = std::min(burst, most);
    steady = std::min(steady, most);
    const std::uint64_t added = steady + burst;
    state.spawned += added;
    if (added > 0)
    {
        state.expiries.push_back(
            {.time = state.time + static_cast<double>(settings.lifetimeMax), .spawned = state.spawned});
    }
    while (!state.expiries.empty() && state.expiries.front().time <= state.time)
    {
        state.firstAlive = state.expiries.front().spawned;
        state.expiries.pop_front();
    }
    if (state.spawned - state.firstAlive > most)
    {
        state.firstAlive = state.spawned - most;
    }

    // Gravity pulls along the world's −Y; particles that move with the entity live in its space.
    Math::Vec3 gravity{0.0F, -c_gravity * settings.gravity, 0.0F};
    Math::Vec3 inherited{};
    if (!settings.worldSpace)
    {
        XMVECTOR determinant;
        const XMMATRIX inverse = XMMatrixInverse(&determinant, XMLoadFloat4x4(&now));
        const float size = XMVectorGetX(determinant);
        if (std::isfinite(size) && size != 0.0F)
        {
            XMStoreFloat3(&gravity, XMVector3TransformNormal(XMLoadFloat3(&gravity), inverse));
        }
    }
    else if (seconds > 0.0)
    {
        const float perSecond = settings.inheritVelocity / static_cast<float>(seconds);
        inherited = {(to.x - from.x) * perSecond, (to.y - from.y) * perSecond, (to.z - from.z) * perSecond};
    }
    state.last = ParticleBatch{.key = state.key,
                               .spawned = state.spawned,
                               .firstAlive = state.firstAlive,
                               .added = static_cast<std::uint32_t>(added),
                               .burst = static_cast<std::uint32_t>(burst),
                               .time = state.time,
                               .now = now,
                               .before = state.before,
                               .inherited = inherited,
                               .gravity = gravity,
                               .sizeScale = scaleOf(now),
                               .twoD = twoD,
                               .texture = 0,
                               .settings = settings};
    if (seconds > 0.0)
    {
        state.before = now;
    }
}

void EffectScene::updateTrails(Scene::Scene& scene, const EffectUpdate& update)
{
    for (auto& [entity, state] : m_trails)
    {
        state.seen = false;
    }
    const auto expire = [](TrailState& state)
    {
        for (std::deque<TrailPoint>& strip : state.strips)
        {
            // A point goes once the next one is too old as well: until then the end slides along between them.
            while (strip.size() > 1 && state.time - strip[1].time >= static_cast<double>(state.settings.duration))
            {
                strip.pop_front();
            }
            if (strip.size() > c_mostTrailPoints)
            {
                strip.erase(strip.begin(),
                            strip.begin() + static_cast<std::ptrdiff_t>(strip.size() - c_mostTrailPoints));
            }
        }
        const auto over = [&state](const std::deque<TrailPoint>& strip)
        {
            return state.time - strip.back().time >= static_cast<double>(state.settings.duration);
        };
        const auto last = state.growing ? std::prev(state.strips.end()) : state.strips.end();
        state.strips.erase(std::remove_if(state.strips.begin(), last, over), last);
    };
    for (auto [entity, trail] : scene.registry().view<const Trail>().each())
    {
        const Math::Mat4* world = placeOf(scene.registry(), entity);
        if (world == nullptr)
        {
            continue;
        }
        TrailState& state = m_trails[entity];
        state.seen = true;
        state.time += static_cast<double>(update.seconds);
        state.settings = cleaned(trail);
        state.scale = scaleOf(*world);
        if (state.restart || !trail.emitting)
        {
            state.growing = false;
        }
        state.restart = false;
        const Math::Vec3 at = positionOf(*world);
        if (trail.emitting)
        {
            if (!state.growing)
            {
                state.strips.push_back({TrailPoint{.position = at, .time = state.time, .distance = 0.0}});
                state.growing = true;
            }
            // The last point follows the entity; it's left behind once it's far enough from the one before.
            std::deque<TrailPoint>& strip = state.strips.back();
            const auto follow = [&](const TrailPoint& before)
            {
                return TrailPoint{.position = at,
                                  .time = state.time,
                                  .distance = before.distance + static_cast<double>(distance(before.position, at))};
            };
            const bool moved = distance(strip.back().position, at) > 0.0F;
            if (strip.size() < 2)
            {
                if (moved)
                {
                    strip.push_back(follow(strip.back()));
                }
                else
                {
                    strip.back().time = state.time;
                }
            }
            else if (moved) // standing still, all of it ages and fades
            {
                const TrailPoint& before = strip[strip.size() - 2];
                if (distance(before.position, strip.back().position) >= state.settings.minDistance)
                {
                    strip.push_back(follow(strip.back()));
                }
                else
                {
                    strip.back() = follow(before);
                }
            }
        }
        expire(state);
        addTrail(state);
    }
    for (auto it = m_trails.begin(); it != m_trails.end();)
    {
        TrailState& state = it->second;
        if (!state.seen)
        {
            state.growing = false;
            state.time += static_cast<double>(update.seconds);
            expire(state);
            if (!update.playing || state.strips.empty())
            {
                it = m_trails.erase(it);
                continue;
            }
            addTrail(state);
        }
        ++it;
    }
}

void EffectScene::addTrail(const TrailState& state)
{
    const Trail& settings = state.settings;
    for (const std::deque<TrailPoint>& strip : state.strips)
    {
        if (strip.size() < 2)
        {
            continue;
        }
        const auto first = static_cast<std::uint32_t>(m_frame.points.size());
        const double head = strip.back().distance;
        for (std::size_t i = strip.size(); i-- > 0;)
        {
            TrailPoint point = strip[i];
            double age = state.time - point.time;
            if (i == 0 && age > static_cast<double>(settings.duration))
            {
                // The far end: where the entity was exactly `duration` ago.
                const double span = strip[1].time - point.time;
                const auto part =
                    static_cast<float>(span > 0.0 ? (age - static_cast<double>(settings.duration)) / span : 1.0);
                point.position = mix(point.position, strip[1].position, std::min(part, 1.0F));
                point.distance = std::lerp(point.distance, strip[1].distance, static_cast<double>(part));
                age = static_cast<double>(settings.duration);
            }
            const auto t = static_cast<float>(std::clamp(age / static_cast<double>(settings.duration), 0.0, 1.0));
            m_frame.points.push_back({.position = point.position,
                                      .width = std::lerp(settings.widthStart, settings.widthEnd, t) * state.scale,
                                      .tangent = {},
                                      .along = settings.textureLength > 0.0F
                                                   ? static_cast<float>((head - point.distance) /
                                                                        static_cast<double>(settings.textureLength))
                                                   : t,
                                      .color = mix(settings.colorStart, settings.colorEnd, t)});
        }
        setTangents(std::span{m_frame.points}.subspan(first));
        m_frame.ribbons.push_back({.firstPoint = first,
                                   .pointCount = static_cast<std::uint32_t>(strip.size()),
                                   .blend = settings.blend,
                                   .softness = settings.softness,
                                   .textureId = settings.texture,
                                   .texture = 0});
    }
}

void EffectScene::updateBeams(Scene::Scene& scene, const EffectUpdate& update)
{
    const auto& registry = scene.registry();
    const bool twoD = Scene::is2D(scene);
    for (auto& [entity, state] : m_beams)
    {
        state.seen = false;
    }
    for (auto [entity, beam] : registry.view<const Beam>().each())
    {
        const Math::Mat4* world = placeOf(registry, entity);
        BeamState& state = m_beams[entity];
        if (state.seed == 0)
        {
            state.seed = m_nextKey++;
        }
        state.seen = true;
        state.time += static_cast<double>(update.seconds);
        if (!beam.on || world == nullptr)
        {
            continue;
        }
        const Math::Mat4& at = *world;
        const Math::Vec3 start = positionOf(at);
        const float length = inRange(beam.length, 0.0F, 1.0e6F);
        Math::Vec3 end =
            twoD ? Math::Vec3{start.x + at._21 * length, start.y + at._22 * length, start.z}
                 : Math::Vec3{start.x + at._31 * length, start.y + at._32 * length, start.z + at._33 * length};
        if (beam.target != entt::null && registry.valid(beam.target))
        {
            const auto* target = registry.try_get<Scene::WorldTransform>(beam.target);
            if (target != nullptr && isFinite(target->matrix))
            {
                end = positionOf(target->matrix);
            }
        }
        const float reach = distance(start, end);
        if (!(reach > 0.0F) || !std::isfinite(reach))
        {
            continue;
        }
        // How far each point strays: halves the line again and again, each middle a little off its ends' own middle, so
        // it's jagged at every size, as lightning is.
        std::array<Math::Vec2, c_arcSegments + 1> stray{};
        const float jitter = inRange(beam.jitter, 0.0F, 1.0e5F);
        const std::size_t segments = jitter > 0.0F ? c_arcSegments : 1;
        if (jitter > 0.0F)
        {
            const double path = std::floor(state.time * static_cast<double>(inRange(beam.jitterRate, 0.0F, 1000.0F)));
            Math::Random random{state.seed, static_cast<std::uint64_t>(path)};
            float off = jitter;
            for (std::size_t half = c_arcSegments / 2; half > 0; half /= 2)
            {
                for (std::size_t i = half; i < c_arcSegments; i += half * 2)
                {
                    const Math::Vec2& a = stray[i - half];
                    const Math::Vec2& b = stray[i + half];
                    const float x = random.nextFloat() * 2.0F - 1.0F;
                    const float y = random.nextFloat() * 2.0F - 1.0F;
                    stray[i] = {(a.x + b.x) * 0.5F + x * off, (a.y + b.y) * 0.5F + y * off};
                }
                off *= 0.5F;
            }
        }
        const XMVECTOR way = XMVector3Normalize(XMVectorSubtract(XMLoadFloat3(&end), XMLoadFloat3(&start)));
        // Two ways across it; in 2D the second leaves the plane, so it isn't used.
        const XMVECTOR other = twoD                                 ? XMVectorSet(0.0F, 0.0F, 1.0F, 0.0F)
                               : std::abs(XMVectorGetY(way)) < 0.9F ? XMVectorSet(0.0F, 1.0F, 0.0F, 0.0F)
                                                                    : XMVectorSet(1.0F, 0.0F, 0.0F, 0.0F);
        const XMVECTOR across = XMVector3Normalize(XMVector3Cross(other, way));
        const XMVECTOR up = twoD ? XMVectorZero() : XMVector3Cross(way, across);
        const float brightness = inRange(beam.brightness, 0.0F, 1.0e5F);
        const Math::Color colorStart = inRange(beam.colorStart, brightness);
        const Math::Color colorEnd = inRange(beam.colorEnd, brightness);
        const float scale = scaleOf(at);
        const float widthStart = inRange(beam.widthStart, 0.0F, 1.0e5F) * scale;
        const float widthEnd = inRange(beam.widthEnd, 0.0F, 1.0e5F) * scale;
        const float repeat = inRange(beam.textureLength, 0.0F, 1.0e5F);
        const float repeats = repeat > 0.0F ? reach / repeat : 1.0F;
        // Only its fraction shows, and a small number keeps its precision however long the game runs.
        const double run = state.time * static_cast<double>(inRange(beam.scroll, -1000.0F, 1000.0F));
        const auto scrolled = static_cast<float>(run - std::floor(run));
        const auto first = static_cast<std::uint32_t>(m_frame.points.size());
        for (std::size_t i = 0; i <= segments; ++i)
        {
            const float t = static_cast<float>(i) / static_cast<float>(segments);
            const Math::Vec3 straight = mix(start, end, t);
            Math::Vec3 position;
            XMStoreFloat3(&position, XMVectorAdd(XMLoadFloat3(&straight), XMVectorAdd(XMVectorScale(across, stray[i].x),
                                                                                      XMVectorScale(up, stray[i].y))));
            m_frame.points.push_back({.position = position,
                                      .width = std::lerp(widthStart, widthEnd, t),
                                      .tangent = {},
                                      .along = t * repeats - scrolled,
                                      .color = mix(colorStart, colorEnd, t)});
        }
        setTangents(std::span{m_frame.points}.subspan(first));
        m_frame.ribbons.push_back({.firstPoint = first,
                                   .pointCount = static_cast<std::uint32_t>(segments + 1),
                                   .blend = beam.blend,
                                   .softness = inRange(beam.softness, 0.0F, 1.0e5F),
                                   .textureId = beam.texture,
                                   .texture = 0});
    }
    std::erase_if(m_beams, [](const auto& entry) { return !entry.second.seen; });
}

void EffectScene::findFinished(Scene::Scene& scene)
{
    const auto& registry = scene.registry();
    for (const auto [entity, emitter] : registry.view<const ParticleEmitter>().each())
    {
        if (!emitter.destroyWhenDone || emitter.playing || isPlaying(scene, entity))
        {
            continue;
        }
        const auto state = m_emitters.find(entity);
        // One that never played waits for a script to start it.
        if (state != m_emitters.end() && state->second.spawned > 0)
        {
            m_finished.push_back(entity);
        }
    }
}

bool EffectScene::play(Scene::Scene& scene, entt::entity entity)
{
    auto& registry = scene.registry();
    bool any = forEachUnder<ParticleEmitter>(registry, entity,
                                             [this](entt::entity each, ParticleEmitter& emitter)
                                             {
                                                 emitter.playing = true;
                                                 EmitterState& state = m_emitters[each];
                                                 if (state.key == 0)
                                                 {
                                                     state.key = m_nextKey++;
                                                 }
                                                 state.restart = true;
                                             });
    any |= forEachUnder<Trail>(registry, entity,
                               [this](entt::entity each, Trail& trail)
                               {
                                   trail.emitting = true;
                                   m_trails[each].restart = true;
                               });
    any |= forEachUnder<Beam>(registry, entity, [](entt::entity, Beam& beam) { beam.on = true; });
    return any;
}

bool EffectScene::stop(Scene::Scene& scene, entt::entity entity)
{
    auto& registry = scene.registry();
    bool any =
        forEachUnder<ParticleEmitter>(registry, entity,
                                      [this](entt::entity each, ParticleEmitter& emitter)
                                      {
                                          emitter.playing = false;
                                          if (const auto state = m_emitters.find(each); state != m_emitters.end())
                                          {
                                              state->second.restart = false;
                                          }
                                      });
    any |= forEachUnder<Trail>(registry, entity, [](entt::entity, Trail& trail) { trail.emitting = false; });
    any |= forEachUnder<Beam>(registry, entity, [](entt::entity, Beam& beam) { beam.on = false; });
    return any;
}

bool EffectScene::emitParticles(Scene::Scene& scene, entt::entity entity, std::uint32_t count)
{
    return forEachUnder<ParticleEmitter>(scene.registry(), entity,
                                         [this, count](entt::entity each, const ParticleEmitter&)
                                         {
                                             EmitterState& state = m_emitters[each];
                                             if (state.key == 0)
                                             {
                                                 state.key = m_nextKey++;
                                             }
                                             const auto most = static_cast<std::uint32_t>(c_mostParticles);
                                             state.requested = std::min(state.requested + std::min(count, most), most);
                                         });
}

bool EffectScene::isPlaying(const Scene::Scene& scene, entt::entity entity) const
{
    const auto& registry = scene.registry();
    bool playing = false;
    forEachUnder<const ParticleEmitter>(
        registry, entity,
        [&](entt::entity each, const ParticleEmitter& emitter)
        {
            const auto state = m_emitters.find(each);
            playing |=
                emitter.playing || (state != m_emitters.end() &&
                                    (state->second.requested > 0 || state->second.spawned > state->second.firstAlive));
        });
    forEachUnder<const Trail>(registry, entity,
                              [&](entt::entity each, const Trail&)
                              {
                                  const auto state = m_trails.find(each);
                                  playing |= state != m_trails.end() &&
                                             std::ranges::any_of(state->second.strips,
                                                                 [](const auto& strip) { return strip.size() > 1; });
                              });
    forEachUnder<const Beam>(registry, entity, [&](entt::entity, const Beam& beam) { playing |= beam.on; });
    return playing;
}
} // namespace Meow2::Effects
