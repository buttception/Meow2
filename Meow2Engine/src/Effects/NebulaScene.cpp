/// @file
/// @brief NebulaScene (NebulaScene.h).

#include <Meow2/Effects/NebulaScene.h>
#include <Meow2/Math/Scalar.h>
#include <Meow2/Scene/Environment.h>
#include <Meow2/Scene/TransformHierarchy.h>

#include <algorithm>
#include <cmath>
#include <utility>

namespace Meow2::Effects
{
namespace
{
using Math::Vec3;

/// @brief Pieces of a streak, and of a branch; powers of two, because each is made by halving a line.
constexpr std::size_t c_streakPieces = 32;
constexpr std::size_t c_branchPieces = 16;

/// @brief Streaks of one nebula at the same time, however high its rate.
constexpr std::size_t c_mostBolts = 12;

/// @brief How far a middle strays from the straight line, as a share of the line's length.
constexpr float c_stray = 0.16F;

Vec3 operator+(const Vec3& a, const Vec3& b)
{
    return {a.x + b.x, a.y + b.y, a.z + b.z};
}

Vec3 operator-(const Vec3& a, const Vec3& b)
{
    return {a.x - b.x, a.y - b.y, a.z - b.z};
}

Vec3 operator*(const Vec3& a, float b)
{
    return {a.x * b, a.y * b, a.z * b};
}

float lengthOf(const Vec3& v)
{
    return std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z);
}

/// @brief A value in a range; 0 (or the lowest) for one that isn't a number.
float within(float value, float low, float high)
{
    return std::isfinite(value) ? std::clamp(value, low, high) : std::clamp(0.0F, low, high);
}

/// @brief A jagged line: halved again and again, each middle a little off, by a share of the piece's length.
std::vector<Vec3> jagged(Math::Random& random, const Vec3& from, const Vec3& to, std::size_t pieces)
{
    std::vector<Vec3> points(pieces + 1);
    points.front() = from;
    points.back() = to;
    float off = lengthOf(to - from) * c_stray;
    for (std::size_t half = pieces / 2; half > 0; half /= 2)
    {
        for (std::size_t i = half; i < pieces; i += half * 2)
        {
            points[i] = (points[i - half] + points[i + half]) * 0.5F + random.pointInSphere() * off;
        }
        off *= 0.52F;
    }
    return points;
}

/// @brief Whether a point is within a nebula's outline.
bool isInside(const NebulaVolume& nebula, const Vec3& point)
{
    const Vec3 away = point - nebula.center;
    const auto along = [&away](const Vec3& axis, float half)
    {
        return (away.x * axis.x + away.y * axis.y + away.z * axis.z) / half;
    };
    const Vec3 q{along(nebula.axisX, nebula.half.x), along(nebula.axisY, nebula.half.y),
                 along(nebula.axisZ, nebula.half.z)};
    return nebula.box ? std::max({std::abs(q.x), std::abs(q.y), std::abs(q.z)}) < 1.0F : lengthOf(q) < 1.0F;
}

/// @brief A random point within a nebula's outline.
Vec3 anywhereIn(const NebulaVolume& nebula, Math::Random& random)
{
    const Vec3 q = nebula.box ? Vec3{random.range(-1.0F, 1.0F), random.range(-1.0F, 1.0F), random.range(-1.0F, 1.0F)}
                              : random.pointInSphere();
    return nebula.center + nebula.axisX * (q.x * nebula.half.x) + nebula.axisY * (q.y * nebula.half.y) +
           nebula.axisZ * (q.z * nebula.half.z);
}

/// @brief Where an entity is, if it has a place that makes sense.
std::optional<Vec3> placeOf(const Scene::Scene& scene, entt::entity entity)
{
    const auto& registry = scene.registry();
    const auto* world = registry.valid(entity) ? registry.try_get<Scene::WorldTransform>(entity) : nullptr;
    if (world == nullptr)
    {
        return std::nullopt;
    }
    const Vec3 at{world->matrix._41, world->matrix._42, world->matrix._43};
    return std::isfinite(at.x + at.y + at.z) ? std::optional{at} : std::nullopt;
}

/// @brief How bright a streak is, 0..1: it lights up at once, fades, and lights up twice more, as real ones do.
float brightnessAt(float share, const std::array<float, 2>& again)
{
    const auto pulse = [share](float at, float peak)
    {
        return share >= at ? peak * std::exp((at - share) * 9.0F) : 0.0F;
    };
    return std::max({pulse(0.0F, 1.0F), pulse(again[0], 0.8F), pulse(again[1], 0.5F)}) *
           Math::saturate((1.0F - share) * 5.0F); // gone at the end, without a jump
}
} // namespace

void NebulaScene::update(Scene::Scene& scene, const EffectUpdate& update)
{
    m_volumes.clear();
    m_flashes.clear();
    m_strikes.clear();
    const std::vector<entt::entity> wanted = std::exchange(m_wanted, {});
    auto& registry = scene.registry();
    for (auto& [entity, state] : m_states)
    {
        state.seen = false;
    }
    if (!Scene::is2D(scene))
    {
        const float seconds = within(update.seconds, 0.0F, 10.0F);
        for (const auto [entity, settings] : registry.view<const Nebula>().each())
        {
            const auto* world = registry.try_get<Scene::WorldTransform>(entity);
            if (world == nullptr)
            {
                continue;
            }
            const auto [found, isNew] = m_states.try_emplace(entity);
            State& state = found->second;
            if (isNew)
            {
                state.key = m_nextKey++;
                state.random = Math::Random{state.key, 29};
            }
            state.seen = true;
            state.time += static_cast<double>(seconds);
            std::optional<NebulaVolume> volume = placeNebula(settings, world->matrix, state.time);
            if (!volume)
            {
                state.bolts.clear();
                continue;
            }
            volume->key = state.key;
            m_volumes.push_back(*volume);
            if (m_noise == nullptr)
            {
                m_noise = std::make_unique<const NebulaNoise>(m_jobs);
            }
            moveBolts(scene, state, seconds);
            const bool shown = update.playing || std::ranges::find(update.selected, entity) != update.selected.end();
            if (settings.lightning && shown && seconds > 0.0F)
            {
                // Chances per moment: however long the frames are, the same number come per minute.
                const float flashes = within(settings.flashesPerMinute, 0.0F, 6000.0F) / 60.0F;
                if (state.random.chance(1.0F - std::exp(-flashes * seconds)))
                {
                    flash(state, settings, *volume);
                }
                const float strikes = update.playing ? within(settings.strikesPerMinute, 0.0F, 6000.0F) / 60.0F : 0.0F;
                for (const auto [target, wants] : registry.view<const LightningTarget>().each())
                {
                    const std::optional<Vec3> at = wants.enabled ? placeOf(scene, target) : std::nullopt;
                    if (!(strikes > 0.0F) || !at || !isInside(*volume, *at))
                    {
                        continue;
                    }
                    const float rate =
                        strikes * within(wants.chance, 0.0F, 1000.0F) * nebulaDensity(*m_noise, *volume, *at);
                    if (rate > 0.0F && state.random.chance(1.0F - std::exp(-rate * seconds)))
                    {
                        strikeTarget(state, settings, entity, target, *at);
                    }
                }
            }
            for (const entt::entity target : wanted)
            {
                const std::optional<Vec3> at = placeOf(scene, target);
                const bool done = std::ranges::find(m_strikes, target, &LightningStrike::target) != m_strikes.end();
                if (at && !done && isInside(*volume, *at))
                {
                    strikeTarget(state, settings, entity, target, *at);
                }
            }
            light(state, *volume);
        }
    }
    std::erase_if(m_states, [](const auto& entry) { return !entry.second.seen; });
}

void NebulaScene::addBolt(State& state, const Nebula& settings, const Vec3& from, const Vec3& to, entt::entity target)
{
    if (state.bolts.size() >= c_mostBolts)
    {
        // The oldest makes room, but a strike's own streak is worth more than one in the distance.
        state.bolts.erase(state.bolts.begin());
    }
    Math::Random& random = state.random;
    const float strength = within(settings.lightningBrightness, 0.0F, 1000.0F);
    Bolt bolt{.key = m_nextKey++,
              .lines = {},
              .age = 0.0,
              .life = random.range(0.25F, 0.55F),
              .again = {random.range(0.15F, 0.35F), random.range(0.45F, 0.7F)},
              .length = lengthOf(to - from),
              .color = {within(settings.lightningColor.r, 0.0F, 1000.0F) * strength,
                        within(settings.lightningColor.g, 0.0F, 1000.0F) * strength,
                        within(settings.lightningColor.b, 0.0F, 1000.0F) * strength, 1.0F},
              .target = target,
              .struckAt = to};
    bolt.lines.push_back({.points = jagged(random, from, to, c_streakPieces), .share = 1.0F, .branch = false});
    const std::int32_t branches = random.range(std::int32_t{2}, std::int32_t{4});
    for (std::int32_t i = 0; i < branches; ++i)
    {
        // Leaves the streak somewhere in its first three quarters, going roughly its way.
        const auto at = static_cast<std::size_t>(random.range(std::int32_t{3}, std::int32_t{24}));
        const Vec3 start = bolt.lines.front().points[at];
        const Vec3 way =
            (to - from) * random.range(0.2F, 0.45F) + random.unitVector() * (bolt.length * random.range(0.12F, 0.3F));
        bolt.lines.push_back({.points = jagged(random, start, start + way, c_branchPieces),
                              .share = random.range(0.3F, 0.6F),
                              .branch = true});
    }
    state.bolts.push_back(std::move(bolt));
}

void NebulaScene::flash(State& state, const Nebula& settings, const NebulaVolume& volume)
{
    // Somewhere with cloud, so it doesn't hang in a gap.
    Vec3 from = volume.center;
    for (int i = 0; i < 12; ++i)
    {
        from = anywhereIn(volume, state.random);
        if (nebulaDensity(*m_noise, volume, from) > 0.15F)
        {
            break;
        }
    }
    const float wanted = within(settings.lightningLength, 0.1F, 1.0e5F) * state.random.range(0.6F, 1.4F);
    Vec3 to = from + state.random.unitVector() * wanted;
    for (int i = 0; i < 8 && !isInside(volume, to); ++i)
    {
        to = from + (to - from) * 0.75F; // short of the edge
    }
    addBolt(state, settings, from, to, entt::null);
}

void NebulaScene::strikeTarget(State& state, const Nebula& settings, entt::entity nebula, entt::entity target,
                               const Vec3& at)
{
    const float wanted = within(settings.lightningLength, 0.1F, 1.0e5F) * state.random.range(0.7F, 1.2F);
    addBolt(state, settings, at + state.random.unitVector() * wanted, at, target);
    m_strikes.push_back({.target = target,
                         .nebula = nebula,
                         .point = at,
                         .strength = std::isfinite(settings.strikeStrength) ? settings.strikeStrength : 0.0F});
}

void NebulaScene::moveBolts(const Scene::Scene& scene, State& state, float seconds)
{
    for (Bolt& bolt : state.bolts)
    {
        bolt.age += static_cast<double>(seconds);
        const std::optional<Vec3> at = bolt.target != entt::null ? placeOf(scene, bolt.target) : std::nullopt;
        if (!at)
        {
            continue;
        }
        // The end stays on what was hit, and the rest follows less and less towards the start.
        const Vec3 moved = *at - bolt.struckAt;
        bolt.struckAt = *at;
        std::vector<Vec3>& points = bolt.lines.front().points;
        for (std::size_t i = 0; i < points.size(); ++i)
        {
            const float share = static_cast<float>(i) / static_cast<float>(points.size() - 1);
            points[i] = points[i] + moved * share;
        }
    }
    std::erase_if(state.bolts, [](const Bolt& bolt) { return bolt.age >= static_cast<double>(bolt.life); });
}

void NebulaScene::light(const State& state, const NebulaVolume& volume)
{
    for (const Bolt& bolt : state.bolts)
    {
        const float bright = brightnessAt(static_cast<float>(bolt.age) / bolt.life, bolt.again);
        if (!(bright > 0.0F))
        {
            continue;
        }
        // Two lamps along it look like a line of light from any distance that matters. They reach as far as the cloud
        // lets light through, and light it as strongly there whatever the cloud's size.
        const float range = bolt.length + 6.0F / volume.extinction;
        const float intensity = bright * range * range * 0.35F;
        const std::vector<Vec3>& points = bolt.lines.front().points;
        for (const std::size_t at :
             {points.size() / 4, bolt.target != entt::null ? points.size() - 1 : points.size() * 3 / 4})
        {
            m_flashes.push_back({.key = bolt.key * 64 + at,
                                 .position = points[at],
                                 .color = bolt.color,
                                 .intensity = intensity * 0.5F,
                                 .range = range});
        }
    }
}

void NebulaScene::addStreaks(EffectFrame& frame) const
{
    for (const auto& [entity, state] : m_states)
    {
        for (const Bolt& bolt : state.bolts)
        {
            const float bright = brightnessAt(static_cast<float>(bolt.age) / bolt.life, bolt.again);
            if (!(bright > 0.0F))
            {
                continue;
            }
            for (const Line& line : bolt.lines)
            {
                // A thin white-hot core, and a wide dim band around it in the lightning's colour.
                for (const bool core : {false, true})
                {
                    const float width = bolt.length * (core ? 0.006F : 0.035F) * (0.5F + line.share * 0.5F);
                    const float light = bright * line.share * (core ? 40.0F : 2.0F);
                    const Math::Color color =
                        core ? Math::Color{(bolt.color.r + 0.3F) * light, (bolt.color.g + 0.3F) * light,
                                           (bolt.color.b + 0.3F) * light, 1.0F}
                             : Math::Color{bolt.color.r * light, bolt.color.g * light, bolt.color.b * light, 1.0F};
                    const std::size_t count = line.points.size();
                    frame.ribbons.push_back({.firstPoint = static_cast<std::uint32_t>(frame.points.size()),
                                             .pointCount = static_cast<std::uint32_t>(count),
                                             .blend = EffectBlend::Additive,
                                             .softness = core ? 0.0F : width,
                                             .textureId = {},
                                             .texture = 0});
                    // The band is wider than the pieces are long: turned with each of them, it would fold over itself.
                    const std::size_t reach = core ? 1 : 5;
                    for (std::size_t i = 0; i < count; ++i)
                    {
                        const Vec3 along =
                            line.points[std::min(i + reach, count - 1)] - line.points[i > reach ? i - reach : 0];
                        const float length = lengthOf(along);
                        const float share = static_cast<float>(i) / static_cast<float>(count - 1);
                        // Branches run out to nothing, and so do a streak's ends, but not the one that hits something.
                        const float ending = bolt.target != entt::null ? 1.0F : (1.0F - share) * 5.0F;
                        const float left =
                            line.branch ? 1.0F - share : std::clamp(std::min(share * 5.0F, ending), 0.0F, 1.0F);
                        frame.points.push_back(
                            {.position = line.points[i],
                             .width = width * (0.3F + 0.7F * left),
                             .tangent = length > 0.0F ? along * (1.0F / length) : Vec3{0.0F, 1.0F, 0.0F},
                             .along = share,
                             .color = {color.r, color.g, color.b, left}});
                    }
                }
            }
        }
    }
}

float NebulaScene::density(const Vec3& point) const
{
    float most = 0.0F;
    for (const NebulaVolume& volume : m_volumes)
    {
        most = std::max(most, nebulaDensity(*m_noise, volume, point));
    }
    return most;
}

float NebulaScene::visibility(const Vec3& from, const Vec3& to) const
{
    return m_volumes.empty() ? 1.0F : nebulaVisibility(*m_noise, m_volumes, from, to);
}

bool NebulaScene::strike(const Scene::Scene& scene, entt::entity target)
{
    const std::optional<Vec3> at = placeOf(scene, target);
    if (!at || std::ranges::none_of(m_volumes, [&at](const NebulaVolume& volume) { return isInside(volume, *at); }))
    {
        return false;
    }
    m_wanted.push_back(target);
    return true;
}

void NebulaScene::clear()
{
    m_states.clear();
    m_volumes.clear();
    m_flashes.clear();
    m_strikes.clear();
    m_wanted.clear();
}
} // namespace Meow2::Effects
