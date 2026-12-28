#pragma once

/// @file
/// @brief ViewportCamera: where one viewport is seen from in a frame.

#include <Meow2/Math/Camera.h>
#include <Meow2/Math/Transform.h>

namespace Meow2::Game
{
/// @brief Where one viewport is seen from this frame. Plain data.
struct ViewportCamera
{
    Math::Transform transform{}; ///< The camera's place and direction (+Z forward, +Y up).
    Math::CameraLens lens{};     ///< Its projection.
};
} // namespace Meow2::Game
