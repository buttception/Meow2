#pragma once

/// @file
/// @brief showChannels(): a texture picture with only some of its channels, as the texture viewer and `texture.image`
///        show it.

#include <array>
#include <QImage>

namespace Meow2::Editor
{
/// @brief A picture with only the chosen channels.
///
/// - All four: the picture itself (shared, no copy).
/// - None: a null image.
/// - One: that channel as grey, opaque, so alpha or roughness can be read at a glance.
/// - Some: the chosen colour channels, the others black; alpha as stored if chosen, opaque otherwise.
///
/// One pass over the pixels with plain pointers, so it stays quick in Debug builds (a 2048² picture in tens of
/// milliseconds).
/// @param rgba The picture, `QImage::Format_RGBA8888` (others are converted first).
/// @param show R, G, B and A: whether each is shown.
/// @return The picture to show, `Format_RGBA8888`.
[[nodiscard]] QImage showChannels(const QImage& rgba, const std::array<bool, 4>& show);
} // namespace Meow2::Editor
