#pragma once

/// @file
/// @brief AnimationTimeline: a ruler of an animation's seconds with a playhead and its events.

#include <Meow2/Assets/AssetManager.h>

#include <functional>
#include <QWidget>
#include <vector>

namespace Meow2::Editor
{
/// @brief What the timeline asks for; the AnimationDock does it. Unset ones are ignored. Plain data.
struct TimelineActions
{
    std::function<void(float time)> scrub{};           ///< The playhead was dragged here.
    std::function<void(float time)> add{};             ///< Double-click beside the events: make one here.
    std::function<void(int event, float time)> move{}; ///< An event was dropped here.
    std::function<void(int event)> remove{};           ///< Delete was pressed on the selected event.
    std::function<void(int event)> select{};           ///< Another event was selected; -1: none.
};

/// @brief Draws an animation's time from left to right: ticks on top, a row of events (diamonds with their names) under
///        them, and the playhead across both.
///
/// Dragging the ruler moves the playhead; dragging an event moves it, and only the drop is reported, so it's one step
/// to undo.
/// @par Thread safety
/// Not thread-safe; the GUI thread.
class AnimationTimeline final : public QWidget
{
public:
    /// @brief An empty timeline.
    /// @param actions What to do with the mouse and keys.
    /// @param parent  Its parent widget.
    explicit AnimationTimeline(TimelineActions actions, QWidget* parent = nullptr);

    /// @brief Shows an animation.
    /// @param seconds Its length; 0: nothing to show.
    /// @param events  Its events by time. The selection stays on the event with the same place in the list.
    void setAnimation(float seconds, std::vector<Assets::AnimationEventMark> events);

    /// @brief Moves the playhead.
    /// @param time Seconds.
    void setTime(float time);

    /// @brief Whether the mouse may change anything; off while the game plays.
    /// @param editable The new state.
    void setEditable(bool editable);

    /// @brief Selects an event.
    /// @param event Its index, or -1.
    void select(int event);

    /// @brief The selected event.
    /// @return Its index, or -1.
    [[nodiscard]] int selected() const
    {
        return m_selected;
    }

    /// @brief The events shown.
    /// @return By time.
    [[nodiscard]] const std::vector<Assets::AnimationEventMark>& events() const
    {
        return m_events;
    }

    /// @brief Where a time is drawn.
    /// @param time Seconds.
    /// @return Pixels from the left.
    [[nodiscard]] double xOf(float time) const;

    /// @brief The height the events are drawn at, in the middle of their row.
    /// @return Pixels from the top.
    [[nodiscard]] int eventRow() const;

    /// @brief The size the layout starts from.
    [[nodiscard]] QSize sizeHint() const override;
    /// @brief The smallest it can be.
    [[nodiscard]] QSize minimumSizeHint() const override;

protected:
    void paintEvent(QPaintEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void mouseDoubleClickEvent(QMouseEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;

private:
    /// @brief What the pressed mouse button is doing.
    enum class Drag
    {
        None,
        Playhead,
        Event
    };

    /// @brief The time at a place, within the animation.
    [[nodiscard]] float timeAt(double x) const;
    /// @brief The event drawn at a place, or -1.
    [[nodiscard]] int eventAt(const QPointF& at) const;

    TimelineActions m_actions;
    std::vector<Assets::AnimationEventMark> m_events;
    float m_seconds = 0.0F;
    float m_time = 0.0F;
    int m_selected = -1;
    bool m_editable = true;
    Drag m_drag = Drag::None;
    float m_dragTime = 0.0F;  ///< Where the dragged event is now.
    bool m_dragMoved = false; ///< It left its place: a click alone moves nothing.
};
} // namespace Meow2::Editor
