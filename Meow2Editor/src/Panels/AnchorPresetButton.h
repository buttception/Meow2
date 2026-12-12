#pragma once

/// @file
/// @brief The Inspector's anchor-preset button for a UiRect (Unity's anchor presets): an icon of the element's anchors
///        that opens a 4 × 4 grid of presets.

#include <functional>
#include <QIcon>
#include <QString>
#include <QToolButton>

class QFrame;

namespace Meow2::Editor
{
/// @brief A button showing a UiRect's anchors as a small picture; a click opens a popup of the sixteen presets (left,
///        center, right, stretch across; top, middle, bottom, stretch up). Choosing one with Shift held also moves
///        the pivot, with Alt also the position, as in Unity; the button only reports the choice (the Inspector runs
///        `ui.anchorPreset`).
/// @par Thread safety
/// Not thread-safe: a Qt widget, GUI thread only.
class AnchorPresetButton final : public QToolButton
{
public:
    /// @brief What a chosen preset is handed to: column, row, pivot (Shift), position (Alt).
    using Chosen = std::function<void(const QString& column, const QString& row, bool pivot, bool position)>;

    /// @brief Makes the button for anchors as they are.
    /// @param anchorMinX The UiRect's anchors, 0..1.
    /// @param anchorMinY Bottom.
    /// @param anchorMaxX Right.
    /// @param anchorMaxY Top.
    /// @param chosen     Called with each preset chosen (the Inspector runs `ui.anchorPreset`).
    /// @param parent     Owner.
    AnchorPresetButton(float anchorMinX, float anchorMinY, float anchorMaxX, float anchorMaxY, Chosen chosen,
                       QWidget* parent);

    /// @brief The preset column of anchors across.
    /// @param min The min anchor, 0..1.
    /// @param max The max anchor.
    /// @return "left", "center", "right" or "stretch"; empty for anchors that are none of them.
    [[nodiscard]] static QString columnOf(float min, float max);

    /// @brief The preset row of anchors up.
    /// @param min The min anchor, 0..1.
    /// @param max The max anchor.
    /// @return "top", "middle", "bottom" or "stretch"; empty for anchors that are none of them.
    [[nodiscard]] static QString rowOf(float min, float max);

    /// @brief The picture of a preset: the parent's outline, the anchors in red, the element in grey.
    /// @param column "left", "center", "right" or "stretch"; anything else draws no anchors across.
    /// @param row    "top", "middle", "bottom" or "stretch".
    /// @param size   Pixels square.
    /// @return The icon.
    [[nodiscard]] static QIcon presetIcon(const QString& column, const QString& row, int size);

    /// @brief Chooses a preset as a click in the popup would (what the popup's buttons call; tests too).
    /// @param column   The column.
    /// @param row      The row.
    /// @param pivot    Also move the pivot (Shift).
    /// @param position Also move the element (Alt).
    void choose(const QString& column, const QString& row, bool pivot, bool position);

    /// @brief The popup, while it's open (for tests).
    /// @return It, or null.
    [[nodiscard]] QFrame* popup() const
    {
        return m_popup;
    }

private:
    /// @brief Opens the grid under the button.
    void openPopup();

    Chosen m_chosen;           ///< Told of each choice.
    QFrame* m_popup = nullptr; ///< The grid while it's open; it deletes itself when closed.
};
} // namespace Meow2::Editor
