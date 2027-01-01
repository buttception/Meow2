#pragma once

/// @file
/// @brief The editor's colour picker: a swatch to click, and a dialog that shows the colour live while it's chosen.

#include <functional>
#include <QColor>
#include <QJsonArray>
#include <QPushButton>

class QPaintEvent;
class QWidget;

namespace Meow2::Editor
{
/// @brief A linear colour as a screen shows it. One brighter than white is scaled down, so it keeps its hue.
/// @param linear Red, green, blue and alpha (1 if it's missing), linear light.
/// @return The colour, sRGB-encoded, with its alpha.
[[nodiscard]] QColor shownColor(const QJsonArray& linear);

/// @brief What pickColor() offers besides the colour itself. Plain data.
struct ColorPickOptions
{
    bool alpha = true;      ///< The alpha channel can be changed.
    bool brightness = true; ///< A brightness above white can be set, for colours that glow.
};

/// @brief Lets the user pick a colour in a modal dialog.
///
/// The dialog works in the screen's encoding (sRGB) and the values are linear light, so this converts. What isn't
/// touched stays exactly as it was: changing only the alpha doesn't round red, green and blue to the dialog's 8 bits.
/// @param parent  The dialog's parent. If it's deleted while the dialog is open, nothing more is called.
/// @param before  The colour now: linear red, green, blue and alpha.
/// @param options What can be changed.
/// @param open    True while the dialog is open. The game keeps running behind it, so a dock that makes its fields
///                again each time the scene changes waits for this. Must live as long as `parent`.
/// @param preview Called with each colour tried, and with `before` when the dialog is cancelled after that.
/// @param commit  Called once with the colour chosen, if it differs from `before`.
void pickColor(QWidget& parent, const QJsonArray& before, ColorPickOptions options, bool& open,
               const std::function<void(const QJsonArray&)>& preview,
               const std::function<void(const QJsonArray&)>& commit);

/// @brief A button that shows a colour, over a chequerboard where it's see-through.
/// @par Thread safety
/// Not thread-safe; GUI thread only.
class ColorSwatch : public QPushButton
{
public:
    /// @brief Creates it.
    /// @param linear The colour shown: linear red, green, blue and alpha.
    /// @param parent Its parent (which owns it).
    ColorSwatch(const QJsonArray& linear, QWidget* parent);

    /// @brief Shows another colour.
    /// @param linear Linear red, green, blue and alpha.
    void setColor(const QJsonArray& linear);

    /// @brief The colour shown.
    /// @return It, sRGB-encoded, with its alpha.
    [[nodiscard]] QColor color() const
    {
        return m_color;
    }

protected:
    /// @brief Draws the colour and a frame, red while it has the focus or the mouse.
    /// @param event The paint event.
    void paintEvent(QPaintEvent* event) override;

private:
    QColor m_color; ///< As the screen shows it.
};
} // namespace Meow2::Editor
