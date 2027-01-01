#pragma once

/// @file
/// @brief EditorSettings: the editor preferences the settings window shows, kept in the editor's TOML config.

#include <Meow2/Core/Config/Config.h>
#include <Meow2/Core/Result.h>

#include <cstdint>
#include <functional>
#include <QJsonObject>
#include <QJsonValue>
#include <QString>
#include <vector>

namespace Meow2::Editor
{
/// @brief A setting's value type.
enum class SettingType
{
    Bool,    ///< On or off; a checkbox.
    Integer, ///< A whole number in [minimum, maximum]; a spin box.
    Choice   ///< One of a few names; a drop-down.
};

/// @brief `editor.gameAspectRatio`: the game viewport's shape.
inline constexpr const char* c_gameAspectRatioKey = "editor.gameAspectRatio";
/// @brief Its choices: `free` fills the window, the others are width:height.
inline constexpr const char* c_gameAspectRatios[] = {"free",  "1:1",  "5:4",  "4:3", "3:2",
                                                     "16:10", "16:9", "21:9", "9:16"};

/// @brief `editor.gameAntiAliasing`: how the game viewport's edges are smoothed within a frame.
inline constexpr const char* c_gameAntiAliasingKey = "editor.gameAntiAliasing";
/// @brief `editor.viewAntiAliasing`: how the editor viewport's are.
inline constexpr const char* c_viewAntiAliasingKey = "editor.viewAntiAliasing";
/// @brief `editor.gameUpscaling`: what smooths and upscales the game viewport.
inline constexpr const char* c_gameUpscalingKey = "editor.gameUpscaling";
/// @brief `editor.gameUpscalingQuality`: how large its scene is drawn then.
inline constexpr const char* c_gameUpscalingQualityKey = "editor.gameUpscalingQuality";
/// @brief `editor.gameUpscalingSharpness`: FSR's sharpening in percent.
inline constexpr const char* c_gameUpscalingSharpnessKey = "editor.gameUpscalingSharpness";

/// @brief One editor preference: its config key, how to show it, its range. Plain data.
struct SettingInfo
{
    QString key{};                           ///< Dotted config key, e.g. `editor.undoLimit`.
    QString label{};                         ///< What the settings window calls it.
    QString description{};                   ///< One sentence: what it changes (tooltip, MCP).
    SettingType type = SettingType::Integer; ///< Its type.
    std::int64_t defaultValue = 0;  ///< The value when the config has none (0 or 1 for a Bool, a Choice's index).
    std::int64_t minimum = 0;       ///< Smallest allowed value (Integer only).
    std::int64_t maximum = 0;       ///< Largest allowed value (Integer only).
    std::vector<QString> choices{}; ///< The names (Choice only), as saved.
    bool needsRestart = false;      ///< Read at startup only, so a change shows after the editor restarts.
};

/// @brief The editor's preferences: a fixed list of SettingInfo, read from and written to the editor's Config.
///
/// The settings window and the `settings.*` commands both work through it, so a value set from the window, over MCP
/// or by hand in `Meow2Editor.toml` is checked the same way. set() saves the file at once: a preference shouldn't be
/// lost because the editor crashed before it exited.
/// @par Thread safety
/// Not thread-safe; the main thread only (Config isn't thread-safe either).
/// @par Lifetime
/// The Config must outlive it.
class EditorSettings
{
public:
    /// @brief The settings over a config.
    /// @param config The editor's settings file.
    explicit EditorSettings(Config::Config& config);

    /// @brief Every setting, in the order the window shows them.
    /// @return The list.
    [[nodiscard]] const std::vector<SettingInfo>& list() const
    {
        return m_settings;
    }

    /// @brief Looks a setting up.
    /// @param key Its config key.
    /// @return Its info, or null if it isn't an editor setting.
    [[nodiscard]] const SettingInfo* find(const QString& key) const;

    /// @brief A setting's current value: the config's, or its default.
    /// @param key Its config key.
    /// @return A bool or a number; null if the key isn't an editor setting.
    [[nodiscard]] QJsonValue value(const QString& key) const;

    /// @brief An integer setting's value, clamped to its range.
    /// @param key Its config key.
    /// @return The value; 0 if the key isn't an editor setting.
    [[nodiscard]] std::int64_t intValue(const QString& key) const;

    /// @brief Checks and stores a value, then saves the config file.
    /// @param key   The setting's config key.
    /// @param value A bool for a Bool setting, a whole number in range for an Integer one.
    /// @return Nothing, NotFound for a key that isn't an editor setting, InvalidArgument for a wrong type or a value
    ///         out of range (nothing is stored then), or the save's IoError (the value is still set for this run).
    Result<void> set(const QString& key, const QJsonValue& value);

    /// @brief The settings file underneath, for what the editor keeps that isn't a preference of the settings
    ///        window (the dock layout).
    /// @return The config.
    [[nodiscard]] Config::Config& config()
    {
        return m_config;
    }

    /// @brief A setting as JSON: key, label, description, type, value, default, range, needsRestart. For the
    ///        `settings.list` query.
    /// @param info The setting.
    /// @return The object.
    [[nodiscard]] QJsonObject toJson(const SettingInfo& info) const;

    /// @brief Sets what to call after a setting changes (the audio volumes apply at once). One hook; a later call
    ///        replaces it.
    /// @param onChanged Called with the changed key after the value is stored; empty: nothing is called.
    void setOnChanged(std::function<void(const QString&)> onChanged)
    {
        m_onChanged = std::move(onChanged);
    }

private:
    Config::Config& m_config;
    std::vector<SettingInfo> m_settings;
    std::function<void(const QString&)> m_onChanged; ///< setOnChanged().
};

/// @brief `editor.undoLimit`: how many steps the undo history keeps.
inline constexpr const char* c_undoLimitKey = "editor.undoLimit";

/// @brief `audio.masterVolume`: the master bus, in percent.
inline constexpr const char* c_masterVolumeKey = "audio.masterVolume";
/// @brief `audio.musicVolume`: the music bus, in percent.
inline constexpr const char* c_musicVolumeKey = "audio.musicVolume";
/// @brief `audio.effectsVolume`: the effects bus, in percent.
inline constexpr const char* c_effectsVolumeKey = "audio.effectsVolume";
/// @brief `audio.uiVolume`: the UI bus, in percent.
inline constexpr const char* c_uiVolumeKey = "audio.uiVolume";
/// @brief `audio.voiceVolume`: the voice (dialogue) bus, in percent.
inline constexpr const char* c_voiceVolumeKey = "audio.voiceVolume";
} // namespace Meow2::Editor
