/// @file
/// @brief AudioSystem over miniaudio: its engine (node graph and mixer), one sound group per bus with its effects, and
///        our own sounds.
///
/// miniaudio is built without its resource manager (cmake/Meow2External.cmake), so sounds are kept here:
/// - a **decoded** sound is the whole file decoded once into 32-bit float samples at the mixing rate, and each voice
///   reads it through its own `ma_audio_buffer_ref` (no copy);
/// - a **streamed** sound keeps the file's bytes, and each voice decodes them with its own `ma_decoder` as it plays,
///   on the mixing thread.
/// Each voice is an `ma_sound` over that data source, in its bus's sound group. Each bus is a sound group whose
/// output runs through its effect nodes (low-pass, high-pass, delay, reverb) into the master group, and the master
/// group through its own into the engine's endpoint. A bus's fade and ducking are its group's fader, moved by
/// update(); its volume setting is the group's volume. miniaudio's sound graph is safe to
/// change from one thread while its mixing thread reads it, which is how the main thread starts and stops voices.

#include <Meow2/Audio/AudioSystem.h>
#include <Meow2/Core/Memory/GlobalTracking.h>
#include <Meow2/Core/Memory/MemTag.h>
#include <Meow2/Core/Memory/TaggedResource.h>

#include <extras/nodes/ma_reverb_node/ma_reverb_node.h>
#include <miniaudio.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <format>
#include <limits>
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

/// @brief A level on its way from one value to another, on a clock its owner picks.
struct Fade
{
    float from = 1.0F;   ///< The level it started from.
    float to = 1.0F;     ///< The level it goes to.
    double start = 0.0;  ///< When it started, seconds.
    double length = 0.0; ///< How long it takes, seconds (0: at once).

    /// @brief The level at a time.
    [[nodiscard]] float at(double now) const
    {
        if (length <= 0.0 || now >= start + length)
        {
            return to;
        }
        const double t = std::clamp((now - start) / length, 0.0, 1.0);
        return static_cast<float>(static_cast<double>(from) +
                                  (static_cast<double>(to) - static_cast<double>(from)) * t);
    }

    /// @brief Goes from the level it has now to another.
    void go(float level, double now, float seconds)
    {
        from = at(now);
        to = level;
        start = now;
        length = seconds > 0.0F ? static_cast<double>(seconds) : 0.0;
    }
};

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
    Bus bus = Bus::Effects;                      ///< The bus it mixes into.
    Fade volume{};                               ///< Its fader's level, on its own clock (heardSeconds()).
    float pitch = 1.0F;                          ///< Its playback speed.
    bool loop = false;                           ///< Whether it loops.
    bool spatial = false;                        ///< Has a position.
    bool planar = false;                         ///< 2D: panned and attenuated by us (applyPlanar()), not by miniaudio.
    bool stopping = false;                       ///< stop() was called: finished once miniaudio has stopped it.
    Math::Vec3 position{};                       ///< Where it is (spatial).
    float minDistance = 1.0F;                    ///< Attenuation (planar voices; miniaudio keeps the others').
    float maxDistance = 50.0F;                   ///< Attenuation (planar voices).
    float rolloff = 1.0F;                        ///< Attenuation (planar voices).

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

/// @brief How long a voice has been heard, in seconds: a clock that stands still while the voice is paused.
///
/// The only progress of a voice miniaudio keeps in an atomic. Its cursor (ma_sound_get_cursor_*) and its fader's level
/// (ma_sound_get_current_fade_volume()) are plain values the mixing thread writes, so reading them here is a data race.
double heardSeconds(const Voice& voice, ma_uint32 rate)
{
    return static_cast<double>(ma_sound_get_time_in_pcm_frames(voice.playing.get())) / static_cast<double>(rate);
}

/// @brief How far into its sound a voice is, in seconds: what was heard at its pitch, wrapped at the end of a loop.
double positionSeconds(const Voice& voice, ma_uint32 rate)
{
    const double played = heardSeconds(voice, rate) * static_cast<double>(voice.pitch);
    const double length = voice.sound->info.seconds;
    if (length <= 0.0)
    {
        return played; // a format that doesn't say how long it is
    }
    return voice.loop ? std::fmod(played, length) : std::min(played, length);
}

/// @brief Inverse-distance attenuation, as miniaudio computes it for spatial voices, for planar ones.
float inverseAttenuation(float distance, float minDistance, float maxDistance, float rolloff)
{
    const float nearest = std::max(minDistance, 1e-3F);
    const float clamped = std::clamp(distance, nearest, std::max(maxDistance, nearest));
    return nearest / (nearest + rolloff * (clamped - nearest));
}

/// @brief Order of the filters: 2 (12 dB per octave), gentle enough to sound natural, steep enough to hear.
constexpr ma_uint32 c_filterOrder = 2;

/// @brief Longest echo delay, seconds (BusMix::echoDelay's range).
constexpr float c_maxEchoDelay = 2.0F;

/// @brief A BusMix with every value in its documented range (and a bus that can't duck under itself).
BusMix clampedMix(Bus bus, BusMix mix)
{
    const auto clamp = [](float value, float low, float high)
    {
        return std::clamp(std::isfinite(value) ? value : low, low, high);
    };
    if (duckBus(mix.duckedBy) == bus)
    {
        mix.duckedBy = DuckBy::None;
    }
    mix.duckVolume = clamp(mix.duckVolume, 0.0F, 1.0F);
    mix.duckAttack = clamp(mix.duckAttack, 0.0F, 10.0F);
    mix.duckRelease = clamp(mix.duckRelease, 0.0F, 10.0F);
    mix.lowPassCutoff = clamp(mix.lowPassCutoff, 10.0F, 20000.0F);
    mix.highPassCutoff = clamp(mix.highPassCutoff, 10.0F, 20000.0F);
    mix.echoDelay = clamp(mix.echoDelay, 0.01F, c_maxEchoDelay);
    mix.echoDecay = clamp(mix.echoDecay, 0.0F, 0.95F);
    mix.echoWet = clamp(mix.echoWet, 0.0F, 1.0F);
    mix.reverbRoomSize = clamp(mix.reverbRoomSize, 0.0F, 1.0F);
    mix.reverbDamping = clamp(mix.reverbDamping, 0.0F, 1.0F);
    mix.reverbWet = clamp(mix.reverbWet, 0.0F, 1.0F);
    return mix;
}

/// @brief A bus: its sound group, its fade and ducking, and its effect nodes (each only while switched on).
struct BusState
{
    std::unique_ptr<ma_sound_group> group;  ///< Its voices mix here (the master group: the other buses do).
    BusMix mix{};                           ///< Ducking and effects, as set.
    Fade fade{};                            ///< fadeBus(), on the mixer's clock.
    float duck = 1.0F;                      ///< The ducking multiplier now (1: not ducked).
    bool ducking = false;                   ///< Its trigger bus has a voice playing.
    float applied = 1.0F;                   ///< The level last given to the group's fader.
    std::unique_ptr<ma_lpf_node> lowPass;   ///< mix.lowPass.
    std::unique_ptr<ma_hpf_node> highPass;  ///< mix.highPass.
    std::unique_ptr<ma_delay_node> echo;    ///< mix.echo (its delay is fixed when made).
    std::unique_ptr<ma_reverb_node> reverb; ///< mix.reverb (mono or stereo outputs only).
    ma_uint32 echoFrames = 0;               ///< The delay `echo` was made with.
};
} // namespace

/// @brief The library objects (each at a fixed address: miniaudio keeps pointers to them) and our sounds and voices.
struct AudioSystem::Impl
{
    Log::Logger& log;
    ma_allocation_callbacks callbacks = allocationCallbacks();
    /// @brief The hooks for calls that take a pointer to them (node init and uninit): null without memory tracking.
    /// miniaudio's ma_malloc() returns null for a struct without onMalloc instead of using malloc, so an all-null
    /// struct (Release, sanitizer builds) would fail every such allocation. Configs copy the struct, which does fall
    /// back.
    [[nodiscard]] const ma_allocation_callbacks* hooks() const
    {
        return callbacks.onMalloc != nullptr ? &callbacks : nullptr;
    }
    std::unique_ptr<ma_context> context;    ///< Silent only: a context with miniaudio's null backend.
    std::unique_ptr<ma_engine> engine;      ///< The mixer and the output.
    std::array<BusState, c_busCount> buses; ///< By Bus: Master's group feeds the endpoint, the others feed Master's.
    std::array<float, c_busCount> busVolumes{1.0F, 1.0F, 1.0F, 1.0F, 1.0F};
    /// @brief Decoded samples, counted under MemTag::Audio; declared before the sounds, so it outlives them.
    Memory::TaggedResource samplesMemory{Memory::globalTracker(), Memory::MemTag::Audio};
    std::unordered_map<std::uint64_t, std::shared_ptr<const Sound>> sounds;
    std::unordered_map<std::uint64_t, Voice> voices;
    std::uint64_t nextSound = 1;
    std::uint64_t nextVoice = 1;
    AudioOutput output = AudioOutput::Device;
    bool paused = false;
    Math::Vec3 listener{};     ///< setListener()'s position (planar voices, distances).
    float planarWidth = 10.0F; ///< setPlanarWidth().
    double lastUpdate = 0.0;   ///< update()'s last time on the mixer's clock.
    bool reverbWarned = false; ///< The "no reverb with this many channels" warning was given.

    explicit Impl(Log::Logger& logger)
        : log(logger)
    {
    }

    Impl(const Impl&) = delete;
    Impl& operator=(const Impl&) = delete;

    ~Impl()
    {
        voices.clear(); // out of the graph before the groups and the engine go
        // The buses before Master (they feed it), each group before the effects it feeds.
        for (std::size_t bus = c_busCount; bus-- > 0;)
        {
            BusState& state = buses[bus];
            if (state.group)
            {
                ma_sound_group_uninit(state.group.get());
            }
            freeEffects(state);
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

    /// @brief The mixer's clock in seconds: frames mixed so far (also in Manual, as frames are read).
    [[nodiscard]] double clock() const
    {
        return static_cast<double>(ma_engine_get_time_in_pcm_frames(engine.get())) /
               static_cast<double>(ma_engine_get_sample_rate(engine.get()));
    }

    /// @brief Where a bus's last node feeds: the engine's endpoint for Master, Master's group for the others.
    [[nodiscard]] ma_node* destination(std::size_t bus)
    {
        return bus == 0 ? ma_engine_get_endpoint(engine.get()) : static_cast<ma_node*>(buses[0].group.get());
    }

    /// @brief Frees a bus's effect nodes (they must be out of its chain already, or the system going away).
    void freeEffects(BusState& state)
    {
        // Uninitialising a node detaches it, and waits for the mixer to finish any read of it.
        if (state.lowPass)
        {
            ma_lpf_node_uninit(state.lowPass.get(), hooks());
            state.lowPass.reset();
        }
        if (state.highPass)
        {
            ma_hpf_node_uninit(state.highPass.get(), hooks());
            state.highPass.reset();
        }
        if (state.echo)
        {
            ma_delay_node_uninit(state.echo.get(), hooks());
            state.echo.reset();
        }
        if (state.reverb)
        {
            ma_reverb_node_uninit(state.reverb.get(), hooks());
            state.reverb.reset();
        }
        state.echoFrames = 0;
    }

    /// @brief Whether a bus's switched-on effects match its nodes (else its chain is rebuilt).
    [[nodiscard]] bool sameShape(const BusState& state, const BusMix& mix) const
    {
        return mix.lowPass == (state.lowPass != nullptr) && mix.highPass == (state.highPass != nullptr) &&
               mix.echo == (state.echo != nullptr) && (!mix.echo || echoFrames(mix) == state.echoFrames) &&
               (mix.reverb && reverbPossible()) == (state.reverb != nullptr);
    }

    [[nodiscard]] ma_uint32 echoFrames(const BusMix& mix) const
    {
        return static_cast<ma_uint32>(
            std::lround(static_cast<double>(mix.echoDelay) * ma_engine_get_sample_rate(engine.get())));
    }

    /// @brief verblib only handles mono and stereo.
    [[nodiscard]] bool reverbPossible() const
    {
        return ma_engine_get_channels(engine.get()) <= 2;
    }

    /// @brief Makes a bus's effect nodes for its mix and links group → effects → destination. While it's done the
    ///        group feeds the destination directly, so the mixer never reads a half-made chain.
    void rebuildEffects(std::size_t bus, const BusMix& mix)
    {
        BusState& state = buses[bus];
        ma_node* group = state.group.get();
        ma_node* out = destination(bus);
        static_cast<void>(ma_node_attach_output_bus(group, 0, out, 0)); // around the old chain first
        freeEffects(state);
        ma_node_graph* graph = ma_engine_get_node_graph(engine.get());
        const ma_uint32 channels = ma_engine_get_channels(engine.get());
        const ma_uint32 rate = ma_engine_get_sample_rate(engine.get());
        std::vector<ma_node*> chain;
        if (mix.lowPass)
        {
            const ma_lpf_node_config config =
                ma_lpf_node_config_init(channels, rate, static_cast<double>(mix.lowPassCutoff), c_filterOrder);
            state.lowPass = std::make_unique<ma_lpf_node>();
            if (ma_lpf_node_init(graph, &config, hooks(), state.lowPass.get()) == MA_SUCCESS)
            {
                chain.push_back(state.lowPass.get());
            }
            else
            {
                MEOW2_LOG_WARN(log, "Audio: the low-pass filter on bus {} couldn't be made; left out",
                               busName(static_cast<Bus>(bus)));
                state.lowPass.reset();
            }
        }
        if (mix.highPass)
        {
            const ma_hpf_node_config config =
                ma_hpf_node_config_init(channels, rate, static_cast<double>(mix.highPassCutoff), c_filterOrder);
            state.highPass = std::make_unique<ma_hpf_node>();
            if (ma_hpf_node_init(graph, &config, hooks(), state.highPass.get()) == MA_SUCCESS)
            {
                chain.push_back(state.highPass.get());
            }
            else
            {
                MEOW2_LOG_WARN(log, "Audio: the high-pass filter on bus {} couldn't be made; left out",
                               busName(static_cast<Bus>(bus)));
                state.highPass.reset();
            }
        }
        if (mix.echo)
        {
            const ma_uint32 frames = std::max<ma_uint32>(echoFrames(mix), 1);
            const ma_delay_node_config config = ma_delay_node_config_init(channels, rate, frames, mix.echoDecay);
            state.echo = std::make_unique<ma_delay_node>();
            if (ma_delay_node_init(graph, &config, hooks(), state.echo.get()) == MA_SUCCESS)
            {
                ma_delay_node_set_wet(state.echo.get(), mix.echoWet);
                ma_delay_node_set_dry(state.echo.get(), 1.0F);
                state.echoFrames = echoFrames(mix);
                chain.push_back(state.echo.get());
            }
            else
            {
                MEOW2_LOG_WARN(log, "Audio: the echo on bus {} couldn't be made; left out",
                               busName(static_cast<Bus>(bus)));
                state.echo.reset();
            }
        }
        if (mix.reverb && reverbPossible())
        {
            ma_reverb_node_config config = ma_reverb_node_config_init(channels, rate);
            config.roomSize = mix.reverbRoomSize;
            config.damping = mix.reverbDamping;
            config.wetVolume = mix.reverbWet / verblib_scalewet; // verblib scales by 3: 1 is its full wet level
            config.dryVolume = 1.0F / verblib_scaledry;          // ... and the dry by 2: the dry at its own level
            state.reverb = std::make_unique<ma_reverb_node>();
            if (ma_reverb_node_init(graph, &config, hooks(), state.reverb.get()) == MA_SUCCESS)
            {
                chain.push_back(state.reverb.get());
            }
            else
            {
                MEOW2_LOG_WARN(log, "Audio: the reverb on bus {} couldn't be made; left out",
                               busName(static_cast<Bus>(bus)));
                state.reverb.reset();
            }
        }
        else if (mix.reverb && !reverbWarned)
        {
            reverbWarned = true;
            MEOW2_LOG_WARN(log, "Audio: reverb needs a mono or stereo output; left out with {} channels",
                           ma_engine_get_channels(engine.get()));
        }
        // From the end back: each node feeds the next before anything feeds it.
        ma_node* next = out;
        for (auto node = chain.rbegin(); node != chain.rend(); ++node)
        {
            static_cast<void>(ma_node_attach_output_bus(*node, 0, next, 0));
            next = *node;
        }
        if (next != out)
        {
            static_cast<void>(ma_node_attach_output_bus(group, 0, next, 0));
        }
    }

    /// @brief Changes a bus's effect settings in place (the same effects switched on). miniaudio's own setters are
    /// plain
    ///        writes the mixer picks up on its next read, as its documentation does it.
    void tuneEffects(BusState& state, const BusMix& mix)
    {
        const ma_uint32 channels = ma_engine_get_channels(engine.get());
        const ma_uint32 rate = ma_engine_get_sample_rate(engine.get());
        if (state.lowPass)
        {
            const ma_lpf_config config = ma_lpf_config_init(ma_format_f32, channels, rate,
                                                            static_cast<double>(mix.lowPassCutoff), c_filterOrder);
            static_cast<void>(ma_lpf_node_reinit(&config, state.lowPass.get()));
        }
        if (state.highPass)
        {
            const ma_hpf_config config = ma_hpf_config_init(ma_format_f32, channels, rate,
                                                            static_cast<double>(mix.highPassCutoff), c_filterOrder);
            static_cast<void>(ma_hpf_node_reinit(&config, state.highPass.get()));
        }
        if (state.echo)
        {
            ma_delay_node_set_decay(state.echo.get(), mix.echoDecay);
            ma_delay_node_set_wet(state.echo.get(), mix.echoWet);
        }
        if (state.reverb)
        {
            verblib_set_room_size(&state.reverb->reverb, mix.reverbRoomSize);
            verblib_set_damping(&state.reverb->reverb, mix.reverbDamping);
            verblib_set_wet(&state.reverb->reverb, mix.reverbWet / verblib_scalewet);
        }
    }

    /// @brief Pans and attenuates a planar (2D) voice from the listener: pan by X, distance in the XY plane.
    void applyPlanar(Voice& voice) const
    {
        if (!voice.planar)
        {
            return;
        }
        const float dx = voice.position.x - listener.x;
        const float dy = voice.position.y - listener.y;
        const float distance = std::sqrt(dx * dx + dy * dy);
        ma_sound_set_pan(voice.playing.get(), std::clamp(dx / planarWidth, -1.0F, 1.0F));
        ma_sound_set_volume(voice.playing.get(),
                            inverseAttenuation(distance, voice.minDistance, voice.maxDistance, voice.rolloff));
    }

    /// @brief Whether any voice on a bus is playing now (not finished, not fading out): what ducks other buses.
    [[nodiscard]] bool anyPlaying(Bus bus) const
    {
        return std::ranges::any_of(voices,
                                   [&](const auto& entry)
                                   {
                                       const Voice& voice = entry.second;
                                       return voice.bus == bus && !voice.stopping && !finished(voice, paused);
                                   });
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
    // Master first (into the endpoint), then the others into it.
    for (std::size_t bus = 0; bus < c_busCount; ++bus)
    {
        auto group = std::make_unique<ma_sound_group>();
        ma_sound_group* parent = bus == 0 ? nullptr : impl->buses[0].group.get();
        if (const ma_result result = ma_sound_group_init(impl->engine.get(), 0, parent, group.get());
            result != MA_SUCCESS)
        {
            return fail(ErrorCode::OutOfMemory,
                        std::format("audio: a bus can't be made ({})", ma_result_description(result)));
        }
        impl->buses[bus].group = std::move(group);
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
    voice.bus = desc.bus;
    voice.pitch = desc.pitch;
    voice.loop = desc.loop;
    voice.spatial = desc.spatial;
    voice.planar = desc.spatial && desc.planar;
    voice.position = desc.position;
    voice.minDistance = desc.minDistance;
    voice.maxDistance = desc.maxDistance;
    voice.rolloff = desc.rolloff;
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
    // Planar voices are placed by us (applyPlanar()): miniaudio's 3D would count their depth from the camera.
    const ma_uint32 flags = desc.spatial && !desc.planar ? 0U : static_cast<ma_uint32>(MA_SOUND_FLAG_NO_SPATIALIZATION);
    if (const ma_result result = ma_sound_init_from_data_source(
            impl.engine.get(), source, flags, impl.buses[static_cast<std::size_t>(desc.bus)].group.get(),
            voice.playing.get());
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
    voice.volume = {.from = 0.0F, .to = desc.volume, .start = 0.0, .length = static_cast<double>(desc.fadeInSeconds)};
    impl.applyPlanar(voice);
    if (desc.spatial && !desc.planar)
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
    voice->volume.go(0.0F, heardSeconds(*voice, ma_engine_get_sample_rate(impl.engine.get())), fadeSeconds);
    ma_sound_stop_with_fade_in_milliseconds(voice->playing.get(), fadeMilliseconds(fadeSeconds));
}

void AudioSystem::setVolume(VoiceId voiceId, float volume, float fadeSeconds)
{
    if (Voice* voice = m_impl->find(voiceId); voice != nullptr && !voice->stopping)
    {
        // -1: from where the fader is now, so a change in the middle of a fade doesn't jump.
        ma_sound_set_fade_in_milliseconds(voice->playing.get(), -1.0F, std::max(volume, 0.0F),
                                          fadeMilliseconds(fadeSeconds));
        voice->volume.go(std::max(volume, 0.0F), heardSeconds(*voice, ma_engine_get_sample_rate(m_impl->engine.get())),
                         fadeSeconds);
    }
}

void AudioSystem::setPosition(VoiceId voiceId, const Math::Vec3& position)
{
    if (Voice* voice = m_impl->find(voiceId); voice != nullptr && voice->spatial)
    {
        voice->position = position;
        if (voice->planar)
        {
            m_impl->applyPlanar(*voice);
            return;
        }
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
    m_impl->listener = position;
    for (auto& [id, voice] : m_impl->voices)
    {
        m_impl->applyPlanar(voice);
    }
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
    ma_sound_group_set_volume(impl.buses[index].group.get(), clamped);
}

float AudioSystem::busVolume(Bus bus) const
{
    return bus == Bus::Count ? 0.0F : m_impl->busVolumes[static_cast<std::size_t>(bus)];
}

void AudioSystem::update()
{
    Impl& impl = *m_impl;
    std::erase_if(impl.voices, [&](const auto& entry) { return finished(entry.second, impl.paused); });
    const double now = impl.clock();
    const double elapsed = std::max(now - impl.lastUpdate, 0.0);
    impl.lastUpdate = now;
    for (std::size_t index = 0; index < c_busCount; ++index)
    {
        BusState& state = impl.buses[index];
        const Bus trigger = duckBus(state.mix.duckedBy);
        // Paused, nothing plays: the ducking stays where it is until the game goes on.
        if (!impl.paused)
        {
            state.ducking = trigger != Bus::Count && impl.anyPlaying(trigger);
            const float target = state.ducking ? state.mix.duckVolume : 1.0F;
            const float seconds = target < state.duck ? state.mix.duckAttack : state.mix.duckRelease;
            // A linear ramp over the full range (1 → duckVolume) in `seconds`, whatever the distance left.
            const float range = std::max(1.0F - state.mix.duckVolume, 1e-3F);
            const float step =
                seconds > 0.0F ? static_cast<float>(elapsed) * range / seconds : std::numeric_limits<float>::max();
            state.duck =
                state.duck < target ? std::min(state.duck + step, target) : std::max(state.duck - step, target);
        }
        const float level = state.fade.at(now) * state.duck;
        if (std::abs(level - state.applied) > 1e-5F)
        {
            // The fader ramps from where it is over about a frame, so a moving level doesn't click.
            const auto ramp = static_cast<ma_uint64>(std::clamp(elapsed * 1000.0, 0.0, 100.0));
            ma_sound_group_set_fade_in_milliseconds(state.group.get(), -1.0F, level, ramp);
            state.applied = level;
        }
    }
}

void AudioSystem::fadeBus(Bus bus, float level, float fadeSeconds)
{
    if (bus == Bus::Count)
    {
        return;
    }
    Impl& impl = *m_impl;
    BusState& state = impl.buses[static_cast<std::size_t>(bus)];
    state.fade.go(std::clamp(std::isfinite(level) ? level : 0.0F, 0.0F, 1.0F), impl.clock(), fadeSeconds);
}

float AudioSystem::busLevel(Bus bus) const
{
    if (bus == Bus::Count)
    {
        return 0.0F;
    }
    const BusState& state = m_impl->buses[static_cast<std::size_t>(bus)];
    return state.fade.at(m_impl->clock()) * state.duck;
}

bool AudioSystem::busDucked(Bus bus) const
{
    return bus != Bus::Count && m_impl->buses[static_cast<std::size_t>(bus)].ducking;
}

void AudioSystem::setBusMix(Bus bus, const BusMix& mix)
{
    if (bus == Bus::Count)
    {
        return;
    }
    const Memory::MemTagScope scope{Memory::MemTag::Audio};
    Impl& impl = *m_impl;
    const auto index = static_cast<std::size_t>(bus);
    BusState& state = impl.buses[index];
    const BusMix clamped = clampedMix(bus, mix);
    if (impl.sameShape(state, clamped))
    {
        impl.tuneEffects(state, clamped);
    }
    else
    {
        impl.rebuildEffects(index, clamped);
    }
    state.mix = clamped;
}

BusMix AudioSystem::busMix(Bus bus) const
{
    return bus == Bus::Count ? BusMix{} : m_impl->buses[static_cast<std::size_t>(bus)].mix;
}

void AudioSystem::setPlanarWidth(float metres)
{
    if (!(metres > 0.0F) || !std::isfinite(metres))
    {
        return;
    }
    m_impl->planarWidth = metres;
    for (auto& [id, voice] : m_impl->voices)
    {
        m_impl->applyPlanar(voice);
    }
}

float AudioSystem::planarWidth() const
{
    return m_impl->planarWidth;
}

std::vector<VoiceInfo> AudioSystem::voices() const
{
    const Impl& impl = *m_impl;
    const ma_uint32 rate = ma_engine_get_sample_rate(impl.engine.get());
    std::vector<VoiceInfo> list;
    list.reserve(impl.voices.size());
    for (const auto& [id, voice] : impl.voices)
    {
        if (finished(voice, impl.paused))
        {
            continue;
        }
        const float dx = voice.position.x - impl.listener.x;
        const float dy = voice.position.y - impl.listener.y;
        const float dz = voice.planar ? 0.0F : voice.position.z - impl.listener.z;
        list.push_back(VoiceInfo{.id = VoiceId{id},
                                 .sound = voice.sound->name,
                                 .bus = voice.bus,
                                 .volume = voice.volume.at(heardSeconds(voice, rate)),
                                 .pitch = voice.pitch,
                                 .loop = voice.loop,
                                 .spatial = voice.spatial,
                                 .planar = voice.planar,
                                 .stopping = voice.stopping,
                                 .position = voice.position,
                                 .distance = voice.spatial ? std::sqrt(dx * dx + dy * dy + dz * dz) : 0.0F,
                                 .seconds = positionSeconds(voice, rate),
                                 .lengthSeconds = voice.sound->info.seconds});
    }
    std::ranges::sort(list, {}, [](const VoiceInfo& info) { return info.id.value; });
    return list;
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
