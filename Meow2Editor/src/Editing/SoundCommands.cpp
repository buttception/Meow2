/// @file
/// @brief AssetCommands' sound commands (`sound.*`, `audio.*`; AssetCommands.h), apart from the material and texture
///        ones.

#include "Commands/CommandSchema.h"
#include "Editing/AssetCommands.h"
#include "Project/SceneDocument.h"

#include <Meow2/Assets/AssetManager.h>
#include <Meow2/Assets/Sound/SoundGroup.h>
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
    for (std::size_t index = 0; index < Audio::c_busCount; ++index)
    {
        const auto bus = static_cast<Audio::Bus>(index);
        volumes.insert(QString::fromUtf8(Audio::busName(bus)), static_cast<double>(audio.busVolume(bus)));
    }
    return volumes;
}

/// @brief Every bus's mix now: volume, level (fade × ducking), whether it's ducked, and its ducking and effects.
QJsonArray busStates(const Audio::AudioSystem& audio)
{
    QJsonArray list;
    for (std::size_t index = 0; index < Audio::c_busCount; ++index)
    {
        const auto bus = static_cast<Audio::Bus>(index);
        const Audio::BusMix mix = audio.busMix(bus);
        QJsonArray effects;
        for (const auto& [on, name] : {std::pair{mix.lowPass, u"lowPass"_s}, std::pair{mix.highPass, u"highPass"_s},
                                       std::pair{mix.echo, u"echo"_s}, std::pair{mix.reverb, u"reverb"_s}})
        {
            if (on)
            {
                effects.append(name);
            }
        }
        const Audio::Bus trigger = Audio::duckBus(mix.duckedBy);
        list.append(QJsonObject{
            {u"name"_s, QString::fromUtf8(Audio::busName(bus))},
            {u"volume"_s, static_cast<double>(audio.busVolume(bus))},
            {u"level"_s, static_cast<double>(audio.busLevel(bus))},
            {u"ducked"_s, audio.busDucked(bus)},
            {u"duckedBy"_s, trigger == Audio::Bus::Count ? u"none"_s : QString::fromUtf8(Audio::busName(trigger))},
            {u"effects"_s, effects}});
    }
    return list;
}

/// @brief The voices playing: sound, bus, volume, pitch, placement and time.
QJsonArray voiceStates(const Audio::AudioSystem& audio)
{
    QJsonArray list;
    for (const Audio::VoiceInfo& voice : audio.voices())
    {
        QJsonObject entry{{u"voice"_s, static_cast<qint64>(voice.id.value)},
                          {u"sound"_s, QString::fromStdString(voice.sound)},
                          {u"bus"_s, QString::fromUtf8(Audio::busName(voice.bus))},
                          {u"volume"_s, static_cast<double>(voice.volume)},
                          {u"pitch"_s, static_cast<double>(voice.pitch)},
                          {u"loop"_s, voice.loop},
                          {u"stopping"_s, voice.stopping},
                          {u"seconds"_s, voice.seconds},
                          {u"length"_s, voice.lengthSeconds}};
        if (voice.spatial)
        {
            entry.insert(u"position"_s,
                         QJsonArray{static_cast<double>(voice.position.x), static_cast<double>(voice.position.y),
                                    static_cast<double>(voice.position.z)});
            entry.insert(u"distance"_s, static_cast<double>(voice.distance));
            entry.insert(u"planar"_s, voice.planar);
        }
        list.append(entry);
    }
    return list;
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
         .description = u"Plays a sound once on the UI bus to listen to it (the previous preview stops); a sound group "
                        u"plays one of its sounds, picked and varied as in the game. Returns its length."_s,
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
            Result<AssetId> id = assetOf(parameters.value(u"sound").toString(),
                                         {".wav", ".mp3", ".flac", ".ogg", Assets::c_soundGroupExtension.data()});
            if (!id)
            {
                return Unexpected<Error>{id.error()};
            }
            if (!m_deps.sounds->isGroup(*id))
            {
                m_deps.sounds->forget(*id); // the file may have changed since it was loaded
            }
            // A group picks one of its sounds, as in the game (its sequence goes on from preview to preview).
            Result<Audio::SoundChoice> choice = m_deps.sounds->pick(*id, m_soundRandom);
            if (!choice)
            {
                return Unexpected<Error>{choice.error()};
            }
            const Audio::SoundId sound = choice->sound;
            m_deps.audio->stop(m_preview);
            const auto volume = static_cast<float>(std::clamp(parameters.value(u"volume").toDouble(1.0), 0.0, 1.0));
            Result<Audio::VoiceId> voice = m_deps.audio->play(
                sound, {.bus = Audio::Bus::Ui, .volume = volume * choice->volume, .pitch = choice->pitch});
            if (!voice)
            {
                return Unexpected<Error>{voice.error()};
            }
            m_preview = *voice;
            const Result<Audio::SoundInfo> info = m_deps.audio->soundInfo(sound);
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

    // ---- Sound groups: a .m2soundgroup lists sounds, one of which plays each time ----
    QJsonObject pick = propertySchema(
        u"string"_s, u"How a sound is picked: random, randomNoRepeat (never the last one again; the default), "
                     u"sequence (in order) or shuffle (each once per round)."_s);
    QJsonArray pickNames;
    for (const std::string_view name : Assets::c_soundPickNames)
    {
        pickNames.append(QString::fromUtf8(name));
    }
    pick.insert(u"enum", pickNames);
    const QJsonObject sounds = propertySchema(u"array"_s, u"The sounds: asset IDs or project paths."_s);
    const QJsonObject volumeVariation =
        propertySchema(u"number"_s, u"0 to 1: each play's volume is scaled by 1 ± up to this."_s);
    const QJsonObject pitchVariation =
        propertySchema(u"number"_s, u"0 to 1: each play's pitch is scaled by 1 ± up to this."_s);
    // Reads the group fields a command was given into `group`; fields not given keep their values.
    const auto readGroup = [this](const QJsonObject& parameters, Assets::SoundGroup& group) -> Result<void>
    {
        if (parameters.contains(u"sounds"))
        {
            group.sounds.clear();
            for (const QJsonValue& entry : parameters.value(u"sounds").toArray())
            {
                Result<AssetId> sound = assetOf(entry.toString(), c_soundExtensions);
                if (!sound)
                {
                    return Unexpected<Error>{sound.error()};
                }
                group.sounds.push_back(*sound);
            }
        }
        if (parameters.contains(u"pick"))
        {
            Result<Assets::SoundPick> mode =
                Assets::soundPickFromName(parameters.value(u"pick").toString().toStdString());
            if (!mode)
            {
                return Unexpected<Error>{mode.error()};
            }
            group.pick = *mode;
        }
        for (const auto& [key, target] : {std::pair{u"volumeVariation"_s, &group.volumeVariation},
                                          std::pair{u"pitchVariation"_s, &group.pitchVariation}})
        {
            if (parameters.contains(key))
            {
                const double value = parameters.value(key).toDouble(-1.0);
                if (!(value >= 0.0 && value <= 1.0))
                {
                    return fail(ErrorCode::InvalidArgument, std::format("{} must be 0 to 1", key.toStdString()));
                }
                *target = static_cast<float>(value);
            }
        }
        return {};
    };

    add({.name = u"soundGroup.create"_s,
         .description =
             u"Creates a sound group (.m2soundgroup): sounds of which one plays each time, picked by `pick`, "
             u"with random volume and pitch. Use its ID wherever a sound goes (AudioSource sound, "
             u"audio.play). Returns its asset ID."_s,
         .parameters = objectSchema(
             {{.name = u"path"_s,
               .schema = propertySchema(u"string"_s, u"Relative to the project folder, ending in .m2soundgroup."_s),
               .required = true},
              {.name = u"sounds"_s, .schema = sounds},
              {.name = u"pick"_s, .schema = pick},
              {.name = u"volumeVariation"_s, .schema = volumeVariation},
              {.name = u"pitchVariation"_s, .schema = pitchVariation}})},
        [this, readGroup](const QJsonObject& parameters) -> Result<CommandOutcome>
        {
            const QString path = parameters.value(u"path").toString();
            Result<std::string> source = m_deps.document.virtualPath(path, {Assets::c_soundGroupExtension.data()});
            if (!source)
            {
                return Unexpected<Error>{source.error()};
            }
            if (m_deps.assets.files().exists(*source))
            {
                return fail(ErrorCode::AlreadyExists, std::format("'{}' exists already", path.toStdString()));
            }
            Assets::SoundGroup group;
            if (Result<void> read = readGroup(parameters, group); !read)
            {
                return Unexpected<Error>{read.error()};
            }
            if (Result<void> written = m_deps.assets.files().writeText(*source, Assets::soundGroupText(group));
                !written)
            {
                return Unexpected<Error>{written.error()};
            }
            Result<AssetId> id = m_deps.assets.importSource(*source);
            if (!id)
            {
                return Unexpected<Error>{id.error()};
            }
            ++m_revision;
            MEOW2_LOG_INFO(m_deps.log, "Created {}", *source);
            return CommandOutcome{
                .result = QJsonObject{{u"id"_s, QString::fromStdString(id->uuid().toString())}, {u"path"_s, path}}};
        });

    add({.name = u"soundGroup.info"_s,
         .description = u"A sound group's sounds (ID and path), pick mode and variations."_s,
         .kind = CommandKind::Query,
         .parameters =
             objectSchema({{.name = u"soundGroup"_s,
                            .schema = propertySchema(u"string"_s, u"The group: its asset ID or project path."_s),
                            .required = true}})},
        [this](const QJsonObject& parameters) -> Result<CommandOutcome>
        {
            Result<AssetId> id =
                assetOf(parameters.value(u"soundGroup").toString(), {Assets::c_soundGroupExtension.data()});
            Result<Assets::SoundGroup> group = id ? Assets::readSoundGroup(m_deps.assets, *id)
                                                  : Result<Assets::SoundGroup>{Unexpected<Error>{id.error()}};
            if (!group)
            {
                return Unexpected<Error>{group.error()};
            }
            QJsonArray list;
            for (const AssetId sound : group->sounds)
            {
                list.append(QJsonObject{{u"id"_s, QString::fromStdString(sound.uuid().toString())},
                                        {u"path"_s, projectPathOf(sound)}});
            }
            return CommandOutcome{.result =
                                      QJsonObject{{u"id"_s, QString::fromStdString(id->uuid().toString())},
                                                  {u"path"_s, projectPathOf(*id)},
                                                  {u"sounds"_s, list},
                                                  {u"pick"_s, QString::fromUtf8(Assets::soundPickName(group->pick))},
                                                  {u"volumeVariation"_s, static_cast<double>(group->volumeVariation)},
                                                  {u"pitchVariation"_s, static_cast<double>(group->pitchVariation)}}};
        });

    add({.name = u"soundGroup.set"_s,
         .description = u"Changes a sound group: only the fields given (sounds replaces the whole list). Undoable."_s,
         .parameters =
             objectSchema({{.name = u"soundGroup"_s,
                            .schema = propertySchema(u"string"_s, u"The group: its asset ID or project path."_s),
                            .required = true},
                           {.name = u"sounds"_s, .schema = sounds},
                           {.name = u"pick"_s, .schema = pick},
                           {.name = u"volumeVariation"_s, .schema = volumeVariation},
                           {.name = u"pitchVariation"_s, .schema = pitchVariation}})},
        [this, readGroup](const QJsonObject& parameters) -> Result<CommandOutcome>
        {
            Result<AssetId> id =
                assetOf(parameters.value(u"soundGroup").toString(), {Assets::c_soundGroupExtension.data()});
            Result<Assets::SoundGroup> before = id ? Assets::readSoundGroup(m_deps.assets, *id)
                                                   : Result<Assets::SoundGroup>{Unexpected<Error>{id.error()}};
            if (!before)
            {
                return Unexpected<Error>{before.error()};
            }
            Assets::SoundGroup after = *before;
            if (Result<void> read = readGroup(parameters, after); !read)
            {
                return Unexpected<Error>{read.error()};
            }
            if (after == *before)
            {
                return CommandOutcome{};
            }
            const AssetId asset = *id;
            const auto apply = [this, asset](const Assets::SoundGroup& group)
            {
                if (Result<void> written = Assets::writeSoundGroup(m_deps.assets, asset, group); !written)
                {
                    MEOW2_LOG_ERROR(m_deps.log, "Sound group not written: {}", written.error());
                    return;
                }
                if (m_deps.sounds != nullptr)
                {
                    m_deps.sounds->forget(asset); // read again on its next play
                }
                ++m_revision;
            };
            apply(after);
            return CommandOutcome{.undoStep = UndoStep{.label = u"Change sound group "_s + projectPathOf(asset),
                                                       .undo = [apply, old = *before] { apply(old); },
                                                       .redo =
                                                           [apply, after]
                                                       {
                                                           apply(after);
                                                       }}};
        });

    add({.name = u"audio.state"_s,
         .description = u"The sound system: its library and output (device, silent), whether it's paused, how many "
                        u"sounds are loaded and voices playing, every bus's volume (0 to 1; `buses`), every bus's mix "
                        u"(`mix`: volume, level = fade × ducking, ducked, duckedBy, effects), the voices playing "
                        u"(`playing`: sound, bus, volume, pitch, loop, position and distance when placed, seconds, "
                        u"length), and whether the preview is playing."_s,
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
                result.insert(u"mix"_s, busStates(*m_deps.audio));
                result.insert(u"playing"_s, voiceStates(*m_deps.audio));
                result.insert(u"previewing"_s, m_deps.audio->isPlaying(m_preview));
            }
            return CommandOutcome{.result = result};
        });
}
} // namespace Meow2::Editor
