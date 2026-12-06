/// @file
/// @brief AudioSystem over miniaudio: its engine (node graph and mixer), one sound group per bus, and our own sounds.
///
/// miniaudio is built without its resource manager (cmake/Meow2External.cmake), so sounds are kept here:
/// - a **decoded** sound is the whole file decoded once into 32-bit float samples at the mixing rate, and each voice
///   reads it through its own `ma_audio_buffer_ref` (no copy);
/// - a **streamed** sound keeps the file's bytes, and each voice decodes them with its own `ma_decoder` as it plays,
///   on the mixing thread.
/// Each voice is an `ma_sound` over that data source, in its bus's sound group. miniaudio's sound graph is safe to
/// change from one thread while its mixing thread reads it, which is how the main thread starts and stops voices.

#include <Meow2/Audio/AudioSystem.h>
#include <Meow2/Core/Memory/GlobalTracking.h>
#include <Meow2/Core/Memory/MemTag.h>
#include <Meow2/Core/Memory/TaggedResource.h>

#include <miniaudio.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <format>
#include <memory>
#include <memory_resource>
#include <new>
#include <string>
#include <unordered_map>
#include <variant>

namespace Meow2::Audio
{
std::string_view audioBackendName() noexcept
{
    return "Miniaudio";
}

bool audioAvailable() noexcept
{
    return true;
}

namespace
{
// miniaudio's allocation hooks: everything it allocates is counted under MemTag::Audio (techstack.md §6). They carry
// a user-data pointer, but the tracker is the process-wide one anyway (globalTracker(), techstack.md §18). The
// tracker throws std::bad_alloc, which must not cross into C: a failed allocation is a null pointer to miniaudio.
// [[maybe_unused]]: without memory tracking (Release, sanitizer builds) miniaudio's own malloc is used.
[[maybe_unused]] void* audioAllocate(std::size_t size, void* /*userData*/)
{
    try
    {
        return Memory::globalTracker().allocateTagged(size, alignof(std::max_align_t), Memory::MemTag::Audio);
    }
    catch (const std::bad_alloc&)
    {
        return nullptr;
    }
}

[[maybe_unused]] void audioFree(void* block, void* /*userData*/)
{
    if (block != nullptr)
    {
        Memory::globalTracker().deallocateUnsized(block);
    }
}

[[maybe_unused]] void* audioReallocate(void* block, std::size_t size, void* userData)
{
    if (block == nullptr)
    {
        return audioAllocate(size, userData);
    }
    if (size == 0)
    {
        audioFree(block, userData);
        return nullptr;
    }
    // The tracker has no in-place resize: allocate, copy, free (as the SDL hook does). On failure the old block stays
    // valid, as realloc requires.
    void* resized = audioAllocate(size, userData);
    if (resized != nullptr)
    {
        std::memcpy(resized, block, std::min(size, Memory::globalTracker().allocationSize(block)));
        audioFree(block, userData);
    }
    return resized;
}

/// @brief The allocation hooks for miniaudio's configs: the tracker's when it tracks memory, miniaudio's own else.
ma_allocation_callbacks allocationCallbacks()
{
    ma_allocation_callbacks callbacks{};
    if constexpr (Memory::c_memoryTrackingAvailable)
    {
        callbacks.onMalloc = audioAllocate;
        callbacks.onRealloc = audioReallocate;
        callbacks.onFree = audioFree;
    }
    return callbacks;
}

/// @brief Our coordinates (left-handed, +Z forward) as miniaudio's (right-handed, -Z forward): Z flips, X stays
///        right and Y up, so left and right are heard where they are.
struct MaVector
{
    float x;
    float y;
    float z;
};

MaVector toMiniaudio(const Math::Vec3& v)
{
    return {v.x, v.y, -v.z};
}

/// @brief Milliseconds for a fade in seconds, never negative.
ma_uint64 fadeMilliseconds(float seconds)
{
    return seconds > 0.0F ? static_cast<ma_uint64>(std::lround(static_cast<double>(seconds) * 1000.0)) : 0;
}

/// @brief A sound: the file's bytes (streamed sounds read them while they play) or its decoded samples.
struct Sound
{
    std::string name; ///< For messages.
    SoundLoading loading = SoundLoading::Decode;
    std::vector<std::byte> bytes;    ///< The file (streamed sounds; empty when decoded).
    std::pmr::vector<float> samples; ///< Interleaved f32 at the mixing rate (decoded sounds), under MemTag::Audio.
    ma_uint64 frames = 0;            ///< Length in frames at the mixing rate (decoded sounds).
    SoundInfo info{};                ///< What it is.
};

/// @brief One voice: its miniaudio sound, the data source it reads, and the sound it plays (kept alive by it).
struct Voice
{
    std::shared_ptr<const Sound> sound;          ///< What it plays; outlives the source reading it.
    std::unique_ptr<ma_decoder> decoder;         ///< Streamed sounds: decodes the bytes as it plays.
    std::unique_ptr<ma_audio_buffer_ref> buffer; ///< Decoded sounds: reads the shared samples.
    std::unique_ptr<ma_sound> playing;           ///< The voice in the sound graph.
    bool spatial = false;                        ///< Has a position.
    bool stopping = false;                       ///< stop() was called: finished once miniaudio has stopped it.

    Voice() = default;
    Voice(const Voice&) = delete;
    Voice& operator=(const Voice&) = delete;
    Voice(Voice&&) = default;
    Voice& operator=(Voice&&) = default;

    /// @brief Leaves the sound graph first, then frees what it read (in that order: the mixer may be reading it).
    ~Voice()
    {
        if (playing)
        {
            ma_sound_uninit(playing.get());
        }
        if (decoder)
        {
            ma_decoder_uninit(decoder.get());
        }
        if (buffer)
        {
            ma_audio_buffer_ref_uninit(buffer.get());
        }
    }
};

/// @brief Whether a voice is done: it reached its end, or was stopped and miniaudio has stopped it (after a fade).
bool finished(const Voice& voice, bool pausedNow)
{
    const ma_sound* sound = voice.playing.get();
    if (ma_sound_at_end(sound) != MA_FALSE)
    {
        return true;
    }
    // While paused every voice is stopped on purpose; only one that was stopped before counts as done.
    return voice.stopping && (pausedNow || ma_sound_is_playing(sound) == MA_FALSE);
}
} // namespace

/// @brief The library objects (each at a fixed address: miniaudio keeps pointers to them) and our sounds and voices.
struct AudioSystem::Impl
{
    Log::Logger& log;
    ma_allocation_callbacks callbacks = allocationCallbacks();
    std::unique_ptr<ma_context> context; ///< Silent only: a context with miniaudio's null backend.
    std::unique_ptr<ma_engine> engine;   ///< The mixer and the output.
    std::array<std::unique_ptr<ma_sound_group>, c_busCount> groups; ///< Music, Effects, Ui (Master is the engine).
    std::array<float, c_busCount> busVolumes{1.0F, 1.0F, 1.0F, 1.0F};
    /// @brief Decoded samples, counted under MemTag::Audio; declared before the sounds, so it outlives them.
    Memory::TaggedResource samplesMemory{Memory::globalTracker(), Memory::MemTag::Audio};
    std::unordered_map<std::uint64_t, std::shared_ptr<const Sound>> sounds;
    std::unordered_map<std::uint64_t, Voice> voices;
    std::uint64_t nextSound = 1;
    std::uint64_t nextVoice = 1;
    AudioOutput output = AudioOutput::Device;
    bool paused = false;

    explicit Impl(Log::Logger& logger)
        : log(logger)
    {
    }

    Impl(const Impl&) = delete;
    Impl& operator=(const Impl&) = delete;

    ~Impl()
    {
        voices.clear(); // out of the graph before the groups and the engine go
        for (auto& group : groups)
        {
            if (group)
            {
                ma_sound_group_uninit(group.get());
            }
        }
        if (engine)
        {
            ma_engine_uninit(engine.get());
        }
        if (context)
        {
            ma_context_uninit(context.get());
        }
    }

    /// @brief Starts the engine for an output; false (with the context and engine unset) when it can't.
    ma_result start(const AudioDesc& desc, AudioOutput wanted)
    {
        ma_engine_config config = ma_engine_config_init();
        config.allocationCallbacks = callbacks;
        config.channels = desc.channels;
        config.sampleRate = desc.sampleRate;
        if (wanted == AudioOutput::Manual)
        {
            config.noDevice = MA_TRUE;
        }
        else if (wanted == AudioOutput::Silent)
        {
            context = std::make_unique<ma_context>();
            ma_context_config contextConfig = ma_context_config_init();
            contextConfig.allocationCallbacks = callbacks;
            const ma_backend nullBackend = ma_backend_null;
            if (const ma_result result = ma_context_init(&nullBackend, 1, &contextConfig, context.get());
                result != MA_SUCCESS)
            {
                context.reset();
                return result;
            }
            config.pContext = context.get();
        }
        else
        {
            config.sampleRate = 0; // the device's own rate: no resampling on the way out
        }
        engine = std::make_unique<ma_engine>();
        if (const ma_result result = ma_engine_init(&config, engine.get()); result != MA_SUCCESS)
        {
            engine.reset();
            if (context)
            {
                ma_context_uninit(context.get());
                context.reset();
            }
            return result;
        }
        output = wanted;
        return MA_SUCCESS;
    }

    [[nodiscard]] Voice* find(VoiceId voice)
    {
        const auto found = voices.find(voice.value);
        return found != voices.end() ? &found->second : nullptr;
    }

    [[nodiscard]] const Voice* find(VoiceId voice) const
    {
        const auto found = voices.find(voice.value);
        return found != voices.end() ? &found->second : nullptr;
    }
};

AudioSystem::AudioSystem(std::unique_ptr<Impl> impl)
    : m_impl(std::move(impl))
{
}

AudioSystem::~AudioSystem() = default;

Result<std::unique_ptr<AudioSystem>> AudioSystem::create(Log::Logger& log, const AudioDesc& desc)
{
    const Memory::MemTagScope scope{Memory::MemTag::Audio};
    if (desc.channels == 0 || desc.channels > 8 || desc.sampleRate < 8000 || desc.sampleRate > 384000)
    {
        return fail(ErrorCode::InvalidArgument,
                    std::format("audio: {} channels at {} Hz isn't supported", desc.channels, desc.sampleRate));
    }
    auto impl = std::make_unique<Impl>(log);
    if (const ma_result result = impl->start(desc, desc.output); result != MA_SUCCESS)
    {
        if (desc.output != AudioOutput::Device || !desc.silentIfNoDevice)
        {
            return fail(ErrorCode::NotFound,
                        std::format("audio: the output can't be opened ({})", ma_result_description(result)));
        }
        MEOW2_LOG_WARN(log, "Audio: no playback device ({}); playing silently", ma_result_description(result));
        if (const ma_result silent = impl->start(desc, AudioOutput::Silent); silent != MA_SUCCESS)
        {
            return fail(ErrorCode::NotFound,
                        std::format("audio: not even a silent output ({})", ma_result_description(silent)));
        }
    }
    for (std::size_t bus = 1; bus < c_busCount; ++bus)
    {
        auto group = std::make_unique<ma_sound_group>();
        if (const ma_result result = ma_sound_group_init(impl->engine.get(), 0, nullptr, group.get());
            result != MA_SUCCESS)
        {
            return fail(ErrorCode::OutOfMemory,
                        std::format("audio: a bus can't be made ({})", ma_result_description(result)));
        }
        impl->groups[bus] = std::move(group);
    }
    auto system = std::make_unique<AudioSystem>(std::move(impl));
    for (std::size_t bus = 0; bus < c_busCount; ++bus)
    {
        system->setBusVolume(static_cast<Bus>(bus), desc.busVolumes[bus]);
    }
    const AudioStats stats = system->stats();
    MEOW2_LOG_INFO(log, "Audio: miniaudio {}, {} channels at {} Hz, {}", MA_VERSION_STRING, stats.channels,
                   stats.sampleRate,
                   stats.output == AudioOutput::Device   ? "to the playback device"
                   : stats.output == AudioOutput::Silent ? "silent"
                                                         : "read by the app");
    return system;
}

Result<SoundId> AudioSystem::loadSound(std::string_view name, std::vector<std::byte> bytes, SoundLoading loading)
{
    const Memory::MemTagScope scope{Memory::MemTag::Audio};
    Impl& impl = *m_impl;
    const ma_uint32 rate = ma_engine_get_sample_rate(impl.engine.get());
    // Decoded to f32 at the mixing rate, in the file's own channels (mono stays mono, so it can be placed in 3D).
    ma_decoder_config config = ma_decoder_config_init(ma_format_f32, 0, rate);
    config.allocationCallbacks = impl.callbacks;
    ma_decoder decoder;
    if (const ma_result result = ma_decoder_init_memory(bytes.data(), bytes.size(), &config, &decoder);
        result != MA_SUCCESS)
    {
        return fail(ErrorCode::ParseError,
                    std::format("{}: not a sound this build can read (WAV, MP3, FLAC, OGG Vorbis): {}", name,
                                ma_result_description(result)));
    }
    // The samples come from a resource of their own: with or without the global new tracking, they count as Audio.
    auto sound = std::make_shared<Sound>(Sound{.name = std::string{name},
                                               .loading = loading,
                                               .bytes = {},
                                               .samples = std::pmr::vector<float>{&impl.samplesMemory},
                                               .frames = 0,
                                               .info = {}});
    ma_format format = ma_format_unknown;
    ma_uint32 channels = 0;
    ma_uint32 outputRate = 0;
    static_cast<void>(ma_decoder_get_data_format(&decoder, &format, &channels, &outputRate, nullptr, 0));
    // What the decoder reports is its output (the mixing rate); the file's own rate is its backend's.
    ma_uint32 fileRate = outputRate;
    if (decoder.pBackend != nullptr)
    {
        ma_format fileFormat = ma_format_unknown;
        ma_uint32 fileChannels = 0;
        static_cast<void>(
            ma_data_source_get_data_format(decoder.pBackend, &fileFormat, &fileChannels, &fileRate, nullptr, 0));
    }
    ma_uint64 length = 0;
    static_cast<void>(ma_decoder_get_length_in_pcm_frames(&decoder, &length));
    sound->info = SoundInfo{.seconds = static_cast<double>(length) / static_cast<double>(rate),
                            .channels = channels,
                            .sampleRate = fileRate,
                            .loading = loading};
    if (channels == 0)
    {
        ma_decoder_uninit(&decoder);
        return fail(ErrorCode::ParseError, std::format("{}: the sound has no channels", name));
    }
    if (loading == SoundLoading::Decode)
    {
        // Read until the decoder runs dry: the length it reports up front may be 0 or an estimate (MP3).
        constexpr ma_uint64 c_chunkFrames = 4096;
        std::pmr::vector<float>& samples = sound->samples;
        samples.reserve(static_cast<std::size_t>(length) * channels);
        for (;;)
        {
            const std::size_t at = samples.size();
            samples.resize(at + static_cast<std::size_t>(c_chunkFrames) * channels);
            ma_uint64 read = 0;
            const ma_result result = ma_decoder_read_pcm_frames(&decoder, samples.data() + at, c_chunkFrames, &read);
            samples.resize(at + static_cast<std::size_t>(read) * channels);
            if (result != MA_SUCCESS || read < c_chunkFrames)
            {
                break;
            }
        }
        samples.shrink_to_fit();
        sound->frames = samples.size() / channels;
        sound->info.seconds = static_cast<double>(sound->frames) / static_cast<double>(rate);
        ma_decoder_uninit(&decoder);
        if (sound->frames == 0)
        {
            return fail(ErrorCode::ParseError, std::format("{}: the sound is empty", name));
        }
    }
    else
    {
        ma_decoder_uninit(&decoder);
        sound->bytes = std::move(bytes);
    }
    const SoundId id{impl.nextSound++};
    impl.sounds.emplace(id.value, std::move(sound));
    return id;
}

void AudioSystem::unloadSound(SoundId sound)
{
    Impl& impl = *m_impl;
    const auto found = impl.sounds.find(sound.value);
    if (found == impl.sounds.end())
    {
        return;
    }
    std::erase_if(impl.voices, [&](const auto& entry) { return entry.second.sound == found->second; });
    impl.sounds.erase(found);
}

Result<SoundInfo> AudioSystem::soundInfo(SoundId sound) const
{
    const auto found = m_impl->sounds.find(sound.value);
    if (found == m_impl->sounds.end())
    {
        return fail(ErrorCode::NotFound, "no such sound");
    }
    return found->second->info;
}

Result<VoiceId> AudioSystem::play(SoundId soundId, const PlayDesc& desc)
{
    const Memory::MemTagScope scope{Memory::MemTag::Audio};
    Impl& impl = *m_impl;
    const auto found = impl.sounds.find(soundId.value);
    if (found == impl.sounds.end())
    {
        return fail(ErrorCode::NotFound, "no such sound");
    }
    if (desc.bus == Bus::Master || desc.bus == Bus::Count)
    {
        return fail(ErrorCode::InvalidArgument, "a voice plays on the music, effects or ui bus");
    }
    if (!(desc.volume >= 0.0F) || !(desc.pitch > 0.0F) || !(desc.rolloff >= 0.0F) || !(desc.minDistance >= 0.0F) ||
        !(desc.maxDistance > desc.minDistance) || !(desc.fadeInSeconds >= 0.0F))
    {
        return fail(ErrorCode::InvalidArgument,
                    "volume, rolloff and minDistance must be ≥ 0, pitch > 0 and maxDistance > minDistance");
    }
    const Sound& sound = *found->second;
    Voice voice;
    voice.sound = found->second;
    voice.spatial = desc.spatial;
    ma_data_source* source = nullptr;
    if (sound.loading == SoundLoading::Decode)
    {
        voice.buffer = std::make_unique<ma_audio_buffer_ref>();
        if (const ma_result result = ma_audio_buffer_ref_init(ma_format_f32, sound.info.channels, sound.samples.data(),
                                                              sound.frames, voice.buffer.get());
            result != MA_SUCCESS)
        {
            voice.buffer.reset();
            return fail(ErrorCode::Unknown, std::format("{}: {}", sound.name, ma_result_description(result)));
        }
        source = voice.buffer.get();
    }
    else
    {
        ma_decoder_config config =
            ma_decoder_config_init(ma_format_f32, 0, ma_engine_get_sample_rate(impl.engine.get()));
        config.allocationCallbacks = impl.callbacks;
        voice.decoder = std::make_unique<ma_decoder>();
        if (const ma_result result =
                ma_decoder_init_memory(sound.bytes.data(), sound.bytes.size(), &config, voice.decoder.get());
            result != MA_SUCCESS)
        {
            voice.decoder.reset();
            return fail(ErrorCode::ParseError, std::format("{}: {}", sound.name, ma_result_description(result)));
        }
        source = voice.decoder.get();
    }
    voice.playing = std::make_unique<ma_sound>();
    const ma_uint32 flags = desc.spatial ? 0U : static_cast<ma_uint32>(MA_SOUND_FLAG_NO_SPATIALIZATION);
    if (const ma_result result =
            ma_sound_init_from_data_source(impl.engine.get(), source, flags,
                                           impl.groups[static_cast<std::size_t>(desc.bus)].get(), voice.playing.get());
        result != MA_SUCCESS)
    {
        voice.playing.reset();
        return fail(ErrorCode::Unknown, std::format("{}: {}", sound.name, ma_result_description(result)));
    }
    ma_sound* playing = voice.playing.get();
    ma_sound_set_looping(playing, desc.loop ? MA_TRUE : MA_FALSE);
    ma_sound_set_pitch(playing, desc.pitch);
    // The voice's volume is its fader's level (the sound's own volume stays 1), so fades and setVolume() are one thing.
    ma_sound_set_fade_in_milliseconds(playing, desc.fadeInSeconds > 0.0F ? 0.0F : desc.volume, desc.volume,
                                      fadeMilliseconds(desc.fadeInSeconds));
    if (desc.spatial)
    {
        const MaVector p = toMiniaudio(desc.position);
        ma_sound_set_position(playing, p.x, p.y, p.z);
        ma_sound_set_attenuation_model(playing, ma_attenuation_model_inverse);
        ma_sound_set_min_distance(playing, desc.minDistance);
        ma_sound_set_max_distance(playing, desc.maxDistance);
        ma_sound_set_rolloff(playing, desc.rolloff);
    }
    if (!impl.paused)
    {
        if (const ma_result result = ma_sound_start(playing); result != MA_SUCCESS)
        {
            return fail(ErrorCode::Unknown, std::format("{}: {}", sound.name, ma_result_description(result)));
        }
    }
    const VoiceId id{impl.nextVoice++};
    impl.voices.emplace(id.value, std::move(voice));
    return id;
}

void AudioSystem::stop(VoiceId voiceId, float fadeSeconds)
{
    Impl& impl = *m_impl;
    Voice* voice = impl.find(voiceId);
    if (voice == nullptr)
    {
        return;
    }
    // A paused voice can't play its fade, and a voice without one can go now.
    if (fadeSeconds <= 0.0F || impl.paused)
    {
        impl.voices.erase(voiceId.value);
        return;
    }
    voice->stopping = true;
    ma_sound_stop_with_fade_in_milliseconds(voice->playing.get(), fadeMilliseconds(fadeSeconds));
}

void AudioSystem::setVolume(VoiceId voiceId, float volume, float fadeSeconds)
{
    if (Voice* voice = m_impl->find(voiceId); voice != nullptr && !voice->stopping)
    {
        // -1: from where the fader is now, so a change in the middle of a fade doesn't jump.
        ma_sound_set_fade_in_milliseconds(voice->playing.get(), -1.0F, std::max(volume, 0.0F),
                                          fadeMilliseconds(fadeSeconds));
    }
}

void AudioSystem::setPosition(VoiceId voiceId, const Math::Vec3& position)
{
    if (Voice* voice = m_impl->find(voiceId); voice != nullptr && voice->spatial)
    {
        const MaVector p = toMiniaudio(position);
        ma_sound_set_position(voice->playing.get(), p.x, p.y, p.z);
    }
}

bool AudioSystem::isPlaying(VoiceId voiceId) const
{
    const Voice* voice = m_impl->find(voiceId);
    return voice != nullptr && !finished(*voice, m_impl->paused);
}

void AudioSystem::stopAll()
{
    m_impl->voices.clear();
}

void AudioSystem::setPaused(bool paused)
{
    Impl& impl = *m_impl;
    if (impl.paused == paused)
    {
        return;
    }
    impl.paused = paused;
    for (auto& [id, voice] : impl.voices)
    {
        if (voice.stopping)
        {
            continue; // fading out: update() lets it go
        }
        if (paused)
        {
            ma_sound_stop(voice.playing.get()); // keeps its cursor: ma_sound_start() goes on from there
        }
        else
        {
            ma_sound_start(voice.playing.get());
        }
    }
    if (paused)
    {
        // Voices that were fading out are done: a fade can't run while paused.
        std::erase_if(impl.voices, [](const auto& entry) { return entry.second.stopping; });
    }
}

bool AudioSystem::paused() const
{
    return m_impl->paused;
}

void AudioSystem::setListener(const Math::Vec3& position, const Math::Vec3& forward, const Math::Vec3& up)
{
    ma_engine* engine = m_impl->engine.get();
    const MaVector p = toMiniaudio(position);
    const MaVector f = toMiniaudio(forward);
    const MaVector u = toMiniaudio(up);
    ma_engine_listener_set_position(engine, 0, p.x, p.y, p.z);
    ma_engine_listener_set_direction(engine, 0, f.x, f.y, f.z);
    ma_engine_listener_set_world_up(engine, 0, u.x, u.y, u.z);
}

void AudioSystem::setBusVolume(Bus bus, float volume)
{
    if (bus == Bus::Count)
    {
        return;
    }
    Impl& impl = *m_impl;
    const float clamped = std::clamp(std::isfinite(volume) ? volume : 0.0F, 0.0F, 1.0F);
    const auto index = static_cast<std::size_t>(bus);
    impl.busVolumes[index] = clamped;
    if (bus == Bus::Master)
    {
        ma_engine_set_volume(impl.engine.get(), clamped);
    }
    else
    {
        ma_sound_group_set_volume(impl.groups[index].get(), clamped);
    }
}

float AudioSystem::busVolume(Bus bus) const
{
    return bus == Bus::Count ? 0.0F : m_impl->busVolumes[static_cast<std::size_t>(bus)];
}

void AudioSystem::update()
{
    Impl& impl = *m_impl;
    std::erase_if(impl.voices, [&](const auto& entry) { return finished(entry.second, impl.paused); });
}

std::size_t AudioSystem::readFrames(std::span<float> interleaved)
{
    Impl& impl = *m_impl;
    if (impl.output != AudioOutput::Manual)
    {
        return 0;
    }
    const ma_uint32 channels = ma_engine_get_channels(impl.engine.get());
    ma_uint64 read = 0;
    static_cast<void>(
        ma_engine_read_pcm_frames(impl.engine.get(), interleaved.data(), interleaved.size() / channels, &read));
    return static_cast<std::size_t>(read);
}

AudioStats AudioSystem::stats() const
{
    const Impl& impl = *m_impl;
    std::size_t live = 0;
    for (const auto& [id, voice] : impl.voices)
    {
        live += finished(voice, impl.paused) ? 0 : 1;
    }
    return AudioStats{.sounds = impl.sounds.size(),
                      .voices = live,
                      .output = impl.output,
                      .sampleRate = ma_engine_get_sample_rate(impl.engine.get()),
                      .channels = ma_engine_get_channels(impl.engine.get())};
}
} // namespace Meow2::Audio
