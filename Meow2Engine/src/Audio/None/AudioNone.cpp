/// @file
/// @brief AudioSystem in a build without sound (`MEOW2_AUDIO_BACKEND=None`): create() refuses, so nothing else runs.

#include <Meow2/Audio/AudioSystem.h>

namespace Meow2::Audio
{
std::string_view audioBackendName() noexcept
{
    return "None";
}

bool audioAvailable() noexcept
{
    return false;
}

/// @brief Nothing: no AudioSystem is ever made in this build.
struct AudioSystem::Impl
{
};

AudioSystem::AudioSystem(std::unique_ptr<Impl> impl)
    : m_impl(std::move(impl))
{
}

AudioSystem::~AudioSystem() = default;

Result<std::unique_ptr<AudioSystem>> AudioSystem::create(Log::Logger& /*log*/, const AudioDesc& /*desc*/)
{
    return fail(ErrorCode::Unsupported, "this build has no sound (MEOW2_AUDIO_BACKEND=None)");
}

// The rest can't be reached (create() never makes a system); they keep the class complete for the linker.
Result<SoundId> AudioSystem::loadSound(std::string_view /*name*/, std::vector<std::byte> /*bytes*/,
                                       SoundLoading /*loading*/)
{
    return fail(ErrorCode::Unsupported, "no sound in this build");
}

void AudioSystem::unloadSound(SoundId /*sound*/) {}

Result<SoundInfo> AudioSystem::soundInfo(SoundId /*sound*/) const
{
    return fail(ErrorCode::Unsupported, "no sound in this build");
}

Result<VoiceId> AudioSystem::play(SoundId /*sound*/, const PlayDesc& /*desc*/)
{
    return fail(ErrorCode::Unsupported, "no sound in this build");
}

void AudioSystem::stop(VoiceId /*voice*/, float /*fadeSeconds*/) {}

void AudioSystem::setVolume(VoiceId /*voice*/, float /*volume*/, float /*fadeSeconds*/) {}

void AudioSystem::setPosition(VoiceId /*voice*/, const Math::Vec3& /*position*/) {}

bool AudioSystem::isPlaying(VoiceId /*voice*/) const
{
    return false;
}

void AudioSystem::stopAll() {}

void AudioSystem::setPaused(bool /*paused*/) {}

bool AudioSystem::paused() const
{
    return false;
}

void AudioSystem::setListener(const Math::Vec3& /*position*/, const Math::Vec3& /*forward*/, const Math::Vec3& /*up*/)
{
}

void AudioSystem::setBusVolume(Bus /*bus*/, float /*volume*/) {}

float AudioSystem::busVolume(Bus /*bus*/) const
{
    return 0.0F;
}

void AudioSystem::fadeBus(Bus /*bus*/, float /*level*/, float /*fadeSeconds*/) {}

float AudioSystem::busLevel(Bus /*bus*/) const
{
    return 0.0F;
}

bool AudioSystem::busDucked(Bus /*bus*/) const
{
    return false;
}

void AudioSystem::setBusMix(Bus /*bus*/, const BusMix& /*mix*/) {}

BusMix AudioSystem::busMix(Bus /*bus*/) const
{
    return {};
}

void AudioSystem::setPlanarWidth(float /*metres*/) {}

float AudioSystem::planarWidth() const
{
    return 10.0F;
}

std::vector<VoiceInfo> AudioSystem::voices() const
{
    return {};
}

void AudioSystem::update() {}

std::size_t AudioSystem::readFrames(std::span<float> /*interleaved*/)
{
    return 0;
}

AudioStats AudioSystem::stats() const
{
    return {};
}
} // namespace Meow2::Audio
