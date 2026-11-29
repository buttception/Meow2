/// @file
/// @brief showChannels() (TextureChannels.h).

#include "Editing/TextureChannels.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>

namespace Meow2::Editor
{
QImage showChannels(const QImage& rgba, const std::array<bool, 4>& show)
{
    const auto shown = std::ranges::count(show, true);
    if (shown == 0 || rgba.isNull())
    {
        return {};
    }
    const QImage source =
        rgba.format() == QImage::Format_RGBA8888 ? rgba : rgba.convertToFormat(QImage::Format_RGBA8888);
    if (shown == 4)
    {
        return source;
    }
    QImage out(source.size(), QImage::Format_RGBA8888);
    const auto width = static_cast<std::size_t>(source.width());
    const auto grey = static_cast<std::size_t>(std::ranges::find(show, true) - show.begin());
    // Per channel: keep it (mask 0xFF) or black it out (0); alpha is forced opaque when it isn't shown.
    const std::array<unsigned char, 4> keep{show[0] ? std::uint8_t{0xFF} : std::uint8_t{0},
                                            show[1] ? std::uint8_t{0xFF} : std::uint8_t{0},
                                            show[2] ? std::uint8_t{0xFF} : std::uint8_t{0}, std::uint8_t{0xFF}};
    const unsigned char opaque = show[3] ? 0 : 0xFF;
    for (int y = 0; y < source.height(); ++y)
    {
        const unsigned char* in = source.constScanLine(y);
        unsigned char* to = out.scanLine(y);
        if (shown == 1)
        {
            for (std::size_t x = 0; x < width; ++x, in += 4, to += 4)
            {
                to[0] = in[grey];
                to[1] = in[grey];
                to[2] = in[grey];
                to[3] = 0xFF;
            }
        }
        else
        {
            for (std::size_t x = 0; x < width; ++x, in += 4, to += 4)
            {
                to[0] = static_cast<unsigned char>(in[0] & keep[0]);
                to[1] = static_cast<unsigned char>(in[1] & keep[1]);
                to[2] = static_cast<unsigned char>(in[2] & keep[2]);
                to[3] = static_cast<unsigned char>(in[3] | opaque);
            }
        }
    }
    return out;
}
} // namespace Meow2::Editor
