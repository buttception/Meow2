/// @file
/// @brief Tests for the audio module (#282): AudioSystem on its Manual output (no device, no thread: the test mixes),
///        sound settings, the audio components in scene files, and AudioScene playing a scene's sources.
///        Sounds are WAV files made by the tests. Skipped in a build without sound (MEOW2_AUDIO_BACKEND=None).

#include <Meow2/Assets/AssetManager.h>
#include <Meow2/Assets/SceneFile.h>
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
#include <Meow2/Platform/FileSystem/FileSystem.h>
#include <Meow2/Scene/Camera.h>
#include <Meow2/Scene/ComponentRegistry.h>
#include <Meow2/Scene/Scene.h>
#include <Meow2/Scene/TransformHierarchy.h>

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <format>
#include <functional>
#include <memory>
#include <memory_resource>
#include <numbers>
#include <string>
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
                                                                 .rolloff = 0.5F});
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
