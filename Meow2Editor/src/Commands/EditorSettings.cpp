/// @file
/// @brief EditorSettings (EditorSettings.h).

#include "Commands/EditorSettings.h"

#include "Commands/UndoStack.h"

#include <Meow2/Core/Time/GameLoopConfig.h>

#include <algorithm>
#include <cmath>
#include <format>
#include <QJsonArray>
#include <QStringList>
#include <utility>

namespace Meow2::Editor
{
using namespace Qt::StringLiterals;

namespace
{
/// @brief A bus volume in percent (techstack §3 Audio): applied at once through the change hook.
SettingInfo volumeSetting(const char* key, QString label, QString description)
{
    return {.key = QString::fromLatin1(key),
            .label = std::move(label),
            .description = std::move(description),
            .type = SettingType::Integer,
            .defaultValue = 100,
            .minimum = 0,
            .maximum = 100};
}

/// @brief The editor's preferences, in the order the settings window shows them.
std::vector<SettingInfo> editorSettingList()
{
    return {
        {.key = QString::fromLatin1(c_undoLimitKey),
         .label = u"Undo steps"_s,
         .description = u"How many steps Edit → Undo can go back."_s,
         .type = SettingType::Integer,
         .defaultValue = static_cast<std::int64_t>(UndoStack::c_defaultLimit),
         .minimum = 10,
         .maximum = 10000},
        {.key = u"editor.gameRenderScale"_s,
         .label = u"Game view render scale (%)"_s,
         .description = u"The game viewport draws the scene at this share of its size, then scales it up."_s,
         .type = SettingType::Integer,
         .defaultValue = 100,
         .minimum = 25,
         .maximum = 100},
        {.key = QString::fromLatin1(c_gameAspectRatioKey),
         .label = u"Game view aspect ratio"_s,
         .description = u"The game viewport's shape: free fills its window, the others keep width:height with black "
                        u"bars around it."_s,
         .type = SettingType::Choice,
         .choices = {std::begin(c_gameAspectRatios), std::end(c_gameAspectRatios)}},
        {.key = QString::fromLatin1(c_gameAntiAliasingKey),
         .label = u"Game view anti-aliasing"_s,
         .description = u"Smooths edges within each frame: off, fxaa (cheap, 2D too) or msaa2, msaa4, msaa8 (samples "
                        u"per pixel, drawn forward). Upscaling replaces it."_s,
         .type = SettingType::Choice,
         .choices = {u"off"_s, u"fxaa"_s, u"msaa2"_s, u"msaa4"_s, u"msaa8"_s}},
        {.key = QString::fromLatin1(c_viewAntiAliasingKey),
         .label = u"Editor view anti-aliasing"_s,
         .description = u"The same for the editor viewport. With msaa it's drawn forward, so it shows no ambient "
                        u"occlusion, screen reflections or ray-traced shadows."_s,
         .type = SettingType::Choice,
         .choices = {u"off"_s, u"fxaa"_s, u"msaa2"_s, u"msaa4"_s, u"msaa8"_s}},
        {.key = QString::fromLatin1(c_gameUpscalingKey),
         .label = u"Game view upscaling"_s,
         .description = u"Smooths edges and rebuilds the game view from several frames: off, taa (the engine's own) or "
                        u"fsr (AMD FSR)."_s,
         .type = SettingType::Choice,
         .choices = {u"off"_s, u"taa"_s, u"fsr"_s}},
        {.key = QString::fromLatin1(c_gameUpscalingQualityKey),
         .label = u"Game view upscaling quality"_s,
         .description = u"With upscaling on, how large the scene is drawn: native is full size, ultraPerformance a "
                        u"third of the width and height."_s,
         .type = SettingType::Choice,
         .defaultValue = 1,
         .choices = {u"native"_s, u"quality"_s, u"balanced"_s, u"performance"_s, u"ultraPerformance"_s}},
        {.key = QString::fromLatin1(c_gameUpscalingSharpnessKey),
         .label = u"Game view FSR sharpness (%)"_s,
         .description = u"How much FSR sharpens the picture it rebuilt; 0 is not at all."_s,
         .type = SettingType::Integer,
         .defaultValue = 0,
         .minimum = 0,
         .maximum = 100},
        {.key = u"editor.snap.translate"_s,
         .label = u"Move snap (cm)"_s,
         .description = u"With snapping on (or Ctrl held), the move gizmo moves in steps of this many centimetres."_s,
         .type = SettingType::Integer,
         .defaultValue = 50,
         .minimum = 1,
         .maximum = 100000},
        {.key = u"editor.snap.angle"_s,
         .label = u"Rotate snap (°)"_s,
         .description = u"With snapping on (or Ctrl held), the rotate gizmo turns in steps of this many degrees."_s,
         .type = SettingType::Integer,
         .defaultValue = 15,
         .minimum = 1,
         .maximum = 180},
        {.key = u"editor.snap.scale"_s,
         .label = u"Scale snap (%)"_s,
         .description = u"With snapping on (or Ctrl held), the scale gizmo snaps to multiples of this percentage."_s,
         .type = SettingType::Integer,
         .defaultValue = 10,
         .minimum = 1,
         .maximum = 1000},
        {.key = u"editor.console.followNewest"_s,
         .label = u"Console follows new lines"_s,
         .description = u"Whether the console starts scrolled to the newest line and stays there."_s,
         .type = SettingType::Bool,
         .defaultValue = 1,
         .needsRestart = true},
        {.key = u"jobs.threadCount"_s,
         .label = u"Job threads"_s,
         .description = u"Threads that run engine jobs; 0 means one per hardware thread."_s,
         .type = SettingType::Integer,
         .defaultValue = 0,
         .minimum = 0,
         .maximum = 256,
         .needsRestart = true},
        {.key = u"loop.fixedStepHz"_s,
         .label = u"Fixed steps per second"_s,
         .description = u"How often physics and gameplay simulation step."_s,
         .type = SettingType::Integer,
         .defaultValue = Time::c_defaultFixedStepHz,
         .minimum = Time::c_minFixedStepHz,
         .maximum = Time::c_maxFixedStepHz,
         .needsRestart = true},
        {.key = u"loop.maxFixedSteps"_s,
         .label = u"Most fixed steps per frame"_s,
         .description = u"Caps the catch-up steps after a slow frame."_s,
         .type = SettingType::Integer,
         .defaultValue = Time::c_defaultMaxFixedSteps,
         .minimum = 1,
         .maximum = Time::c_maxMaxFixedSteps,
         .needsRestart = true},
        volumeSetting(c_masterVolumeKey, u"Master volume (%)"_s, u"Everything the editor plays."_s),
        volumeSetting(c_musicVolumeKey, u"Music volume (%)"_s, u"AudioSources on the music bus."_s),
        volumeSetting(c_effectsVolumeKey, u"Effects volume (%)"_s,
                      u"AudioSources on the effects bus (3D sounds, by default)."_s),
        volumeSetting(c_uiVolumeKey, u"UI volume (%)"_s, u"The UI bus: interface sounds and sound previews."_s),
        volumeSetting(c_voiceVolumeKey, u"Voice volume (%)"_s, u"AudioSources on the voice bus (dialogue)."_s),
    };
}
} // namespace

EditorSettings::EditorSettings(Config::Config& config)
    : m_config(config)
    , m_settings(editorSettingList())
{
}

const SettingInfo* EditorSettings::find(const QString& key) const
{
    const auto found = std::ranges::find(m_settings, key, &SettingInfo::key);
    return found == m_settings.end() ? nullptr : &*found;
}

QJsonValue EditorSettings::value(const QString& key) const
{
    const SettingInfo* info = find(key);
    if (info == nullptr)
    {
        return {};
    }
    if (info->type == SettingType::Bool)
    {
        return m_config.getBool(key.toStdString(), info->defaultValue != 0);
    }
    if (info->type == SettingType::Choice)
    {
        return info->choices.at(static_cast<std::size_t>(intValue(key)));
    }
    return static_cast<double>(intValue(key)); // JSON numbers are doubles; settings stay far below 2^53
}

std::int64_t EditorSettings::intValue(const QString& key) const
{
    const SettingInfo* info = find(key);
    if (info == nullptr)
    {
        return 0;
    }
    if (info->type == SettingType::Bool)
    {
        return m_config.getBool(key.toStdString(), info->defaultValue != 0) ? 1 : 0;
    }
    if (info->type == SettingType::Choice)
    {
        const auto found =
            std::ranges::find(info->choices, QString::fromStdString(m_config.getString(key.toStdString(), "")));
        return found == info->choices.end() ? info->defaultValue : found - info->choices.begin();
    }
    // A hand-edited file may hold anything; the editor only ever sees a value in range.
    return std::clamp(m_config.getInt(key.toStdString(), info->defaultValue), info->minimum, info->maximum);
}

Result<void> EditorSettings::set(const QString& key, const QJsonValue& value)
{
    const SettingInfo* info = find(key);
    if (info == nullptr)
    {
        return fail(ErrorCode::NotFound, std::format("'{}' isn't an editor setting", key.toStdString()));
    }
    const std::string keyText = key.toStdString();
    if (info->type == SettingType::Bool)
    {
        if (!value.isBool())
        {
            return fail(ErrorCode::InvalidArgument, std::format("{} takes true or false", keyText));
        }
        m_config.setBool(keyText, value.toBool());
    }
    else if (info->type == SettingType::Choice)
    {
        if (!value.isString() || std::ranges::find(info->choices, value.toString()) == info->choices.end())
        {
            return fail(ErrorCode::InvalidArgument,
                        std::format("{} takes one of: {}", keyText,
                                    QStringList(info->choices.begin(), info->choices.end()).join(u", ").toStdString()));
        }
        m_config.setString(keyText, value.toString().toStdString());
    }
    else
    {
        const double number = value.toDouble(std::nan(""));
        if (!value.isDouble() || std::trunc(number) != number || number < static_cast<double>(info->minimum) ||
            number > static_cast<double>(info->maximum))
        {
            return fail(ErrorCode::InvalidArgument,
                        std::format("{} takes a whole number from {} to {}", keyText, info->minimum, info->maximum));
        }
        m_config.setInt(keyText, static_cast<std::int64_t>(number));
    }
    if (m_onChanged)
    {
        m_onChanged(key);
    }
    return m_config.save();
}

QJsonObject EditorSettings::toJson(const SettingInfo& info) const
{
    QJsonObject json{{u"key"_s, info.key},
                     {u"label"_s, info.label},
                     {u"description"_s, info.description},
                     {u"type"_s, info.type == SettingType::Bool     ? u"boolean"_s
                                 : info.type == SettingType::Choice ? u"string"_s
                                                                    : u"integer"_s},
                     {u"value"_s, value(info.key)},
                     {u"needsRestart"_s, info.needsRestart}};
    if (info.type == SettingType::Bool)
    {
        json.insert(u"default", info.defaultValue != 0);
    }
    else if (info.type == SettingType::Choice)
    {
        json.insert(u"default", info.choices.at(static_cast<std::size_t>(info.defaultValue)));
        json.insert(u"enum", QJsonArray::fromStringList({info.choices.begin(), info.choices.end()}));
    }
    else
    {
        json.insert(u"default", static_cast<double>(info.defaultValue));
        json.insert(u"minimum", static_cast<double>(info.minimum));
        json.insert(u"maximum", static_cast<double>(info.maximum));
    }
    return json;
}
} // namespace Meow2::Editor
