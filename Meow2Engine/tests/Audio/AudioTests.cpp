/// @file
/// @brief Tests for the audio module (#282): AudioSystem on its Manual output (no device, no thread: the test mixes),
///        sound settings, the audio components in scene files, and AudioScene playing a scene's sources.
///        Sounds are WAV files made by the tests. Skipped in a build without sound (MEOW2_AUDIO_BACKEND=None).

#include <Meow2/Assets/AssetManager.h>
#include <Meow2/Assets/SceneFile.h>
#include <Meow2/Assets/Sound/SoundGroup.h>
#include <Meow2/Assets/Sound/SoundSettings.h>
#include <Meow2/Audio/AudioComponents.h>
#include <Meow2/Audio/AudioScene.h>
#include <Meow2/Audio/AudioSystem.h>
#include <Meow2/Audio/SoundBank.h>
#include <Meow2/Core/Id/UuidGenerator.h>
#include <Meow2/Core/Jobs/JobSystem.h>
#include <Meow2/Core/Log/LogSystem.h>
#include <Meow2/Core/Memory/GlobalTracking.h>
#include <Meow2/Core/Platform.h>
#include <Meow2/Math/Random.h>
#include <Meow2/Platform/FileSystem/FileSystem.h>
#include <Meow2/Scene/Camera.h>
#include <Meow2/Scene/ComponentRegistry.h>
#include <Meow2/Scene/Environment.h>
#include <Meow2/Scene/Scene.h>
#include <Meow2/Scene/TransformHierarchy.h>

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <format>
#include <functional>
#include <memory>
#include <memory_resource>
#include <numbers>
#include <set>
#include <span>
#include <string>
#include <thread>
#include <vector>

namespace
{
using namespace Meow2;
using namespace Meow2::Audio;
namespace fs = std::filesystem;

constexpr std::uint32_t c_rate = 48000;
constexpr std::uint32_t c_channels = 2;

/// @brief A 16-bit PCM WAV file: `frames` frames of `channels` channels at `rate` Hz, each sample from `sample`
///        (frame, channel) in -1..1.
std::vector<std::byte> makeWav(std::uint32_t frames, std::uint32_t channels, std::uint32_t rate,
                               const std::function<float(std::uint32_t, std::uint32_t)>& sample)
{
    std::vector<std::byte> bytes;
    const auto put = [&bytes](std::uint32_t value, int size)
    {
        for (int i = 0; i < size; ++i)
        {
            bytes.push_back(static_cast<std::byte>((value >> (8 * i)) & 0xFFU));
        }
    };
    const auto tag = [&bytes](const char* text)
    {
        for (int i = 0; i < 4; ++i)
        {
            bytes.push_back(static_cast<std::byte>(text[i]));
        }
    };
    const std::uint32_t dataBytes = frames * channels * 2;
    tag("RIFF");
    put(36 + dataBytes, 4);
    tag("WAVE");
    tag("fmt ");
    put(16, 4);
    put(1, 2); // PCM
    put(channels, 2);
    put(rate, 4);
    put(rate * channels * 2, 4);
    put(channels * 2, 2);
    put(16, 2);
    tag("data");
    put(dataBytes, 4);
    for (std::uint32_t frame = 0; frame < frames; ++frame)
    {
        for (std::uint32_t channel = 0; channel < channels; ++channel)
        {
            const float value = std::clamp(sample(frame, channel), -1.0F, 1.0F);
            put(static_cast<std::uint32_t>(static_cast<std::uint16_t>(static_cast<std::int16_t>(value * 32767.0F))), 2);
        }
    }
    return bytes;
}

/// @brief A mono WAV holding one value (a constant signal: easy to check after mixing).
std::vector<std::byte> constantWav(std::uint32_t frames, float value, std::uint32_t rate = c_rate)
{
    return makeWav(frames, 1, rate, [value](std::uint32_t, std::uint32_t) { return value; });
}

/// @brief A mono 440 Hz sine WAV.
std::vector<std::byte> sineWav(std::uint32_t frames, std::uint32_t rate = c_rate)
{
    return makeWav(frames, 1, rate, [rate](std::uint32_t frame, std::uint32_t)
                   { return 0.5F * static_cast<float>(std::sin(2.0 * std::numbers::pi * 440.0 * frame / rate)); });
}

/// @brief Root mean square of one channel of interleaved stereo samples.
float rms(const std::vector<float>& samples, std::uint32_t channel)
{
    double sum = 0.0;
    std::size_t count = 0;
    for (std::size_t i = channel; i < samples.size(); i += c_channels)
    {
        const double sample = static_cast<double>(samples[i]);
        sum += sample * sample;
        ++count;
    }
    return count == 0 ? 0.0F : static_cast<float>(std::sqrt(sum / static_cast<double>(count)));
}

/// @brief An AudioSystem on the Manual output: the test pulls the mix with read().
class AudioSystemTest : public ::testing::Test
{
protected:
    void SetUp() override
    {
        if (!audioAvailable())
        {
            GTEST_SKIP() << "this build has no sound";
        }
        Result<std::unique_ptr<AudioSystem>> audio =
            AudioSystem::create(m_log, {.output = AudioOutput::Manual, .sampleRate = c_rate, .channels = c_channels});
        ASSERT_TRUE(audio) << audio.error().message;
        m_audio = std::move(*audio);
    }

    /// @brief Mixes the next `frames` frames (interleaved stereo).
    std::vector<float> read(std::size_t frames)
    {
        std::vector<float> samples(frames * c_channels, -9.0F);
        const std::size_t written = m_audio->readFrames(samples);
        EXPECT_EQ(written, frames);
        return samples;
    }

    /// @brief Loads a sound, failing the test if it can't be.
    SoundId load(std::vector<std::byte> bytes, SoundLoading loading = SoundLoading::Decode)
    {
        Result<SoundId> sound = m_audio->loadSound("test.wav", std::move(bytes), loading);
        EXPECT_TRUE(sound) << (sound ? "" : sound.error().message);
        return sound.value_or(SoundId{});
    }

    Log::LogSystem m_logSystem{{.appName = "Test", .directory = {}, .console = false}};
    Log::Logger m_log{m_logSystem.createLogger("Engine")};
    std::unique_ptr<AudioSystem> m_audio;
};
} // namespace

// T1: the Manual output mixes a playing voice into the caller's buffer, silence otherwise; a finished voice is gone.
TEST_F(AudioSystemTest, ManualOutputMixesSound)
{
    EXPECT_EQ(m_audio->stats().output, AudioOutput::Manual);
    EXPECT_EQ(m_audio->stats().sampleRate, c_rate);
    const std::vector<float> silence = read(256);
    EXPECT_TRUE(std::ranges::all_of(silence, [](float s) { return s == 0.0F; }));

    const SoundId sound = load(constantWav(2400, 0.5F));
    const Result<VoiceId> voice = m_audio->play(sound, {.bus = Bus::Effects});
    ASSERT_TRUE(voice) << voice.error().message;
    EXPECT_TRUE(m_audio->isPlaying(*voice));
    const std::vector<float> mixed = read(1024);
    EXPECT_NEAR(rms(mixed, 0), 0.5F, 0.05F); // mono heard the same in both ears
    EXPECT_NEAR(rms(mixed, 1), 0.5F, 0.05F);

    static_cast<void>(read(4096)); // past its end
    m_audio->update();
    EXPECT_FALSE(m_audio->isPlaying(*voice));
    EXPECT_EQ(m_audio->stats().voices, 0U);
    EXPECT_EQ(rms(read(256), 0), 0.0F);
}

// T2: a WAV is decoded or streamed, reports its own format, plays either way; bytes that aren't a sound are refused.
TEST_F(AudioSystemTest, DecodesAndStreamsFormats)
{
    const SoundId decoded = load(sineWav(4410, 44100), SoundLoading::Decode);
    const SoundId streamed = load(sineWav(4410, 44100), SoundLoading::Stream);
    for (const auto& [sound, loading] : {std::pair{decoded, SoundLoading::Decode}, {streamed, SoundLoading::Stream}})
    {
        const Result<SoundInfo> info = m_audio->soundInfo(sound);
        ASSERT_TRUE(info) << info.error().message;
        EXPECT_EQ(info->channels, 1U);
        EXPECT_EQ(info->sampleRate, 44100U);
        EXPECT_NEAR(info->seconds, 0.1, 0.005);
        EXPECT_EQ(info->loading, loading);
        const Result<VoiceId> voice = m_audio->play(sound, {});
        ASSERT_TRUE(voice) << voice.error().message;
        EXPECT_NEAR(rms(read(1024), 0), 0.5F / std::numbers::sqrt2_v<float>, 0.05F); // a sine's RMS, resampled
        m_audio->stop(*voice);
    }
    EXPECT_EQ(m_audio->stats().sounds, 2U);

    std::vector<std::byte> junk(1000, std::byte{0x42});
    const Result<SoundId> bad = m_audio->loadSound("junk.wav", std::move(junk), SoundLoading::Decode);
    ASSERT_FALSE(bad);
    EXPECT_EQ(bad.error().code, ErrorCode::ParseError);
}

// T3: bus volumes scale what plays on them; Master scales everything.
TEST_F(AudioSystemTest, BusVolumesScale)
{
    const SoundId sound = load(constantWav(48000, 0.5F));
    ASSERT_TRUE(m_audio->play(sound, {.bus = Bus::Effects}));
    m_audio->setBusVolume(Bus::Effects, 0.5F);
    EXPECT_FLOAT_EQ(m_audio->busVolume(Bus::Effects), 0.5F);
    EXPECT_NEAR(rms(read(512), 0), 0.25F, 0.03F);

    ASSERT_TRUE(m_audio->play(sound, {.bus = Bus::Music}));
    EXPECT_NEAR(rms(read(512), 0), 0.75F, 0.05F); // 0.25 effects + 0.5 music

    m_audio->setBusVolume(Bus::Master, 0.0F);
    EXPECT_NEAR(rms(read(512), 0), 0.0F, 0.01F);
    m_audio->setBusVolume(Bus::Master, 2.0F); // clamped to 1
    EXPECT_FLOAT_EQ(m_audio->busVolume(Bus::Master), 1.0F);
}

// T4: a looping voice plays past its end until stopped; a stop with a fade gets quiet, then the voice is gone.
TEST_F(AudioSystemTest, LoopsAndStopsWithFade)
{
    const SoundId sound = load(constantWav(480, 0.5F)); // 10 ms
    const Result<VoiceId> voice = m_audio->play(sound, {.loop = true});
    ASSERT_TRUE(voice);
    static_cast<void>(read(4800)); // ten times its length
    m_audio->update();
    EXPECT_TRUE(m_audio->isPlaying(*voice));
    EXPECT_NEAR(rms(read(480), 0), 0.5F, 0.05F);

    m_audio->stop(*voice, 0.05F);            // 2400 frames
    EXPECT_TRUE(m_audio->isPlaying(*voice)); // still fading
    const std::vector<float> fading = read(2400);
    EXPECT_LT(rms(std::vector<float>(fading.end() - 200, fading.end()), 0), 0.1F);
    static_cast<void>(read(2400));
    m_audio->update();
    EXPECT_FALSE(m_audio->isPlaying(*voice));
    EXPECT_NEAR(rms(read(256), 0), 0.0F, 1e-4F);
}

// T5: a spatial voice is quieter far away and louder in the ear it's nearer (+X is right, techstack.md §10).
TEST_F(AudioSystemTest, SpatialAttenuates)
{
    const SoundId sound = load(sineWav(48000));
    m_audio->setListener({0.0F, 0.0F, 0.0F}, {0.0F, 0.0F, 1.0F}, {0.0F, 1.0F, 0.0F});
    const auto loudness = [&](const Math::Vec3& position)
    {
        const Result<VoiceId> voice = m_audio->play(sound, {.spatial = true, .position = position, .maxDistance = 100});
        EXPECT_TRUE(voice);
        static_cast<void>(read(256)); // the panner and gains settle
        const std::vector<float> mixed = read(2048);
        m_audio->stop(*voice);
        return std::pair{rms(mixed, 0), rms(mixed, 1)};
    };
    const auto [nearLeft, nearRight] = loudness({0.0F, 0.0F, 1.0F});
    const auto [farLeft, farRight] = loudness({0.0F, 0.0F, 20.0F});
    EXPECT_GT(nearLeft + nearRight, 4.0F * (farLeft + farRight));
    const auto [rightLeft, rightRight] = loudness({3.0F, 0.0F, 0.0F});
    EXPECT_GT(rightRight, 1.5F * rightLeft);
    const auto [leftLeft, leftRight] = loudness({-3.0F, 0.0F, 0.0F});
    EXPECT_GT(leftLeft, 1.5F * leftRight);
}

// T6: the library's memory (decoded samples included) is counted under MemTag::Audio, and given back.
TEST_F(AudioSystemTest, MemoryTagged)
{
    if constexpr (!Memory::c_memoryTrackingAvailable)
    {
        GTEST_SKIP() << "no memory tracking in this build";
    }
    const std::size_t before = Memory::globalTracker().stats(Memory::MemTag::Audio).currentBytes;
    const SoundId sound = load(sineWav(48000));
    // At least the decoded samples (48000 mono floats): exactly that when optimised, more in Debug.
    EXPECT_GE(Memory::globalTracker().stats(Memory::MemTag::Audio).currentBytes, before + 48000 * sizeof(float));
    m_audio->unloadSound(sound);
    EXPECT_EQ(Memory::globalTracker().stats(Memory::MemTag::Audio).currentBytes, before);
}

// T7: unknown or unloaded sounds and finished voices are refused or ignored, and bad play settings are refused.
TEST_F(AudioSystemTest, StaleHandlesRefused)
{
    const Result<VoiceId> unknown = m_audio->play(SoundId{.value = 1234}, {});
    ASSERT_FALSE(unknown);
    EXPECT_EQ(unknown.error().code, ErrorCode::NotFound);

    const SoundId sound = load(constantWav(480, 0.5F));
    for (const PlayDesc& bad : {PlayDesc{.bus = Bus::Master}, PlayDesc{.bus = Bus::Count}, PlayDesc{.volume = -1.0F},
                                PlayDesc{.pitch = 0.0F}, PlayDesc{.spatial = true, .maxDistance = 0.5F}})
    {
        const Result<VoiceId> refused = m_audio->play(sound, bad);
        ASSERT_FALSE(refused);
        EXPECT_EQ(refused.error().code, ErrorCode::InvalidArgument);
    }

    const Result<VoiceId> voice = m_audio->play(sound, {.loop = true});
    ASSERT_TRUE(voice);
    m_audio->unloadSound(sound); // its voices stop with it
    EXPECT_FALSE(m_audio->isPlaying(*voice));
    EXPECT_FALSE(m_audio->play(sound, {}));
    EXPECT_FALSE(m_audio->soundInfo(sound));
    m_audio->stop(*voice);                   // nothing
    m_audio->setVolume(*voice, 0.5F);        // nothing
    m_audio->setPosition(*voice, {1, 2, 3}); // nothing
    EXPECT_EQ(m_audio->stats().voices, 0U);
}

// Paused voices stay where they are and are silent; new voices start paused while paused.
TEST_F(AudioSystemTest, PauseHoldsVoices)
{
    const SoundId sound = load(constantWav(4800, 0.5F));
    const Result<VoiceId> voice = m_audio->play(sound, {});
    ASSERT_TRUE(voice);
    m_audio->setPaused(true);
    EXPECT_TRUE(m_audio->paused());
    EXPECT_NEAR(rms(read(9600), 0), 0.0F, 1e-4F);
    m_audio->update();
    EXPECT_TRUE(m_audio->isPlaying(*voice));
    const Result<VoiceId> later = m_audio->play(sound, {});
    ASSERT_TRUE(later);
    EXPECT_NEAR(rms(read(256), 0), 0.0F, 1e-4F);
    m_audio->setPaused(false);
    EXPECT_NEAR(rms(read(1024), 0), 1.0F, 0.1F); // both voices now
}

// T8: sound settings read from and written into a `.meta`, keeping its other keys; auto streams large files.
TEST(SoundSettings, ParseAndWrite)
{
    using namespace Meow2::Assets;
    const std::string meta = "id = \"x\"\n";
    const Result<SoundSettings> defaults = parseSoundSettings(meta, "a.wav.meta");
    ASSERT_TRUE(defaults);
    EXPECT_EQ(defaults->loading, SoundLoadingSetting::Auto);

    const Result<std::string> written = withSoundSettings(meta, {.loading = SoundLoadingSetting::Stream}, "a.wav.meta");
    ASSERT_TRUE(written);
    EXPECT_NE(written->find("id = "), std::string::npos) << *written; // the ID kept (toml++ may quote it its own way)
    const Result<SoundSettings> read = parseSoundSettings(*written, "a.wav.meta");
    ASSERT_TRUE(read);
    EXPECT_EQ(read->loading, SoundLoadingSetting::Stream);

    const Result<SoundSettings> bad = parseSoundSettings("[sound]\nloading = \"sometimes\"\n", "a.wav.meta");
    ASSERT_FALSE(bad);
    EXPECT_EQ(bad.error().code, ErrorCode::ParseError);
    EXPECT_FALSE(soundLoadingFromName("never"));

    EXPECT_FALSE(streamsSound({}, c_streamAboveBytes));
    EXPECT_TRUE(streamsSound({}, c_streamAboveBytes + 1));
    EXPECT_FALSE(streamsSound({.loading = SoundLoadingSetting::Decode}, c_streamAboveBytes * 10));
    EXPECT_TRUE(streamsSound({.loading = SoundLoadingSetting::Stream}, 10));
    EXPECT_TRUE(isSoundExtension(".WAV"));
    EXPECT_TRUE(isSoundExtension(".ogg"));
    EXPECT_FALSE(isSoundExtension(".png"));
}

namespace
{
/// @brief A scene with the audio components, a project folder of sounds, and (with sound) an AudioScene.
class AudioSceneTest : public ::testing::Test
{
protected:
    AudioSceneTest()
        : m_directory(makeDirectory())
    {
    }

    void SetUp() override
    {
        fs::create_directories(m_directory);
        ASSERT_TRUE(m_files.mountDirectory("assets", m_directory, FileSystem::MountAccess::ReadWrite));
        Scene::registerSceneComponents(m_components);
        registerAudioComponents(m_components);
        m_components.registerAll(m_scene);
        if (!audioAvailable())
        {
            return; // the scene-file test runs anyway
        }
        Result<std::unique_ptr<AudioSystem>> audio =
            AudioSystem::create(m_log, {.output = AudioOutput::Manual, .sampleRate = c_rate, .channels = c_channels});
        ASSERT_TRUE(audio) << audio.error().message;
        m_audio = std::move(*audio);
        m_sounds = std::make_unique<SoundBank>(*m_audio, m_assets, m_log);
        m_audioScene = std::make_unique<AudioScene>(
            AudioSceneDeps{.scene = m_scene, .audio = *m_audio, .sounds = *m_sounds, .log = m_log});
    }

    void TearDown() override
    {
        m_audioScene.reset(); // its voices, then the sounds, then the system
        m_sounds.reset();
        m_audio.reset();
    }

    /// @brief A sound asset in the project.
    AssetId addSound(const std::string& name, std::vector<std::byte> bytes)
    {
        EXPECT_TRUE(m_files.writeFile("assets/" + name, bytes));
        const Result<AssetId> id = m_assets.importSource("assets/" + name);
        EXPECT_TRUE(id) << (id ? "" : id.error().message);
        return id.value_or(AssetId{});
    }

    /// @brief An entity at a position.
    entt::entity make(std::string_view name, const Math::Vec3& position)
    {
        const entt::entity entity = m_scene.create(name);
        m_transforms.add(entity, {.position = position, .rotation = {}, .scale = {1.0F, 1.0F, 1.0F}});
        return entity;
    }

    fs::path m_directory;
    Log::LogSystem m_logSystem{{.appName = "Test", .directory = {}, .console = false}};
    Log::Logger m_log{m_logSystem.createLogger("Engine")};
    Jobs::JobSystem m_jobs{{.threadCount = 2}, m_log};
    FileSystem::FileSystem m_files{m_log};
    UuidGenerator m_ids;
    Assets::AssetManager m_assets{m_files, m_ids, m_log};
    Scene::ComponentRegistry m_components;
    Scene::Scene m_scene{m_ids, *std::pmr::new_delete_resource(), m_jobs.threadCount()};
    Scene::TransformHierarchy m_transforms{m_scene, m_jobs};
    std::unique_ptr<AudioSystem> m_audio;
    std::unique_ptr<SoundBank> m_sounds;
    std::unique_ptr<AudioScene> m_audioScene;

private:
    static fs::path makeDirectory()
    {
        const auto* info = ::testing::UnitTest::GetInstance()->current_test_info();
        const fs::path directory =
            fs::temp_directory_path() / std::format("meow2-audio-{}-{}", c_configName, info->name());
        std::error_code ignored;
        fs::remove_all(directory, ignored);
        return directory;
    }
};
} // namespace

// T9: AudioSource and AudioListener round-trip through a scene file, the bus by name; the sound field is a "sound".
TEST_F(AudioSceneTest, ComponentsRoundTrip)
{
    const AssetId sound = m_ids.next<IdKind::Asset>();
    const entt::entity speaker = make("Speaker", {1, 2, 3});
    m_scene.registry().emplace<AudioSource>(speaker, AudioSource{.sound = sound,
                                                                 .bus = SourceBus::Music,
                                                                 .volume = 0.5F,
                                                                 .pitch = 1.5F,
                                                                 .loop = true,
                                                                 .playOnStart = false,
                                                                 .spatial = false,
                                                                 .minDistance = 2.0F,
                                                                 .maxDistance = 30.0F,
                                                                 .rolloff = 0.5F,
                                                                 .keepPlaying = true});
    m_scene.registry().emplace<AudioListener>(speaker, AudioListener{.active = false});
    const Result<std::string> text = Assets::writeScene(m_scene, m_components);
    ASSERT_TRUE(text) << text.error().message;
    EXPECT_NE(text->find("\"music\""), std::string::npos) << *text;

    Scene::Scene copy{m_ids, *std::pmr::new_delete_resource(), m_jobs.threadCount()};
    Scene::TransformHierarchy copyTransforms{copy, m_jobs};
    m_components.registerAll(copy);
    const Result<Assets::SceneReadReport> read = Assets::readScene(*text, copy, copyTransforms, m_components);
    ASSERT_TRUE(read) << read.error().message;
    const std::optional<entt::entity> found = copy.find(m_scene.idOf(speaker));
    ASSERT_TRUE(found);
    const AudioSource& source = copy.registry().get<AudioSource>(*found);
    EXPECT_EQ(source.sound, sound);
    EXPECT_EQ(source.bus, SourceBus::Music);
    EXPECT_FLOAT_EQ(source.volume, 0.5F);
    EXPECT_FLOAT_EQ(source.pitch, 1.5F);
    EXPECT_TRUE(source.loop);
    EXPECT_FALSE(source.playOnStart);
    EXPECT_FALSE(source.spatial);
    EXPECT_FLOAT_EQ(source.minDistance, 2.0F);
    EXPECT_FLOAT_EQ(source.maxDistance, 30.0F);
    EXPECT_FLOAT_EQ(source.rolloff, 0.5F);
    EXPECT_TRUE(source.keepPlaying);
    EXPECT_FALSE(copy.registry().get<AudioListener>(*found).active);

    const Scene::ComponentDesc* desc = m_components.find("AudioSource");
    ASSERT_NE(desc, nullptr);
    EXPECT_EQ(desc->fields.front().assetKind, "sound");
}

// T10: start() plays the sources marked playOnStart; the listener follows its entity; a destroyed source stops.
TEST_F(AudioSceneTest, PlaysOnStartAndFollowsTransforms)
{
    if (!m_audio)
    {
        GTEST_SKIP() << "this build has no sound";
    }
    const AssetId hum = addSound("Hum.wav", sineWav(48000));
    const entt::entity listener = make("Ears", {0, 0, -2});
    m_scene.registry().emplace<AudioListener>(listener);
    const entt::entity loud = make("Loud", {0, 0, 1});
    m_scene.registry().emplace<AudioSource>(loud, AudioSource{.sound = hum, .loop = true});
    const entt::entity waiting = make("Waiting", {0, 0, 1});
    m_scene.registry().emplace<AudioSource>(waiting, AudioSource{.sound = hum, .playOnStart = false});
    m_transforms.update();

    m_audioScene->start();
    EXPECT_TRUE(m_audioScene->isPlaying(loud));
    EXPECT_FALSE(m_audioScene->isPlaying(waiting));
    EXPECT_EQ(m_sounds->size(), 1U); // loaded once
    EXPECT_FLOAT_EQ(m_audioScene->listenerPosition().z, -2.0F);
    const float nearLoudness = rms(
        [&]
        {
            std::vector<float> s(4096 * 2);
            m_audio->readFrames(s);
            return s;
        }(),
        0);

    // The listener walks away: the source gets quieter.
    m_scene.registry().get<Scene::LocalTransform>(listener).value.position = {0, 0, -40};
    m_transforms.markDirty(listener);
    m_transforms.update();
    m_audioScene->update();
    EXPECT_FLOAT_EQ(m_audioScene->listenerPosition().z, -40.0F);
    std::vector<float> settle(1024 * 2);
    m_audio->readFrames(settle);
    std::vector<float> far(4096 * 2);
    m_audio->readFrames(far);
    EXPECT_LT(rms(far, 0), 0.5F * nearLoudness);

    m_scene.destroy(loud);
    m_audioScene->update();
    EXPECT_EQ(m_audio->stats().voices, 0U);
}

// T11: sources played and stopped from code, one-shots, and everything stopped with the scene.
TEST_F(AudioSceneTest, PlayStopFromCode)
{
    if (!m_audio)
    {
        GTEST_SKIP() << "this build has no sound";
    }
    const AssetId beep = addSound("Beep.wav", constantWav(48000, 0.5F));
    const entt::entity speaker = make("Speaker", {});
    m_scene.registry().emplace<AudioSource>(speaker,
                                            AudioSource{.sound = beep, .playOnStart = false, .spatial = false});
    const entt::entity silent = make("Silent", {});
    m_audioScene->start();
    EXPECT_FALSE(m_audioScene->isPlaying(speaker));

    ASSERT_TRUE(m_audioScene->play(speaker));
    EXPECT_TRUE(m_audioScene->isPlaying(speaker));
    ASSERT_TRUE(m_audioScene->play(speaker)); // again: still one voice
    EXPECT_EQ(m_audio->stats().voices, 1U);
    m_audioScene->setVolume(speaker, 0.5F);
    std::vector<float> samples(1024 * 2);
    m_audio->readFrames(samples);
    EXPECT_NEAR(rms(samples, 0), 0.25F, 0.05F);
    m_audioScene->stop(speaker);
    EXPECT_FALSE(m_audioScene->isPlaying(speaker));

    const Result<VoiceId> missing = m_audioScene->play(silent);
    ASSERT_FALSE(missing);
    EXPECT_EQ(missing.error().code, ErrorCode::NotFound);
    EXPECT_FALSE(m_audioScene->playSound(m_ids.next<IdKind::Asset>(), {})); // not an asset

    const Result<VoiceId> oneShot = m_audioScene->playSound(beep, {.bus = Bus::Ui});
    ASSERT_TRUE(oneShot);
    EXPECT_TRUE(m_audio->isPlaying(*oneShot));
    m_audioScene.reset();
    EXPECT_EQ(m_audio->stats().voices, 0U);
}

// ---- #381: sounds that play on when the scene changes ----

namespace
{
/// @brief Mixes `seconds` of sound in 10 ms steps, calling update() after each (as frames pass in a running game).
std::vector<float> run(AudioSystem& audio, double seconds)
{
    constexpr std::size_t c_step = c_rate / 100;
    std::vector<float> all;
    for (double done = 0.0; done < seconds; done += 0.01)
    {
        std::vector<float> chunk(c_step * c_channels);
        audio.readFrames(chunk);
        audio.update();
        all.insert(all.end(), chunk.begin(), chunk.end());
    }
    return all;
}
} // namespace

// #381 T1: mixing doesn't wait for the main thread: a voice moves on while it does nothing (as when a scene loads).
TEST_F(AudioSystemTest, PlaysWhileTheMainThreadIsBusy)
{
    const Result<std::unique_ptr<AudioSystem>> audio = AudioSystem::create(m_log, {.output = AudioOutput::Silent});
    ASSERT_TRUE(audio) << audio.error().message;
    const Result<SoundId> sound = (*audio)->loadSound("Music.wav", constantWav(48000, 0.5F), SoundLoading::Stream);
    ASSERT_TRUE(sound);
    const Result<VoiceId> voice = (*audio)->play(*sound, {.bus = Bus::Music, .loop = true});
    ASSERT_TRUE(voice);
    // Nothing of ours runs in between: no update(), no frames read.
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{10};
    while ((*audio)->voices().front().seconds < 0.2 && std::chrono::steady_clock::now() < deadline)
    {
        std::this_thread::sleep_for(std::chrono::milliseconds{50});
    }
    EXPECT_GE((*audio)->voices().front().seconds, 0.2);
    // Its level is read while the mixer moves it (the thread sanitizer watches this test).
    (*audio)->setVolume(*voice, 0.25F, 0.1F);
    while ((*audio)->voices().front().volume > 0.25F && std::chrono::steady_clock::now() < deadline)
    {
        std::this_thread::sleep_for(std::chrono::milliseconds{10});
    }
    EXPECT_FLOAT_EQ((*audio)->voices().front().volume, 0.25F);
}

// #381 T1: a voice's place follows its pitch and its loop, and its level its fades; both stand still while paused.
TEST_F(AudioSystemTest, VoicePlaceAndLevel)
{
    const SoundId sound = load(constantWav(c_rate, 0.5F)); // one second
    const Result<VoiceId> voice = m_audio->play(sound, {.pitch = 2.0F, .loop = true, .fadeInSeconds = 1.0F});
    ASSERT_TRUE(voice);
    const auto now = [this]
    {
        return m_audio->voices().front();
    };
    static_cast<void>(read(c_rate / 4));
    EXPECT_NEAR(now().seconds, 0.5, 1e-3) << "twice as fast";
    EXPECT_NEAR(now().volume, 0.25F, 1e-3F);
    static_cast<void>(read(c_rate / 2));
    EXPECT_NEAR(now().seconds, 0.5, 1e-3) << "once around";
    EXPECT_NEAR(now().volume, 0.75F, 1e-3F);
    m_audio->setVolume(*voice, 0.25F, 0.5F); // from where the fade is
    static_cast<void>(read(c_rate / 4));
    EXPECT_NEAR(now().volume, 0.5F, 1e-3F);
    m_audio->setPaused(true);
    static_cast<void>(read(c_rate / 4));
    EXPECT_NEAR(now().volume, 0.5F, 1e-3F);
    EXPECT_NEAR(now().seconds, 0.0, 1e-3);
    m_audio->setPaused(false);
    static_cast<void>(read(c_rate / 4));
    EXPECT_NEAR(now().volume, 0.25F, 1e-3F);
}

// #381 T7: a source saved before keepPlaying existed reads with it off.
TEST_F(AudioSceneTest, OldSourcesAreRead)
{
    const Scene::ComponentDesc* desc = m_components.find("AudioSource");
    ASSERT_NE(desc, nullptr);
    EXPECT_EQ(desc->version, 3U);
    Scene::FieldTable table{{"loop", true}};
    for (const Scene::Migration& migration : desc->migrations)
    {
        migration.up(table);
    }
    EXPECT_EQ(table.at("keepPlaying"), Scene::FieldValue{false});
    EXPECT_EQ(table.at("volumeVariation"), Scene::FieldValue{0.0});
    desc->migrations.back().down(table);
    EXPECT_FALSE(table.contains("keepPlaying"));
}

// #381 T2: a kept source plays on through the end of its scene and the bank's clearing, and the next scene's source
//          with the same sound takes the voice over. Ordinary voices stop.
TEST_F(AudioSceneTest, KeptSoundsOutliveTheScene)
{
    if (!m_audio)
    {
        GTEST_SKIP() << "this build has no sound";
    }
    const AssetId track = addSound("Track.wav", sineWav(48000));
    const AssetId hum = addSound("Hum.wav", sineWav(48000));
    const entt::entity music = make("Music", {});
    const AudioSource source{.sound = track, .bus = SourceBus::Music, .loop = true, .keepPlaying = true};
    m_scene.registry().emplace<AudioSource>(music, source);
    m_scene.registry().emplace<AudioSource>(make("Hum", {}), AudioSource{.sound = hum, .loop = true});
    const auto sceneWith = [this](KeptSounds* kept)
    {
        return std::make_unique<AudioScene>(
            AudioSceneDeps{.scene = m_scene, .audio = *m_audio, .sounds = *m_sounds, .log = m_log, .kept = kept});
    };
    {
        KeptSounds kept{*m_audio};
        m_audioScene = sceneWith(&kept);
        m_audioScene->start();
        ASSERT_EQ(m_audio->stats().voices, 2U);
        const VoiceId voice = *m_audioScene->play(music); // again: it goes on
        EXPECT_EQ(m_audio->stats().voices, 2U);
        EXPECT_EQ(kept.current(Bus::Music), track);
        static_cast<void>(run(*m_audio, 0.25));

        m_audioScene.reset();
        m_sounds->clear(kept.sounds());
        EXPECT_EQ(m_sounds->size(), 1U);
        ASSERT_EQ(m_audio->voices().size(), 1U);
        EXPECT_GT(rms(run(*m_audio, 0.1), 0), 0.1F) << "heard between the scenes";

        m_scene.registry().get<AudioSource>(music).volume = 0.5F;
        m_audioScene = sceneWith(&kept);
        m_audioScene->start();
        const std::vector<VoiceInfo> voices = m_audio->voices();
        ASSERT_EQ(voices.size(), 2U);
        EXPECT_EQ(voices.front().id, voice);
        EXPECT_GT(voices.front().seconds, 0.3) << "not started again";
        EXPECT_TRUE(m_audioScene->isPlaying(music));
        static_cast<void>(run(*m_audio, static_cast<double>(KeptSounds::c_fadeSeconds) + 0.1));
        EXPECT_NEAR(m_audio->voices().front().volume, 0.5F, 0.01F) << "the new scene's volume";

        // Its entity goes: the sound doesn't. The scene can still stop it.
        m_scene.destroy(music);
        m_audioScene->update();
        EXPECT_TRUE(m_audio->isPlaying(voice));
        kept.stop(Bus::Music, 0.2F);
        EXPECT_FALSE(kept.current(Bus::Music).isValid());
        EXPECT_EQ(kept.sounds().size(), 1U) << "loaded until it has faded out";
        static_cast<void>(run(*m_audio, 0.3));
        EXPECT_FALSE(m_audio->isPlaying(voice));
        ASSERT_TRUE(m_audioScene->playKept(track, {.bus = Bus::Music}));
        m_audioScene.reset();
    }
    EXPECT_EQ(m_audio->stats().voices, 0U) << "the game is over";

    // Without a game to keep it, it ends with its scene.
    m_audioScene = sceneWith(nullptr);
    ASSERT_TRUE(m_audioScene->playKept(track, {.bus = Bus::Music}));
    m_audioScene.reset();
    EXPECT_EQ(m_audio->stats().voices, 0U);
}

// #381 T3: another track on the same bus fades the first one out while it fades in; other buses are left alone.
TEST_F(AudioSceneTest, AnotherTrackIsCrossfaded)
{
    if (!m_audio)
    {
        GTEST_SKIP() << "this build has no sound";
    }
    const AssetId calm = addSound("Calm.wav", constantWav(48000, 0.5F));
    const AssetId battle = addSound("Battle.wav", constantWav(48000, 0.5F));
    KeptSounds& kept = m_audioScene->kept();
    const PlayDesc music{.bus = Bus::Music, .loop = true};
    const Result<VoiceId> first = m_audioScene->playKept(calm, music);
    const Result<VoiceId> wind = m_audioScene->playKept(calm, {.bus = Bus::Effects, .volume = 0.0F, .loop = true});
    ASSERT_TRUE(first);
    ASSERT_TRUE(wind);
    EXPECT_NEAR(rms(run(*m_audio, 0.05), 0), 0.5F, 0.02F) << "from silence it starts at once";

    const Result<VoiceId> second = m_audioScene->playKept(battle, music, 0.4F);
    ASSERT_TRUE(second);
    EXPECT_EQ(kept.current(Bus::Music), battle);
    EXPECT_EQ(kept.current(Bus::Effects), calm);
    EXPECT_TRUE(kept.owns(*first));
    static_cast<void>(run(*m_audio, 0.2));
    for (const VoiceInfo& voice : m_audio->voices())
    {
        if (voice.id != *wind)
        {
            EXPECT_NEAR(voice.volume, 0.5F, 0.1F) << "half way";
        }
    }
    static_cast<void>(run(*m_audio, 0.3));
    EXPECT_FALSE(m_audio->isPlaying(*first));
    EXPECT_TRUE(m_audio->isPlaying(*second));
    EXPECT_TRUE(m_audio->isPlaying(*wind));

    EXPECT_EQ(*m_audioScene->playKept(battle, music), *second);
    EXPECT_NE(*m_audioScene->playKept(battle, music, {}, true), *second) << "restarted";
    const Result<VoiceId> missing = m_audioScene->playKept(m_ids.next<IdKind::Asset>(), music);
    EXPECT_FALSE(missing);
    EXPECT_EQ(kept.current(Bus::Music), battle) << "a missing track leaves the music playing";
}

// #381 T4: a kept sound isn't heard changing while the next scene loads: the buses keep their mix and fades until that
//          scene starts, and are put back when the game ends.
TEST_F(AudioSceneTest, BusesStayForKeptSounds)
{
    if (!m_audio)
    {
        GTEST_SKIP() << "this build has no sound";
    }
    const AssetId track = addSound("Track.wav", sineWav(48000));
    {
        KeptSounds kept{*m_audio};
        const AudioSceneDeps deps{
            .scene = m_scene, .audio = *m_audio, .sounds = *m_sounds, .log = m_log, .kept = &kept};
        m_audioScene = std::make_unique<AudioScene>(deps);
        m_audioScene->start();
        ASSERT_TRUE(m_audioScene->playKept(track, {.bus = Bus::Music, .loop = true}));
        m_audio->setBusMix(Bus::Music, {.lowPass = true, .lowPassCutoff = 500.0F});
        m_audio->fadeBus(Bus::Music, 0.25F);
        static_cast<void>(run(*m_audio, 0.05));

        m_audioScene = nullptr;
        static_cast<void>(run(*m_audio, 0.05));
        EXPECT_TRUE(m_audio->busMix(Bus::Music).lowPass);
        EXPECT_NEAR(m_audio->busLevel(Bus::Music), 0.25F, 0.01F);

        m_audioScene = std::make_unique<AudioScene>(deps);
        m_audioScene->start();
        EXPECT_FALSE(m_audio->busMix(Bus::Music).lowPass) << "the new scene's mix";
        static_cast<void>(run(*m_audio, static_cast<double>(KeptSounds::c_fadeSeconds) / 2.0));
        EXPECT_NEAR(m_audio->busLevel(Bus::Music), 0.625F, 0.1F) << "the fade goes smoothly";
        static_cast<void>(run(*m_audio, static_cast<double>(KeptSounds::c_fadeSeconds)));
        EXPECT_NEAR(m_audio->busLevel(Bus::Music), 1.0F, 0.01F);

        m_audio->fadeBus(Bus::Music, 0.0F);
        m_audioScene.reset();
    }
    EXPECT_NEAR(m_audio->busLevel(Bus::Music), 1.0F, 0.01F);
}

// ---- #284: bus fades, ducking, effects, 2D placement, voices, sound groups, variation, the scene's mix ----

namespace
{
/// @brief A text file's bytes.
std::vector<std::byte> bytesOf(std::string_view text)
{
    const auto bytes = std::as_bytes(std::span{text.data(), text.size()});
    return {bytes.begin(), bytes.end()};
}

/// @brief The last `frames` frames of interleaved stereo samples.
std::vector<float> tail(const std::vector<float>& samples, std::size_t frames)
{
    return {samples.end() - static_cast<std::ptrdiff_t>(frames * c_channels), samples.end()};
}

/// @brief A mono sine WAV of a frequency.
std::vector<std::byte> toneWav(std::uint32_t frames, double hertz)
{
    return makeWav(frames, 1, c_rate, [hertz](std::uint32_t frame, std::uint32_t)
                   { return 0.5F * static_cast<float>(std::sin(2.0 * std::numbers::pi * hertz * frame / c_rate)); });
}
} // namespace

// T1: a bus fades to silence over its time; its level says so, and its volume setting is left alone.
TEST_F(AudioSystemTest, BusFade)
{
    const SoundId sound = load(constantWav(c_rate * 2, 0.5F));
    ASSERT_TRUE(m_audio->play(sound, {.bus = Bus::Music, .loop = true}));
    EXPECT_NEAR(rms(run(*m_audio, 0.05), 0), 0.5F, 0.05F);
    EXPECT_FLOAT_EQ(m_audio->busLevel(Bus::Music), 1.0F);

    m_audio->fadeBus(Bus::Music, 0.0F, 0.1F);
    const std::vector<float> fading = run(*m_audio, 0.2);
    EXPECT_NEAR(m_audio->busLevel(Bus::Music), 0.0F, 1e-4F);
    EXPECT_NEAR(rms(tail(fading, 480), 0), 0.0F, 0.01F);
    EXPECT_FLOAT_EQ(m_audio->busVolume(Bus::Music), 1.0F) << "a fade isn't the volume setting";

    m_audio->fadeBus(Bus::Music, 1.0F); // at once
    EXPECT_NEAR(rms(tail(run(*m_audio, 0.05), 480), 0), 0.5F, 0.05F);
    m_audio->fadeBus(Bus::Count, 0.0F); // nothing
    EXPECT_EQ(m_audio->busLevel(Bus::Count), 0.0F);
}

// T2: music ducked under the voice bus goes down while a voice plays, and comes back after it ends.
TEST_F(AudioSystemTest, Ducking)
{
    m_audio->setBusMix(Bus::Music,
                       {.duckedBy = DuckBy::Voice, .duckVolume = 0.25F, .duckAttack = 0.05F, .duckRelease = 0.05F});
    EXPECT_EQ(m_audio->busMix(Bus::Music).duckedBy, DuckBy::Voice);
    const SoundId music = load(constantWav(c_rate * 2, 0.4F));
    const SoundId speech = load(constantWav(c_rate / 5, 0.0F)); // 0.2 s, silent: only the music is measured
    ASSERT_TRUE(m_audio->play(music, {.bus = Bus::Music, .loop = true}));
    static_cast<void>(run(*m_audio, 0.03));
    EXPECT_FALSE(m_audio->busDucked(Bus::Music));

    ASSERT_TRUE(m_audio->play(speech, {.bus = Bus::Voice}));
    const std::vector<float> ducked = run(*m_audio, 0.12);
    EXPECT_TRUE(m_audio->busDucked(Bus::Music));
    EXPECT_NEAR(m_audio->busLevel(Bus::Music), 0.25F, 0.01F);
    EXPECT_NEAR(rms(tail(ducked, 480), 0), 0.1F, 0.02F); // 0.4 × 0.25

    const std::vector<float> back = run(*m_audio, 0.3); // the voice ends at 0.2 s, then the release
    EXPECT_FALSE(m_audio->busDucked(Bus::Music));
    EXPECT_NEAR(m_audio->busLevel(Bus::Music), 1.0F, 0.01F);
    EXPECT_NEAR(rms(tail(back, 480), 0), 0.4F, 0.03F);

    m_audio->setBusMix(Bus::Voice, {.duckedBy = DuckBy::Voice}); // a bus can't duck under itself
    EXPECT_EQ(m_audio->busMix(Bus::Voice).duckedBy, DuckBy::None);
}

// T3: a low-pass on a bus takes a high tone away; turned off, it's back.
TEST_F(AudioSystemTest, LowPassFilters)
{
    const SoundId high = load(toneWav(c_rate, 6000.0));
    ASSERT_TRUE(m_audio->play(high, {.bus = Bus::Effects, .loop = true}));
    const float open = rms(tail(run(*m_audio, 0.05), 960), 0);
    EXPECT_GT(open, 0.25F);

    m_audio->setBusMix(Bus::Effects, {.lowPass = true, .lowPassCutoff = 200.0F});
    EXPECT_TRUE(m_audio->busMix(Bus::Effects).lowPass);
    const float filtered = rms(tail(run(*m_audio, 0.05), 960), 0);
    EXPECT_LT(filtered, 0.05F * open);

    m_audio->setBusMix(Bus::Effects, {.highPass = true, .highPassCutoff = 20.0F}); // the low-pass goes
    EXPECT_GT(rms(tail(run(*m_audio, 0.05), 960), 0), 0.8F * open);
    m_audio->setBusMix(Bus::Effects, {.lowPass = true, .lowPassCutoff = 1e9F}); // clamped
    EXPECT_FLOAT_EQ(m_audio->busMix(Bus::Effects).lowPassCutoff, 20000.0F);
}

// T4: echo and reverb leave sound after a short click has ended; without them it's silent.
TEST_F(AudioSystemTest, EchoAndReverbTail)
{
    const SoundId click = load(constantWav(c_rate / 100, 0.8F)); // 10 ms
    const auto after = [&](const BusMix& mix)
    {
        m_audio->setBusMix(Bus::Effects, mix);
        EXPECT_TRUE(m_audio->play(click, {.bus = Bus::Effects}));
        const std::vector<float> mixed = run(*m_audio, 0.3);
        // 0.1 to 0.2 s after the click: the echo at 0.1 s falls there, and the room's reflections.
        const std::vector<float> window(mixed.begin() + static_cast<std::ptrdiff_t>(c_rate / 10 * c_channels),
                                        mixed.begin() + static_cast<std::ptrdiff_t>(c_rate / 5 * c_channels));
        static_cast<void>(run(*m_audio, 2.5)); // tails die away before the next try
        return rms(window, 0);
    };
    EXPECT_NEAR(after({}), 0.0F, 1e-4F);
    EXPECT_GT(after({.echo = true, .echoDelay = 0.1F, .echoDecay = 0.5F, .echoWet = 1.0F}), 0.01F);
    EXPECT_GT(after({.reverb = true, .reverbRoomSize = 0.8F, .reverbWet = 1.0F}), 0.001F);
    EXPECT_NEAR(after({}), 0.0F, 1e-3F) << "effects off again";
}

// T5: a planar (2D) voice is panned by its X from the listener and attenuated in the XY plane; depth doesn't count.
TEST_F(AudioSystemTest, PlanarPan)
{
    const SoundId sound = load(sineWav(c_rate));
    m_audio->setListener({0.0F, 0.0F, -10.0F}, {0.0F, 0.0F, 1.0F}, {0.0F, 1.0F, 0.0F});
    m_audio->setPlanarWidth(10.0F);
    EXPECT_FLOAT_EQ(m_audio->planarWidth(), 10.0F);
    const auto loudness = [&](const Math::Vec3& position)
    {
        const Result<VoiceId> voice = m_audio->play(
            sound, {.loop = true, .spatial = true, .position = position, .maxDistance = 50.0F, .planar = true});
        EXPECT_TRUE(voice);
        static_cast<void>(read(256));
        const std::vector<float> mixed = read(2048);
        m_audio->stop(*voice);
        return std::pair{rms(mixed, 0), rms(mixed, 1)};
    };
    const auto [centreLeft, centreRight] = loudness({0.0F, 0.0F, 0.0F});
    EXPECT_NEAR(centreLeft, centreRight, 0.01F);
    const auto [deepLeft, deepRight] = loudness({0.0F, 0.0F, 40.0F});
    EXPECT_NEAR(deepLeft + deepRight, centreLeft + centreRight, 0.02F) << "depth (Z) doesn't count in 2D";
    const auto [rightLeft, rightRight] = loudness({5.0F, 0.0F, 0.0F});
    EXPECT_GT(rightRight, 1.5F * rightLeft);
    const auto [leftLeft, leftRight] = loudness({-5.0F, 0.0F, 0.0F});
    EXPECT_GT(leftLeft, 1.5F * leftRight);
    const auto [farLeft, farRight] = loudness({0.0F, 60.0F, 0.0F});
    EXPECT_LT(farLeft + farRight, 0.25F * (centreLeft + centreRight));
}

// T6: voices() lists what plays: its sound, bus, volume, pitch, loop and place.
TEST_F(AudioSystemTest, VoicesListed)
{
    const SoundId sound = load(constantWav(c_rate, 0.5F));
    m_audio->setListener({0.0F, 0.0F, 0.0F}, {0.0F, 0.0F, 1.0F}, {0.0F, 1.0F, 0.0F});
    const Result<VoiceId> music = m_audio->play(sound, {.bus = Bus::Music, .volume = 0.5F, .loop = true});
    const Result<VoiceId> placed =
        m_audio->play(sound, {.bus = Bus::Voice, .pitch = 1.5F, .spatial = true, .position = {3.0F, 0.0F, 4.0F}});
    ASSERT_TRUE(music && placed);
    static_cast<void>(read(480));
    const std::vector<VoiceInfo> voices = m_audio->voices();
    ASSERT_EQ(voices.size(), 2U);
    EXPECT_EQ(voices[0].id, *music);
    EXPECT_EQ(voices[0].sound, "test.wav");
    EXPECT_EQ(voices[0].bus, Bus::Music);
    EXPECT_NEAR(voices[0].volume, 0.5F, 1e-4F);
    EXPECT_TRUE(voices[0].loop);
    EXPECT_FALSE(voices[0].spatial);
    EXPECT_NEAR(voices[0].lengthSeconds, 1.0, 1e-3);
    EXPECT_NEAR(voices[0].seconds, 480.0 / c_rate, 1e-3); // a finite time: 480 frames mixed
    EXPECT_EQ(voices[1].id, *placed);
    EXPECT_EQ(voices[1].bus, Bus::Voice);
    EXPECT_FLOAT_EQ(voices[1].pitch, 1.5F);
    EXPECT_TRUE(voices[1].spatial);
    EXPECT_FLOAT_EQ(voices[1].position.x, 3.0F);
    EXPECT_NEAR(voices[1].distance, 5.0F, 1e-4F);
    m_audio->stop(*music, 1.0F);
    EXPECT_TRUE(m_audio->voices()[0].stopping);
}

// T7: a sound group's sounds, pick mode and variation survive writing and parsing; bad files are errors.
TEST(SoundGroupFile, RoundTrip)
{
    UuidGenerator ids;
    const Assets::SoundGroup group{.sounds = {ids.next<IdKind::Asset>(), ids.next<IdKind::Asset>()},
                                   .pick = Assets::SoundPick::Shuffle,
                                   .volumeVariation = 0.2F,
                                   .pitchVariation = 0.1F};
    const std::string text = Assets::soundGroupText(group);
    const Result<Assets::SoundGroup> read = Assets::parseSoundGroup(text, "Steps.m2soundgroup");
    ASSERT_TRUE(read) << read.error().message;
    EXPECT_EQ(*read, group);
    EXPECT_TRUE(Assets::isSoundGroupPath("a/Steps.M2SOUNDGROUP"));
    EXPECT_FALSE(Assets::isSoundGroupPath("a/Steps.wav"));

    const Result<Assets::SoundGroup> empty =
        Assets::parseSoundGroup("format = \"meow2.soundgroup\"\nversion = 1\n", "Empty.m2soundgroup");
    ASSERT_TRUE(empty) << empty.error().message;
    EXPECT_TRUE(empty->sounds.empty());
    EXPECT_EQ(empty->pick, Assets::SoundPick::RandomNoRepeat) << "the default";

    for (const std::string_view bad :
         {std::string_view{"format = \"meow2.soundgroup\"\nversion = 1\npick = \"loud\"\n"},
          std::string_view{"format = \"meow2.soundgroup\"\nversion = 1\nsounds = [\"not an id\"]\n"},
          std::string_view{"format = \"meow2.soundgroup\"\nversion = 1\nvolumeVariation = 2.0\n"},
          std::string_view{"format = \"meow2.material\"\nversion = 1\n"},
          std::string_view{"format = \"meow2.soundgroup\"\nversion = 99\n"}})
    {
        EXPECT_FALSE(Assets::parseSoundGroup(bad, "Bad.m2soundgroup")) << bad;
    }
}

// T8: a SoundBank picks from a group by its mode: random, never twice running, in order, each once per round.
TEST_F(AudioSceneTest, PicksFromGroups)
{
    if (!m_audio)
    {
        GTEST_SKIP() << "this build has no sound";
    }
    std::vector<AssetId> sounds;
    for (int i = 0; i < 3; ++i)
    {
        sounds.push_back(addSound(std::format("Step{}.wav", i), constantWav(480, 0.1F * static_cast<float>(i + 1))));
    }
    const auto groupOf = [&](const std::string& name, Assets::SoundPick pick)
    {
        EXPECT_TRUE(m_files.writeFile("assets/" + name, bytesOf("format = \"meow2.soundgroup\"\nversion = 1\n")));
        const Result<AssetId> id = m_assets.importSource("assets/" + name);
        EXPECT_TRUE(id);
        EXPECT_TRUE(Assets::writeSoundGroup(m_assets, *id, {.sounds = sounds, .pick = pick}));
        EXPECT_TRUE(m_sounds->isGroup(*id));
        return *id;
    };
    // Which of the three sounds a choice is, by the loaded sound's id.
    std::vector<SoundId> loaded;
    for (const AssetId sound : sounds)
    {
        const Result<SoundId> got = m_sounds->get(sound);
        ASSERT_TRUE(got);
        loaded.push_back(*got);
    }
    EXPECT_FALSE(m_sounds->isGroup(sounds[0]));
    const auto indexOf = [&](const SoundChoice& choice)
    {
        return static_cast<std::size_t>(std::ranges::find(loaded, choice.sound) - loaded.begin());
    };
    Math::Random random{7};
    const auto picks = [&](AssetId group, int count)
    {
        std::vector<std::size_t> out;
        for (int i = 0; i < count; ++i)
        {
            const Result<SoundChoice> choice = m_sounds->pick(group, random);
            EXPECT_TRUE(choice) << (choice ? "" : choice.error().message);
            out.push_back(choice ? indexOf(*choice) : SIZE_MAX);
        }
        return out;
    };

    const std::vector<std::size_t> sequence = picks(groupOf("Seq.m2soundgroup", Assets::SoundPick::Sequence), 6);
    EXPECT_EQ(sequence, (std::vector<std::size_t>{0, 1, 2, 0, 1, 2}));

    const std::vector<std::size_t> noRepeat =
        picks(groupOf("NoRep.m2soundgroup", Assets::SoundPick::RandomNoRepeat), 60);
    for (std::size_t i = 1; i < noRepeat.size(); ++i)
    {
        EXPECT_NE(noRepeat[i], noRepeat[i - 1]) << "pick " << i;
    }

    const std::vector<std::size_t> shuffled = picks(groupOf("Shuffle.m2soundgroup", Assets::SoundPick::Shuffle), 9);
    for (std::size_t round = 0; round < 3; ++round)
    {
        const std::set<std::size_t> seen(shuffled.begin() + static_cast<std::ptrdiff_t>(round * 3),
                                         shuffled.begin() + static_cast<std::ptrdiff_t>(round * 3 + 3));
        EXPECT_EQ(seen.size(), 3U) << "each once in round " << round;
    }

    const std::vector<std::size_t> random3 = picks(groupOf("Any.m2soundgroup", Assets::SoundPick::Random), 60);
    EXPECT_EQ(std::set<std::size_t>(random3.begin(), random3.end()).size(), 3U);

    // A plain sound picks itself, at its own volume; an empty group is NotFound.
    const Result<SoundChoice> self = m_sounds->pick(sounds[1], random);
    ASSERT_TRUE(self);
    EXPECT_EQ(self->sound, loaded[1]);
    EXPECT_FLOAT_EQ(self->volume, 1.0F);
    EXPECT_FLOAT_EQ(self->pitch, 1.0F);
    EXPECT_TRUE(m_files.writeFile("assets/None.m2soundgroup", bytesOf("format = \"meow2.soundgroup\"\nversion = 1\n")));
    const Result<AssetId> none = m_assets.importSource("assets/None.m2soundgroup");
    ASSERT_TRUE(none);
    const Result<SoundChoice> nothing = m_sounds->pick(*none, random);
    ASSERT_FALSE(nothing);
    EXPECT_EQ(nothing.error().code, ErrorCode::NotFound);
}

// T9: a source's pitch variation gives each play a different pitch within its range, the same ones for the same seed.
TEST_F(AudioSceneTest, Variation)
{
    if (!m_audio)
    {
        GTEST_SKIP() << "this build has no sound";
    }
    const AssetId beep = addSound("Beep.wav", constantWav(4800, 0.5F));
    const entt::entity speaker = make("Speaker", {});
    m_scene.registry().emplace<AudioSource>(
        speaker,
        AudioSource{
            .sound = beep, .playOnStart = false, .spatial = false, .volumeVariation = 0.5F, .pitchVariation = 0.2F});
    const auto pitches = [&](std::uint64_t seed)
    {
        AudioScene scene{{.scene = m_scene, .audio = *m_audio, .sounds = *m_sounds, .log = m_log, .seed = seed}};
        scene.start();
        std::vector<std::pair<float, float>> out;
        for (int i = 0; i < 8; ++i)
        {
            EXPECT_TRUE(scene.play(speaker));
            const std::vector<VoiceInfo> voices = m_audio->voices();
            EXPECT_EQ(voices.size(), 1U);
            out.emplace_back(voices.empty() ? 0.0F : voices.back().pitch, voices.empty() ? 0.0F : voices.back().volume);
        }
        return out;
    };
    const std::vector<std::pair<float, float>> first = pitches(42);
    EXPECT_EQ(pitches(42), first) << "the same seed, the same plays";
    EXPECT_NE(pitches(43), first);
    std::set<float> distinct;
    for (const auto& [pitch, volume] : first)
    {
        EXPECT_GE(pitch, 0.8F - 1e-4F);
        EXPECT_LE(pitch, 1.2F + 1e-4F);
        EXPECT_GE(volume, 0.5F - 1e-4F);
        EXPECT_LE(volume, 1.5F + 1e-4F);
        distinct.insert(pitch);
    }
    EXPECT_GT(distinct.size(), 4U);
}

// T10: the scene's bus settings are applied when it starts and when they change; reset when the scene stops.
TEST_F(AudioSceneTest, AppliesMix)
{
    if (!m_audio)
    {
        GTEST_SKIP() << "this build has no sound";
    }
    AudioMix mix = audioMix(m_scene);
    mix.buses[static_cast<std::size_t>(Bus::Music)] = {.duckedBy = DuckBy::Voice, .duckVolume = 0.2F};
    setAudioMix(m_scene, mix);
    m_audioScene->start();
    EXPECT_EQ(m_audio->busMix(Bus::Music).duckedBy, DuckBy::Voice);
    EXPECT_FLOAT_EQ(m_audio->busMix(Bus::Music).duckVolume, 0.2F);

    mix.buses[static_cast<std::size_t>(Bus::Effects)] = {.reverb = true};
    setAudioMix(m_scene, mix);
    m_audioScene->update();
    EXPECT_TRUE(m_audio->busMix(Bus::Effects).reverb);

    m_audioScene.reset();
    EXPECT_EQ(m_audio->busMix(Bus::Music), BusMix{}) << "the system as it was";
    EXPECT_EQ(m_audio->busMix(Bus::Effects), BusMix{});
}

// T11: in a 2D scene a source's voice is planar, follows its entity, and the listener's pan width is used.
TEST_F(AudioSceneTest, Planar2D)
{
    if (!m_audio)
    {
        GTEST_SKIP() << "this build has no sound";
    }
    Scene::Environment environment = Scene::environment(m_scene);
    environment.mode = Scene::SceneMode::TwoD;
    Scene::setEnvironment(m_scene, environment);
    const AssetId hum = addSound("Hum.wav", sineWav(48000));
    const entt::entity ears = make("Ears", {0, 0, -10});
    m_scene.registry().emplace<AudioListener>(ears, AudioListener{.panWidth2D = 4.0F});
    const entt::entity source = make("Bee", {2, 0, 0});
    m_scene.registry().emplace<AudioSource>(source, AudioSource{.sound = hum, .loop = true});
    m_transforms.update();
    m_audioScene->start();
    m_audioScene->update();
    EXPECT_FLOAT_EQ(m_audio->planarWidth(), 4.0F);
    ASSERT_EQ(m_audio->voices().size(), 1U);
    EXPECT_TRUE(m_audio->voices()[0].planar);
    EXPECT_NEAR(m_audio->voices()[0].distance, 2.0F, 1e-4F) << "in the XY plane";

    m_scene.registry().get<Scene::LocalTransform>(source).value.position = {-3, 4, 0};
    m_transforms.markDirty(source);
    m_transforms.update();
    m_audioScene->update();
    EXPECT_FLOAT_EQ(m_audio->voices()[0].position.x, -3.0F);
    EXPECT_NEAR(m_audio->voices()[0].distance, 5.0F, 1e-4F);
}

// T12: the bus settings are saved as [settings.MusicBus] and so on, and read back; the default isn't written.
TEST_F(AudioSceneTest, AudioMixRoundTrip)
{
    AudioMix mix;
    mix.buses[static_cast<std::size_t>(Bus::Music)] = {.duckedBy = DuckBy::Voice, .duckVolume = 0.4F, .lowPass = true};
    mix.buses[static_cast<std::size_t>(Bus::Voice)] = {.echo = true, .echoDelay = 0.25F};
    setAudioMix(m_scene, mix);
    const Result<std::string> text = Assets::writeScene(m_scene, m_components);
    ASSERT_TRUE(text) << text.error().message;
    EXPECT_NE(text->find("[settings.MusicBus]"), std::string::npos) << *text;
    EXPECT_NE(text->find("[settings.VoiceBus]"), std::string::npos) << *text;
    EXPECT_EQ(busSettingName(Bus::Music), "MusicBus");

    Scene::Scene copy{m_ids, *std::pmr::new_delete_resource(), m_jobs.threadCount()};
    Scene::TransformHierarchy copyTransforms{copy, m_jobs};
    m_components.registerAll(copy);
    const Result<Assets::SceneReadReport> read = Assets::readScene(*text, copy, copyTransforms, m_components);
    ASSERT_TRUE(read) << read.error().message;
    EXPECT_TRUE(read->warnings.empty());
    const AudioMix back = audioMix(copy);
    EXPECT_EQ(back.buses, mix.buses);

    // A setting this build doesn't know is skipped with a warning; the rest still loads.
    const Result<Assets::SceneReadReport> unknown =
        Assets::readScene(*text + "\n[settings.MysteryBus]\nlevel = 1.0\n", copy, copyTransforms, m_components);
    ASSERT_TRUE(unknown) << unknown.error().message;
    EXPECT_FALSE(unknown->warnings.empty());
}
