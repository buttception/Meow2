#pragma once

/// @file
/// @brief AnimationDock: previews the selected model's animations and edits their events.

#include "Commands/EditorCommandRegistry.h"
#include "Viewports/GameTypes.h"

#include <Meow2/Core/Id/Uuid.h>
#include <Meow2/Core/Log/Logger.h>
#include <Meow2/Game/GameWorld.h>

#include <cstdint>
#include <memory>
#include <QDockWidget>
#include <vector>

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QPushButton;

namespace Meow2::Editor
{
class AnimationTimeline;
class SceneEditor;

/// @brief The Animation window: for the selected entity, or the nearest one above it with an Animator, a drop-down of
///        its model's animations and a timeline.
///
/// - **Preview:** dragging the playhead or pressing Play shows the animation in the scene view (`animation.preview`),
///   without changing the scene. Stop, another selection, closing the window or playing the game ends it.
/// - **Events:** double-click the row under the ruler, or Add event at the playhead; drag to move, type to rename,
///   Delete removes. Each is one `animation.setEvents`, so it can be undone.
/// - **While the game plays** it follows the Animator, and changes nothing.
/// @par Thread safety
/// Not thread-safe; the GUI thread.
class AnimationDock final : public QDockWidget
{
public:
    /// @brief The dock; refresh() fills it.
    /// @param commands Runs the `animation.*` commands.
    /// @param editor   The selection.
    /// @param world    The scene and its animations.
    /// @param log      Commands that failed.
    /// @param parent   The main window.
    AnimationDock(EditorCommandRegistry& commands, SceneEditor& editor, GameWorld& world, Log::Logger& log,
                  QWidget* parent = nullptr);

    /// @brief One frame: follows the selection and the game, and moves a playing preview on.
    /// @param seconds Since the last one.
    void refresh(float seconds);

    /// @brief Shows an animation of the model.
    /// @param animation Its ID.
    void showAnimation(AssetId animation);

    /// @brief Moves the playhead and previews the animation there.
    /// @param time Seconds, within the animation.
    void scrub(float time);

    /// @brief Starts or pauses the preview.
    /// @param play Whether its time passes.
    void setPreviewPlaying(bool play);

    /// @brief Ends the preview: the model is drawn as the scene has it.
    void stopPreview();

    /// @brief Adds an event named "event" and selects it, for its name to be typed.
    /// @param time Seconds.
    void addEvent(float time);

    /// @brief Whether the scene view shows the preview.
    /// @return True from scrub() or setPreviewPlaying() to stopPreview().
    [[nodiscard]] bool previewing() const
    {
        return m_previewing;
    }

    /// @brief The animation shown.
    /// @return Its ID; invalid without one.
    [[nodiscard]] AssetId animation() const
    {
        return m_animation;
    }

    /// @brief The playhead.
    /// @return Seconds.
    [[nodiscard]] float time() const
    {
        return m_time;
    }

    /// @brief The timeline (tests).
    /// @return It.
    [[nodiscard]] AnimationTimeline& timeline()
    {
        return *m_timeline;
    }

private:
    /// @brief The selected entity, or the nearest one above it, with an Animator; null without one.
    [[nodiscard]] entt::entity target() const;
    /// @brief Fills the drop-down with the animations of the target's model.
    void fillAnimations(entt::entity target);
    /// @brief Sends the preview to the scene view; ends it when that isn't possible.
    void showPreview();
    /// @brief Replaces the animation's events; `select` is the one to select afterwards, by its time and name.
    void setEvents(std::vector<Assets::AnimationEventMark> events, const Assets::AnimationEventMark* select);
    /// @brief The selected event's name into the field, and what can be pressed.
    void showSelected();
    /// @brief Runs a command; a failure is logged.
    bool run(const QString& name, const QJsonObject& parameters);

    EditorCommandRegistry& m_commands;
    SceneEditor& m_editor;
    GameWorld& m_world;
    Log::Logger& m_log;
    EntityId m_entity;                              ///< The Animator's entity; invalid without one.
    AssetId m_animation;                            ///< animation().
    std::shared_ptr<const Animation::Rig> m_listed; ///< The model the drop-down lists.
    std::uint64_t m_listedRevision = 0;             ///< GameWorld::revision() then.
    float m_time = 0.0F;                            ///< time().
    bool m_previewing = false;                      ///< previewing().
    bool m_playing = false;                         ///< The preview's time passes.
    QLabel* m_title = nullptr;                      ///< The entity, or what to do to get one.
    QComboBox* m_animations = nullptr;              ///< The model's animations.
    QPushButton* m_playButton = nullptr;            ///< Preview: play or pause.
    QPushButton* m_stopButton = nullptr;            ///< Ends the preview.
    QCheckBox* m_loop = nullptr;                    ///< Whether a playing preview starts again.
    QLabel* m_clock = nullptr;                      ///< "0.40 / 1.00 s".
    AnimationTimeline* m_timeline = nullptr;        ///< The ruler and events.
    QPushButton* m_addButton = nullptr;             ///< Adds an event at the playhead.
    QLineEdit* m_name = nullptr;                    ///< The selected event's name.
    QPushButton* m_removeButton = nullptr;          ///< Removes the selected event.
};
} // namespace Meow2::Editor
