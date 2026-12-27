/// @file
/// @brief A scene's AudioSources played while the game runs (AudioScene.h).

#include <Meow2/Audio/AudioComponents.h>
#include <Meow2/Audio/AudioScene.h>
#include <Meow2/Scene/Camera.h>
#include <Meow2/Scene/Environment.h>
#include <Meow2/Scene/TransformHierarchy.h>

#include <DirectXMath.h>

#include <algorithm>
#include <utility>

namespace Meow2::Audio
{
namespace
{
/// @brief An entity's world position (its WorldTransform's translation; the origin without one).
Math::Vec3 worldPosition(const Scene::Scene::Registry& registry, entt::entity entity)
{
    if (const auto* world = registry.try_get<Scene::WorldTransform>(entity))
    {
        return {world->matrix._41, world->matrix._42, world->matrix._43};
    }
    return {};
}

/// @brief One of a world matrix's axes (a row: row vectors, techstack.md §10), normalised; `fallback` when degenerate.
Math::Vec3 axis(float x, float y, float z, const Math::Vec3& fallback)
{
    const DirectX::XMVECTOR v = DirectX::XMVectorSet(x, y, z, 0.0F);
    if (DirectX::XMVectorGetX(DirectX::XMVector3LengthSq(v)) < 1e-12F)
    {
        return fallback;
    }
    return Math::storeVec3(DirectX::XMVector3Normalize(v));
}

/// @brief Entities with component C, sorted by EntityId, so every run starts sources (and finds listeners) in the same
///        order.
template <class C>
std::vector<entt::entity> inIdOrder(Scene::Scene::Registry& registry)
{
    std::vector<std::pair<EntityId, entt::entity>> found;
    // One storage walked: a view over two types needs an allocator with a default constructor (TransformHierarchy.cpp).
    for (const entt::entity entity : registry.view<C>())
    {
        found.emplace_back(registry.get<Scene::IdComponent>(entity).id, entity);
    }
    std::ranges::sort(found, {}, &std::pair<EntityId, entt::entity>::first);
    std::vector<entt::entity> entities;
    entities.reserve(found.size());
    for (const auto& [id, entity] : found)
    {
        entities.push_back(entity);
    }
    return entities;
}
} // namespace

AudioScene::AudioScene(const AudioSceneDeps& deps)
    : m_deps(deps)
    , m_random(deps.seed != 0 ? Math::Random{deps.seed} : Math::Random::fromEntropy())
{
}

AudioScene::~AudioScene()
{
    stopAll();
    // The buses back as they were before the game: no ducking, no effects, no fade (the volumes are settings, kept).
    if (m_appliedMix)
    {
        for (std::size_t bus = 0; bus < c_busCount; ++bus)
        {
            m_deps.audio.setBusMix(static_cast<Bus>(bus), BusMix{});
            m_deps.audio.fadeBus(static_cast<Bus>(bus), 1.0F);
        }
        m_deps.audio.update();
    }
}

void AudioScene::applyMix()
{
    const AudioMix mix = audioMix(m_deps.scene);
    if (m_appliedMix && *m_appliedMix == mix)
    {
        return;
    }
    for (std::size_t bus = 0; bus < c_busCount; ++bus)
    {
        if (!m_appliedMix || m_appliedMix->buses[bus] != mix.buses[bus])
        {
            m_deps.audio.setBusMix(static_cast<Bus>(bus), mix.buses[bus]);
        }
    }
    m_appliedMix = mix;
}

void AudioScene::start()
{
    update(); // the listener in place before anything is heard
    startNew(inIdOrder<AudioSource>(m_deps.scene.registry()));
}

void AudioScene::startNew(std::span<const entt::entity> entities)
{
    const auto& registry = m_deps.scene.registry();
    for (const entt::entity entity : entities)
    {
        const auto* source = registry.try_get<AudioSource>(entity);
        if (source != nullptr && source->playOnStart && source->sound.isValid())
        {
            static_cast<void>(play(entity)); // failures are logged by play()
        }
    }
}

std::optional<entt::entity> AudioScene::findListener() const
{
    auto& registry = m_deps.scene.registry();
    for (const entt::entity entity : inIdOrder<AudioListener>(registry))
    {
        if (registry.get<AudioListener>(entity).active)
        {
            return entity;
        }
    }
    return Scene::findMainCamera(m_deps.scene);
}

void AudioScene::update()
{
    auto& registry = m_deps.scene.registry();
    applyMix();
    Math::Vec3 forward{0.0F, 0.0F, 1.0F};
    Math::Vec3 up{0.0F, 1.0F, 0.0F};
    m_listener = {};
    if (const std::optional<entt::entity> listener = findListener())
    {
        if (const auto* world = registry.try_get<Scene::WorldTransform>(*listener))
        {
            const Math::Mat4& m = world->matrix;
            m_listener = {m._41, m._42, m._43};
            forward = axis(m._31, m._32, m._33, forward);
            up = axis(m._21, m._22, m._23, up);
        }
        if (const auto* settings = registry.try_get<AudioListener>(*listener))
        {
            m_deps.audio.setPlanarWidth(settings->panWidth2D);
        }
    }
    m_deps.audio.setListener(m_listener, forward, up);

    for (auto it = m_voices.begin(); it != m_voices.end();)
    {
        const auto& [entity, voice] = *it;
        if (!registry.valid(entity) || !registry.all_of<AudioSource>(entity))
        {
            m_deps.audio.stop(voice); // its entity (or its source) is gone: so is its sound
            it = m_voices.erase(it);
            continue;
        }
        if (!m_deps.audio.isPlaying(voice))
        {
            it = m_voices.erase(it);
            continue;
        }
        if (registry.get<AudioSource>(entity).spatial)
        {
            m_deps.audio.setPosition(voice, worldPosition(registry, entity));
        }
        ++it;
    }
    std::erase_if(m_oneShots, [this](VoiceId voice) { return !m_deps.audio.isPlaying(voice); });
    m_deps.audio.update();
}

Result<VoiceId> AudioScene::play(entt::entity entity, float fadeInSeconds)
{
    auto& registry = m_deps.scene.registry();
    const auto* source = registry.valid(entity) ? registry.try_get<AudioSource>(entity) : nullptr;
    if (source == nullptr || !source->sound.isValid())
    {
        return fail(ErrorCode::NotFound, "the entity has no AudioSource with a sound");
    }
    stop(entity);
    Result<SoundChoice> sound = m_deps.sounds.pick(source->sound, m_random);
    if (!sound)
    {
        return Unexpected<Error>{sound.error()};
    }
    const PlayDesc desc{.bus = toBus(source->bus),
                        .volume = source->volume * sound->volume * varied(m_random, source->volumeVariation),
                        .pitch = source->pitch * sound->pitch * varied(m_random, source->pitchVariation),
                        .loop = source->loop,
                        .spatial = source->spatial,
                        .position = worldPosition(registry, entity),
                        .minDistance = source->minDistance,
                        .maxDistance = source->maxDistance,
                        .rolloff = source->rolloff,
                        .fadeInSeconds = fadeInSeconds,
                        .planar = Scene::is2D(m_deps.scene)};
    Result<VoiceId> voice = m_deps.audio.play(sound->sound, desc);
    if (!voice)
    {
        MEOW2_LOG_WARN(m_deps.log, "Audio: a source can't play: {}", voice.error().message);
        return voice;
    }
    m_voices[entity] = *voice;
    return voice;
}

void AudioScene::stop(entt::entity entity, float fadeSeconds)
{
    if (const auto found = m_voices.find(entity); found != m_voices.end())
    {
        m_deps.audio.stop(found->second, fadeSeconds);
        if (fadeSeconds <= 0.0F)
        {
            m_voices.erase(found);
        }
    }
}

bool AudioScene::isPlaying(entt::entity entity) const
{
    const auto found = m_voices.find(entity);
    return found != m_voices.end() && m_deps.audio.isPlaying(found->second);
}

void AudioScene::setVolume(entt::entity entity, float volume, float fadeSeconds)
{
    if (const auto found = m_voices.find(entity); found != m_voices.end())
    {
        m_deps.audio.setVolume(found->second, volume, fadeSeconds);
    }
}

Result<VoiceId> AudioScene::playSound(AssetId sound, const PlayDesc& desc, float volumeVariation, float pitchVariation)
{
    Result<SoundChoice> loaded = m_deps.sounds.pick(sound, m_random);
    if (!loaded)
    {
        return Unexpected<Error>{loaded.error()};
    }
    PlayDesc voiceDesc = desc;
    voiceDesc.volume *= loaded->volume * varied(m_random, volumeVariation);
    voiceDesc.pitch *= loaded->pitch * varied(m_random, pitchVariation);
    voiceDesc.planar = desc.spatial && Scene::is2D(m_deps.scene);
    Result<VoiceId> voice = m_deps.audio.play(loaded->sound, voiceDesc);
    if (voice)
    {
        m_oneShots.push_back(*voice);
    }
    return voice;
}

void AudioScene::stopAll()
{
    for (const auto& [entity, voice] : m_voices)
    {
        m_deps.audio.stop(voice);
    }
    for (const VoiceId voice : m_oneShots)
    {
        m_deps.audio.stop(voice);
    }
    m_voices.clear();
    m_oneShots.clear();
}
} // namespace Meow2::Audio
