#pragma once
/// @file
/// @brief NumberScrub: drag left or right on a number box, or on its name, to change its value.

#include <functional>
#include <QJsonValue>
#include <QObject>
#include <QPoint>
#include <QPointer>
#include <vector>

class QAbstractSpinBox;
class QDoubleSpinBox;
class QEvent;
class QLineEdit;
class QWidget;

namespace Meow2::Editor
{
/// @name How much a pixel of dragging changes a number (Shift × 10, Alt × 0.1)
/// A 100-pixel drag moves a position 2 m, turns 50°, changes an int by 10 and a colour channel by 0.5.
/// @{
inline constexpr double c_numberScrubStep = 0.02; ///< Floats and vectors (metres, mostly).
inline constexpr double c_angleScrubStep = 0.5;   ///< Rotations, in degrees.
inline constexpr double c_intScrubStep = 0.1;     ///< Whole numbers: one every 10 pixels.
inline constexpr double c_colorScrubStep = 0.005; ///< Colour channels (0..1, HDR above).
/// @}

/// @brief Lets a number box be changed by dragging: press on it and move the mouse left or right.
///
/// - A press that moves more than c_threshold pixels sideways before the button comes up is a drag. Its value is
///   the value at the press plus the pixels moved × the step (× 10 with Shift, × 0.1 with Alt), clamped to the box's
///   range. Each move shows the new value and calls `preview`; the release calls `commit` once.
/// - A press that doesn't move that far is an ordinary click: the box gets the focus and the text cursor, to type.
/// - Escape while dragging puts the value at the press back (previewed) and commits nothing.
/// - A handle (the field's name, a vector's axis letter) drags the same way and shows the left-right cursor while the
///   mouse is over it, so people can see it can be dragged. A click on it goes to the number, to type.
///
/// It's an event filter on the box's text field (it gets the mouse) and on the handles, parented to the box, so it
/// goes away with it. While a drag is under way it also filters the application's events: Escape goes to whatever
/// has the focus, which needn't be the widget being dragged.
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
        std::function<void()> press = {};  ///< Called at the press, before the focus moves (which may commit an edit).
    };

    /// @brief Attaches to a box.
    /// @param box       The box: its text field gets the filter; the scrub is its child.
    /// @param step      Value per pixel (before Shift or Alt).
    /// @param callbacks What to do.
    NumberScrub(QAbstractSpinBox& box, double step, Callbacks callbacks);

    /// @brief Attaches to something that isn't one number box (a row of them, a text field): only its handles drag.
    /// @param field     The widget changed: the scrub is its child, and a click on a handle gives it the focus.
    /// @param step      Value per pixel (before Shift or Alt).
    /// @param decimals  Decimals the value is rounded to; 0 for whole numbers.
    /// @param callbacks What to do.
    NumberScrub(QWidget& field, double step, int decimals, Callbacks callbacks);

    /// @brief Puts the cursor back if it goes away mid-drag (its box was deleted).
    ~NumberScrub() override;

    NumberScrub(const NumberScrub&) = delete;            ///< Not copyable: an installed filter.
    NumberScrub& operator=(const NumberScrub&) = delete; ///< Not copyable.

    /// @brief Makes a widget drag the value too: the field's name, or a vector's axis letter.
    /// @param handle The widget; it gets the left-right cursor. It may go away before or after the scrub.
    void addHandle(QWidget& handle);

    /// @brief Whether a drag is under way.
    /// @return True between the threshold being crossed and the release (or Escape).
    [[nodiscard]] bool dragging() const
    {
        return m_dragging;
    }

    /// @brief The mouse and key handling (see the class).
    /// @param watched The box's text field, a handle, or anything during a drag.
    /// @param event   The event.
    /// @return True when the event was used for a drag (the text field doesn't see it).
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    /// @brief Ends a drag: the cursor back, then commit (or nothing when cancelled).
    void finish(bool keep);
    /// @brief Limits a value to what the field can show: a box's range and decimals, or m_decimals.
    [[nodiscard]] double shown(double value) const;
    /// @brief Whether a widget is one of the handles.
    [[nodiscard]] bool isHandle(const QObject* widget) const;
    /// @brief Gives the field the focus with its number selected, as Tab does.
    void focusField();

    QWidget& m_field;                         ///< What's changed: the number box, or the row or text field.
    int m_decimals = 3;                       ///< Rounding when m_field isn't a number box.
    QLineEdit* m_edit = nullptr;              ///< The box's text field; null when only handles drag.
    std::vector<QPointer<QWidget>> m_handles; ///< Names and axis letters.
    double m_step = 1.0;
    Callbacks m_callbacks;
    bool m_pressed = false;  ///< The left button is down on the field.
    bool m_dragging = false; ///< It moved past c_threshold.
    QPoint m_pressAt;        ///< Where, in global pixels.
    double m_start = 0.0;    ///< The value at the press.
    double m_last = 0.0;     ///< The value shown last.
};

/// @brief How a field's drags reach the scene: shared by the docks that make fields from descriptions.
struct ScrubField
{
    std::function<QJsonValue()> value; ///< The field's value as its boxes show it now.
    /// Sends a field value: (value, from, preview). `from` is the value when the drag began, for the undo step;
    /// undefined for previews.
    std::function<void(const QJsonValue&, const QJsonValue&, bool)> send;
    bool* busy = nullptr; ///< Set from the press on, so the dock doesn't rebuild under the mouse; cleared at the end.
};

/// @brief Lets a number box be dragged: each move previews the field's value, the release commits it with the value
///        at the start as `from`, so one drag is one undo step.
/// @param box   The box (a QDoubleSpinBox or QSpinBox), which owns the scrub.
/// @param step  Value per pixel.
/// @param field The field it belongs to.
/// @return The scrub, to add handles to.
NumberScrub& scrubBox(QAbstractSpinBox& box, double step, ScrubField field);

/// @brief Lets a row of number boxes be dragged by its name: every number changes by the same amount.
/// @param row   The boxes' parent, which owns the scrub.
/// @param boxes The boxes, each kept in its own range.
/// @param name  The field's name.
/// @param step  Value per pixel.
/// @param field The field.
void scrubRow(QWidget& row, std::vector<QDoubleSpinBox*> boxes, QWidget& name, double step, ScrubField field);
} // namespace Meow2::Editor
