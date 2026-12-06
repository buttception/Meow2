/// @file
/// @brief Sound assets loaded on first use (SoundBank.h).

#include <Meow2/Assets/AssetManager.h>
#include <Meow2/Assets/Sound/SoundSettings.h>
#include <Meow2/Audio/SoundBank.h>
#include <Meow2/Platform/FileSystem/FileSystem.h>

#include <format>

namespace Meow2::Audio
{
SoundBank::SoundBank(AudioSystem& audio, const Assets::AssetManager& assets, Log::Logger& log)
    : m_audio(audio)
    , m_assets(assets)
    , m_log(log)
{
}

SoundBank::~SoundBank()
{
    clear();
}

Result<SoundId> SoundBank::get(AssetId sound)
{
    if (const auto loaded = m_loaded.find(sound); loaded != m_loaded.end())
    {
        return loaded->second;
    }
    if (const auto failed = m_failed.find(sound); failed != m_failed.end())
    {
        return Unexpected<Error>{failed->second}; // reported when it first failed
    }
    const auto load = [&]() -> Result<SoundId>
    {
        const std::optional<Assets::AssetRecord> record = m_assets.find(sound);
        if (!record)
        {
            return fail(ErrorCode::NotFound, std::format("no sound {}", sound.uuid().toString()));
        }
        Result<Assets::SoundSettings> settings = Assets::readSoundSettings(m_assets, sound);
        if (!settings)
        {
            return Unexpected<Error>{settings.error()};
        }
        Result<std::vector<std::byte>> bytes = m_assets.files().readFile(record->sourcePath);
        if (!bytes)
        {
            return Unexpected<Error>{bytes.error()};
        }
        const SoundLoading loading =
            Assets::streamsSound(*settings, bytes->size()) ? SoundLoading::Stream : SoundLoading::Decode;
        return m_audio.loadSound(record->sourcePath, std::move(*bytes), loading);
    };
    Result<SoundId> loaded = load();
    if (!loaded)
    {
        MEOW2_LOG_WARN(m_log, "Audio: sound {} can't be loaded: {}", sound.uuid().toString(), loaded.error().message);
        m_failed.emplace(sound, loaded.error());
        return loaded;
    }
    m_loaded.emplace(sound, *loaded);
    return loaded;
}

void SoundBank::forget(AssetId sound)
{
    m_failed.erase(sound);
    if (const auto loaded = m_loaded.find(sound); loaded != m_loaded.end())
    {
        m_audio.unloadSound(loaded->second);
        m_loaded.erase(loaded);
    }
}

void SoundBank::clear()
{
    for (const auto& [asset, sound] : m_loaded)
    {
        m_audio.unloadSound(sound);
    }
    m_loaded.clear();
    m_failed.clear();
}
} // namespace Meow2::Audio
