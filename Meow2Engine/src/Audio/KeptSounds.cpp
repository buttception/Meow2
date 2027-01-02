/// @file
/// @brief Sounds that play on when the scene changes (KeptSounds.h).

#include <Meow2/Audio/KeptSounds.h>
#include <Meow2/Audio/SoundBank.h>

#include <algorithm>
#include <cstddef>

namespace Meow2::Audio
{
void resetBuses(AudioSystem& audio)
{
    for (std::size_t bus = 0; bus < c_busCount; ++bus)
    {
        audio.setBusMix(static_cast<Bus>(bus), BusMix{});
        audio.fadeBus(static_cast<Bus>(bus), 1.0F);
    }
    audio.update();
}

KeptSounds::KeptSounds(AudioSystem& audio)
    : m_audio(audio)
{
}

KeptSounds::~KeptSounds()
{
    for (const Entry& entry : m_kept)
    {
        m_audio.stop(entry.voice);
    }
    for (const Entry& entry : m_fading)
    {
        m_audio.stop(entry.voice);
    }
    if (m_busesLeft)
    {
        resetBuses(m_audio);
    }
}

bool KeptSounds::goesOn(const Entry& entry) const
{
    if (!m_audio.isPlaying(entry.voice))
    {
        return false;
    }
    const std::vector<VoiceInfo> voices = m_audio.voices();
    const auto found = std::ranges::find(voices, entry.voice, &VoiceInfo::id);
    return found != voices.end() && !found->stopping;
}

std::optional<VoiceId> KeptSounds::goOn(Bus bus, AssetId asset, float volume, float fadeSeconds)
{
    Entry& entry = m_kept[static_cast<std::size_t>(bus)];
    if (entry.asset != asset || !goesOn(entry))
    {
        return std::nullopt;
    }
    // Only a change: asking every frame for the same music mustn't restart its fade each time.
    if (const float wanted = volume * entry.gain; wanted != entry.volume)
    {
        m_audio.setVolume(entry.voice, wanted, fadeSeconds);
        entry.volume = wanted;
    }
    return entry.voice;
}

Result<VoiceId> KeptSounds::start(AssetId asset, const SoundChoice& choice, const PlayDesc& desc,
                                  std::optional<float> fade)
{
    std::erase_if(m_fading, [this](const Entry& entry) { return !m_audio.isPlaying(entry.voice); });
    PlayDesc voiceDesc = desc;
    voiceDesc.spatial = false;
    voiceDesc.volume *= choice.volume;
    voiceDesc.pitch *= choice.pitch;
    const auto slot = static_cast<std::size_t>(desc.bus);
    const bool replaces = slot < m_kept.size() && m_audio.isPlaying(m_kept[slot].voice);
    voiceDesc.fadeInSeconds = fade.value_or(replaces ? c_fadeSeconds : 0.0F);
    Result<VoiceId> voice = m_audio.play(choice.sound, voiceDesc); // refuses a bus that isn't one for voices
    if (!voice)
    {
        return voice;
    }
    if (replaces)
    {
        if (goesOn(m_kept[slot])) // one already fading out keeps its own time
        {
            m_audio.stop(m_kept[slot].voice, fade.value_or(c_fadeSeconds));
        }
        m_fading.push_back(m_kept[slot]);
    }
    m_kept[slot] = {
        .voice = *voice, .sound = choice.sound, .asset = asset, .volume = voiceDesc.volume, .gain = choice.volume};
    return voice;
}

void KeptSounds::stop(Bus bus, float fadeSeconds)
{
    m_audio.stop(m_kept[static_cast<std::size_t>(bus)].voice, fadeSeconds);
}

AssetId KeptSounds::current(Bus bus) const
{
    const Entry& entry = m_kept[static_cast<std::size_t>(bus)];
    return goesOn(entry) ? entry.asset : AssetId{};
}

bool KeptSounds::owns(VoiceId voice) const
{
    const auto isIt = [voice](const Entry& entry)
    {
        return entry.voice == voice;
    };
    return voice != VoiceId{} && (std::ranges::any_of(m_kept, isIt) || std::ranges::any_of(m_fading, isIt));
}

void KeptSounds::noteVolume(VoiceId voice, float volume)
{
    for (Entry& entry : m_kept)
    {
        if (voice != VoiceId{} && entry.voice == voice)
        {
            entry.volume = volume;
        }
    }
}

std::vector<SoundId> KeptSounds::sounds() const
{
    std::vector<SoundId> sounds;
    const auto add = [&](const Entry& entry)
    {
        if (m_audio.isPlaying(entry.voice))
        {
            sounds.push_back(entry.sound);
        }
    };
    std::ranges::for_each(m_kept, add);
    std::ranges::for_each(m_fading, add);
    return sounds;
}

bool KeptSounds::playing() const
{
    return !sounds().empty();
}
} // namespace Meow2::Audio
