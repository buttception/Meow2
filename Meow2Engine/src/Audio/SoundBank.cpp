/// @file
/// @brief Sound assets loaded on first use, and sound groups picked from (SoundBank.h).

#include <Meow2/Assets/AssetManager.h>
#include <Meow2/Assets/Sound/SoundSettings.h>
#include <Meow2/Audio/SoundBank.h>
#include <Meow2/Platform/FileSystem/FileSystem.h>

#include <algorithm>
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

float varied(Math::Random& random, float variation)
{
    if (!(variation > 0.0F))
    {
        return 1.0F;
    }
    const float amount = std::min(variation, 1.0F);
    return std::max(1.0F + random.range(-amount, amount), 0.0F);
}

bool SoundBank::isGroup(AssetId asset) const
{
    const std::optional<Assets::AssetRecord> record = m_assets.find(asset);
    return record && Assets::isSoundGroupPath(record->sourcePath);
}

Result<SoundChoice> SoundBank::pick(AssetId asset, Math::Random& random)
{
    if (!isGroup(asset))
    {
        Result<SoundId> sound = get(asset);
        if (!sound)
        {
            return Unexpected<Error>{sound.error()};
        }
        return SoundChoice{.sound = *sound};
    }
    auto found = m_groups.find(asset);
    if (found == m_groups.end())
    {
        Result<Assets::SoundGroup> read = Assets::readSoundGroup(m_assets, asset);
        if (!read)
        {
            return Unexpected<Error>{read.error()};
        }
        found = m_groups.emplace(asset, Group{.group = std::move(*read), .last = SIZE_MAX, .deck = {}}).first;
    }
    Group& entry = found->second;
    const std::size_t count = entry.group.sounds.size();
    if (count == 0)
    {
        return fail(ErrorCode::NotFound, std::format("sound group {} has no sounds", asset.uuid().toString()));
    }
    const auto draw = [&random](std::size_t below) // 0 .. below − 1
    {
        return static_cast<std::size_t>(random.range(0, static_cast<std::int32_t>(below) - 1));
    };
    std::size_t index = 0;
    switch (entry.group.pick)
    {
        case Assets::SoundPick::Random:
            index = draw(count);
            break;
        case Assets::SoundPick::RandomNoRepeat:
            // One of the others: draw from count − 1 and step over the last one.
            index = count == 1 || entry.last >= count ? draw(count) : draw(count - 1);
            if (count > 1 && entry.last < count && index >= entry.last)
            {
                ++index;
            }
            break;
        case Assets::SoundPick::Sequence:
            index = entry.last >= count ? 0 : (entry.last + 1) % count;
            break;
        case Assets::SoundPick::Shuffle:
            if (entry.deck.empty())
            {
                // A new round: every index once, in a random order (Fisher-Yates), never starting with the last
                // round's last one, so the seam between rounds doesn't repeat either.
                for (std::size_t i = 0; i < count; ++i)
                {
                    entry.deck.push_back(i);
                }
                for (std::size_t i = count; i > 1; --i)
                {
                    std::swap(entry.deck[i - 1], entry.deck[draw(i)]);
                }
                if (count > 1 && entry.deck.back() == entry.last)
                {
                    std::swap(entry.deck.back(), entry.deck.front());
                }
            }
            index = entry.deck.back();
            entry.deck.pop_back();
            break;
    }
    entry.last = index;
    Result<SoundId> sound = get(entry.group.sounds[index]);
    if (!sound)
    {
        return Unexpected<Error>{sound.error()};
    }
    return SoundChoice{.sound = *sound,
                       .volume = varied(random, entry.group.volumeVariation),
                       .pitch = varied(random, entry.group.pitchVariation)};
}

void SoundBank::forget(AssetId sound)
{
    m_groups.erase(sound);
    m_failed.erase(sound);
    if (const auto loaded = m_loaded.find(sound); loaded != m_loaded.end())
    {
        m_audio.unloadSound(loaded->second);
        m_loaded.erase(loaded);
    }
}

void SoundBank::clear(std::span<const SoundId> keep)
{
    std::erase_if(m_loaded,
                  [&](const auto& entry)
                  {
                      if (std::ranges::find(keep, entry.second) != keep.end())
                      {
                          return false;
                      }
                      m_audio.unloadSound(entry.second);
                      return true;
                  });
    m_failed.clear();
    m_groups.clear();
}
} // namespace Meow2::Audio
