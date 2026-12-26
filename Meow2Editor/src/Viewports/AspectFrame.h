#pragma once

/// @file
/// @brief AspectFrame: keeps the widget in it at a fixed aspect ratio, as large as fits, with black bars around it.

#include <QSize>
#include <QString>
#include <QWidget>

namespace Meow2::Editor
{
/// @brief A ratio's width over its height, from its name.
/// @param name `16:9` and so on, or `free`.
/// @return Width / height; 0 for `free` and anything that isn't two positive whole numbers.
[[nodiscard]] double parseAspectRatio(const QString& name);

/// @brief The largest size of a ratio that fits into another size.
/// @param room  What there is.
/// @param ratio Width / height, or 0 for all of it.
/// @return At least 1 × 1.
[[nodiscard]] QSize fitAspectRatio(const QSize& room, double ratio);

/// @brief Holds one widget at a fixed aspect ratio in its middle, or lets it fill everything.
///
/// The widget itself is resized, rather than drawing bars into its picture: so the game's camera, its UI, the mouse and
/// screenshots all work with the shape chosen and know nothing of the bars.
/// @par Thread safety
/// Not thread-safe; GUI thread only, like every QWidget.
class AspectFrame final : public QWidget
{
public:
    /// @brief An empty frame.
    /// @param parent Owning widget.
    explicit AspectFrame(QWidget* parent = nullptr);

    /// @brief The widget to hold. Call once.
    /// @param content It; becomes a child of the frame.
    void setContent(QWidget* content);

    /// @brief Changes the ratio; does nothing if it's the same.
    /// @param ratio Width / height, or 0 to fill the frame.
    void setRatio(double ratio);

    /// @brief The ratio kept.
    /// @return Width / height, or 0.
    [[nodiscard]] double ratio() const
    {
        return m_ratio;
    }

protected:
    /// @brief Fits the content again.
    /// @param event The new size.
    void resizeEvent(QResizeEvent* event) override;

private:
    /// @brief Puts the content in the middle at its size.
    void place();

    QWidget* m_content = nullptr; ///< Owned by Qt (parent–child).
    double m_ratio = 0.0;         ///< Width / height, or 0.
};
} // namespace Meow2::Editor
