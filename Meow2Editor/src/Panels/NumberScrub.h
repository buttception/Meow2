#pragma once
/// @file
/// @brief NumberScrub: drag left or right on a number box to change its value.

#include <functional>
#include <QObject>
#include <QPoint>

class QAbstractSpinBox;
class QEvent;
class QLineEdit;

namespace Meow2::Editor
{
/// @brief Lets a number box be changed by dragging: press on it and move the mouse left or right.
///
/// - A press that moves more than c_threshold pixels sideways before the button comes up is a drag. Its value is
///   the value at the press plus the pixels moved × the step (× 10 with Shift, × 0.1 with Alt), clamped to the box's
///   range. Each move shows the new value and calls `preview`; the release calls `commit` once.
/// - A press that doesn't move that far is an ordinary click: the box gets the focus and the text cursor, to type.
/// - Escape while dragging puts the value at the press back (previewed) and commits nothing.
///
/// It's an event filter on the box's text field (it gets the mouse), installed by the constructor and parented to
/// the box, so it goes away with it.
/// @par Thread safety
/// Not thread-safe; GUI thread only.
class NumberScrub : public QObject
{
public:
    /// @brief Pixels the mouse must move sideways before a press becomes a drag (a shaky click stays a click).
    static constexpr int c_threshold = 3;

    /// @brief What a drag does.
    struct Callbacks
    {
        std::function<double()> value;     ///< The box's value now.
        std::function<void(double)> set;   ///< Shows a value in the box (without its own signals).
        std::function<void()> begin;       ///< Called when a press becomes a drag, before the first change.
        std::function<void()> preview;     ///< Called after each change during a drag.
        std::function<void()> commit;      ///< Called once when a drag that changed the value ends.
        std::function<void()> cancel = {}; ///< Called when Escape puts the start back (after its preview).
    };

    /// @brief Attaches to a box.
    /// @param box       The box: its text field gets the filter; the scrub is its child.
    /// @param step      Value per pixel (before Shift or Alt).
    /// @param callbacks What to do.
    NumberScrub(QAbstractSpinBox& box, double step, Callbacks callbacks);

    /// @brief Puts the cursor back if it goes away mid-drag (its box was deleted).
    ~NumberScrub() override;

    NumberScrub(const NumberScrub&) = delete;            ///< Not copyable: an installed filter.
    NumberScrub& operator=(const NumberScrub&) = delete; ///< Not copyable.

    /// @brief Whether a drag is under way.
    /// @return True between the threshold being crossed and the release (or Escape).
    [[nodiscard]] bool dragging() const
    {
        return m_dragging;
    }

    /// @brief The mouse and key handling (see the class).
    /// @param watched The box's text field.
    /// @param event   The event.
    /// @return True when the event was used for a drag (the text field doesn't see it).
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    /// @brief Ends a drag: the cursor back, then commit (or nothing when cancelled).
    void finish(bool keep);

    QAbstractSpinBox& m_box;
    QLineEdit* m_edit = nullptr; ///< The box's text field.
    double m_step = 1.0;
    Callbacks m_callbacks;
    bool m_pressed = false;  ///< The left button is down on the field.
    bool m_dragging = false; ///< It moved past c_threshold.
    QPoint m_pressAt;        ///< Where, in global pixels.
    double m_start = 0.0;    ///< The value at the press.
    double m_last = 0.0;     ///< The value shown last.
};
} // namespace Meow2::Editor
