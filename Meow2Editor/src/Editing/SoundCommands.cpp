/// @file
/// @brief AssetCommands' sound commands (`sound.*`, `audio.*`; AssetCommands.h), apart from the material and texture
///        ones.

#include "Commands/CommandSchema.h"
#include "Editing/AssetCommands.h"

#include <Meow2/Assets/AssetManager.h>
#include <Meow2/Assets/Sound/SoundSettings.h>
#include <Meow2/Audio/AudioSystem.h>
#include <Meow2/Audio/SoundBank.h>
#include <Meow2/Platform/FileSystem/FileSystem.h>

#include <algorithm>
#include <format>
#include <QJsonArray>
#include <QJsonObject>

namespace Meow2::Editor
{
using namespace Qt::StringLiterals;

namespace
{
/// @brief The extensions sound assets have (Assets::c_soundExtensions).
constexpr std::initializer_list<const char*> c_soundExtensions{".wav", ".mp3", ".flac", ".ogg"};

/// @brief A sound parameter: an ID or a project path.
QJsonObject soundParameter()
{
    return propertySchema(u"string"_s, u"The sound. Its asset ID, or its path in the project."_s);
}

/// @brief Every bus's volume, by name.
QJsonObject busVolumes(const Audio::AudioSystem& audio)
{
    QJsonObject volumes;
    for (const Audio::Bus bus : {Audio::Bus::Master, Audio::Bus::Music, Audio::Bus::Effects, Audio::Bus::Ui})
    {
        volumes.insert(QString::fromUtf8(Audio::busName(bus)), static_cast<double>(audio.busVolume(bus)));
    }
    return volumes;
}
} // namespace

void AssetCommands::registerSoundCommands()
{
    const auto add = [this](CommandInfo info, CommandHandler handler)
    {
        m_names.push_back(info.name);
        [[maybe_unused]] const Result<void> added = m_deps.commands.add(std::move(info), std::move(handler));
    };
    // Every sound command needs the audio system: an editor without one (MEOW2_AUDIO_BACKEND=None) refuses them.
    const auto audioReady = [this]() -> Result<void>
    {
        if (m_deps.audio == nullptr || m_deps.sounds == nullptr)
        {
            return fail(ErrorCode::Unsupported, "this editor runs without sound");
        }
        return {};
    };

    add({.name = u"sound.info"_s,
         .description = u"A sound's length, channels and rate, its loading setting (auto, decode or stream) and "
                        u"whether it's streamed, and its file size."_s,
         .kind = CommandKind::Query,
         .parameters = objectSchema({{.name = u"sound"_s, .schema = soundParameter(), .required = true}})},
        [this, audioReady](const QJsonObject& parameters) -> Result<CommandOutcome>
        {
            Result<AssetId> id = assetOf(parameters.value(u"sound").toString(), c_soundExtensions);
            if (!id)
            {
                return Unexpected<Error>{id.error()};
            }
            Result<Assets::SoundSettings> settings = Assets::readSoundSettings(m_deps.assets, *id);
            if (!settings)
            {
                return Unexpected<Error>{settings.error()};
            }
            QJsonObject result{{u"id"_s, QString::fromStdString(id->uuid().toString())},
                               {u"path"_s, projectPathOf(*id)},
                               {u"loading"_s, QString::fromUtf8(Assets::soundLoadingName(settings->loading))}};
            if (const std::optional<Assets::AssetRecord> record = m_deps.assets.find(*id))
            {
                if (Result<std::uint64_t> size = m_deps.assets.files().fileSize(record->sourcePath); size)
                {
                    result.insert(u"bytes"_s, static_cast<qint64>(*size));
                }
            }
            if (Result<void> ready = audioReady(); !ready)
            {
                return CommandOutcome{.result = result}; // the settings still mean something without sound
            }
            Result<Audio::SoundId> sound = m_deps.sounds->get(*id);
            Result<Audio::SoundInfo> info =
                sound ? m_deps.audio->soundInfo(*sound) : Result<Audio::SoundInfo>{Unexpected<Error>{sound.error()}};
            if (!info)
            {
                return Unexpected<Error>{info.error()};
            }
            result.insert(u"seconds"_s, info->seconds);
            result.insert(u"channels"_s, static_cast<qint64>(info->channels));
            result.insert(u"sampleRate"_s, static_cast<qint64>(info->sampleRate));
            result.insert(u"streamed"_s, info->loading == Audio::SoundLoading::Stream);
            return CommandOutcome{.result = result};
        });

    QJsonObject loading = propertySchema(
        u"string"_s, u"auto (streamed above 1 MiB, decoded below), decode (at load) or stream (while playing)."_s);
    loading.insert(u"enum", QJsonArray{u"auto"_s, u"decode"_s, u"stream"_s});
    add({.name = u"sound.setSettings"_s,
         .description = u"Changes how a sound is loaded (saved in its .meta); it's loaded again the next time it "
                        u"plays. Undoable."_s,
         .parameters = objectSchema({{.name = u"sound"_s, .schema = soundParameter(), .required = true},
                                     {.name = u"loading"_s, .schema = loading, .required = true}})},
        [this](const QJsonObject& parameters) -> Result<CommandOutcome>
        {
            Result<AssetId> id = assetOf(parameters.value(u"sound").toString(), c_soundExtensions);
            Result<Assets::SoundSettings> before = id ? Assets::readSoundSettings(m_deps.assets, *id)
                                                      : Result<Assets::SoundSettings>{Unexpected<Error>{id.error()}};
            Result<Assets::SoundLoadingSetting> setting =
                Assets::soundLoadingFromName(parameters.value(u"loading").toString().toStdString());
            if (!before || !setting)
            {
                return Unexpected<Error>{!before ? before.error() : setting.error()};
            }
            const Assets::SoundSettings after{.loading = *setting};
            if (after == *before)
            {
                return CommandOutcome{};
            }
            const AssetId sound = *id;
            const auto apply = [this, sound](const Assets::SoundSettings& settings)
            {
                if (Result<void> written = Assets::writeSoundSettings(m_deps.assets, sound, settings); !written)
                {
                    MEOW2_LOG_ERROR(m_deps.log, "Sound settings not written: {}", written.error());
                    return;
                }
                if (m_deps.sounds != nullptr)
                {
                    m_deps.sounds->forget(sound); // loaded the new way next time
                }
                ++m_revision;
            };
            apply(after);
            return CommandOutcome{.undoStep = UndoStep{.label = u"Change settings of "_s + projectPathOf(sound),
                                                       .undo = [apply, old = *before] { apply(old); },
                                                       .redo =
                                                           [apply, after]
                                                       {
                                                           apply(after);
                                                       }}};
        });

    add({.name = u"sound.preview"_s,
         .description = u"Plays a sound once on the UI bus to listen to it (the previous preview stops). Returns its "
                        u"length."_s,
         .kind = CommandKind::Query, // nothing in the project changes, so nothing to undo
         .parameters =
             objectSchema({{.name = u"sound"_s, .schema = soundParameter(), .required = true},
                           {.name = u"volume"_s, .schema = propertySchema(u"number"_s, u"0 to 1 (1 by default)."_s)}})},
        [this, audioReady](const QJsonObject& parameters) -> Result<CommandOutcome>
        {
            if (Result<void> ready = audioReady(); !ready)
            {
                return Unexpected<Error>{ready.error()};
            }
            Result<AssetId> id = assetOf(parameters.value(u"sound").toString(), c_soundExtensions);
            if (!id)
            {
                return Unexpected<Error>{id.error()};
            }
            m_deps.sounds->forget(*id); // the file may have changed since it was loaded
            Result<Audio::SoundId> sound = m_deps.sounds->get(*id);
            if (!sound)
            {
                return Unexpected<Error>{sound.error()};
            }
            m_deps.audio->stop(m_preview);
            const auto volume = static_cast<float>(std::clamp(parameters.value(u"volume").toDouble(1.0), 0.0, 1.0));
            Result<Audio::VoiceId> voice = m_deps.audio->play(*sound, {.bus = Audio::Bus::Ui, .volume = volume});
            if (!voice)
            {
                return Unexpected<Error>{voice.error()};
            }
            m_preview = *voice;
            const Result<Audio::SoundInfo> info = m_deps.audio->soundInfo(*sound);
            return CommandOutcome{.result = QJsonObject{{u"seconds"_s, info ? info->seconds : 0.0}}};
        });

    add({.name = u"sound.stopPreview"_s,
         .description = u"Stops the sound sound.preview is playing."_s,
         .kind = CommandKind::Query},
        [this](const QJsonObject&) -> Result<CommandOutcome>
        {
            if (m_deps.audio != nullptr)
            {
                m_deps.audio->stop(m_preview);
            }
            m_preview = {};
            return CommandOutcome{};
        });

    add({.name = u"audio.state"_s,
         .description = u"The sound system: its library and output (device, silent), whether it's paused, how many "
                        u"sounds are loaded and voices playing, and every bus's volume (0 to 1), and whether the "
                        u"preview is playing."_s,
         .kind = CommandKind::Query},
        [this](const QJsonObject&) -> Result<CommandOutcome>
        {
            QJsonObject result{{u"library"_s, QString::fromUtf8(Audio::audioBackendName())},
                               {u"available"_s, m_deps.audio != nullptr}};
            if (m_deps.audio != nullptr)
            {
                const Audio::AudioStats stats = m_deps.audio->stats();
                const auto output = stats.output == Audio::AudioOutput::Device   ? u"device"_s
                                    : stats.output == Audio::AudioOutput::Silent ? u"silent"_s
                                                                                 : u"manual"_s;
                result.insert(u"output"_s, output);
                result.insert(u"sampleRate"_s, static_cast<qint64>(stats.sampleRate));
                result.insert(u"paused"_s, m_deps.audio->paused());
                result.insert(u"sounds"_s, static_cast<qint64>(stats.sounds));
                result.insert(u"voices"_s, static_cast<qint64>(stats.voices));
                result.insert(u"buses"_s, busVolumes(*m_deps.audio));
                result.insert(u"previewing"_s, m_deps.audio->isPlaying(m_preview));
            }
            return CommandOutcome{.result = result};
        });
}
} // namespace Meow2::Editor
