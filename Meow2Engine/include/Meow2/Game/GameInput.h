#pragma once

/// @file
/// @brief The game UI's input from the InputSystem: the pointer, and keyboard and gamepad navigation, the same in the
///        editor's game viewport and Meow2Player.

#include <Meow2/GameUi/UiWidgets.h>
#include <Meow2/Platform/Input/InputSystem.h>

#include <cstdint>
#include <string_view>
#include <vector>

namespace Meow2::Game
{
/// @brief The pointer over a game view this frame, in the view's pixels.
/// @param input      The input (mouse position in logical units, as the window reports it).
/// @param pixelRatio The view's pixels per logical unit (the display's scaling).
/// @param width      The view's width in pixels.
/// @param height     Its height in pixels.
/// @param[out] edges Receives the frame's left-button presses and releases in pixels; the result points into it, so
///                   it must live until the UI has used the result.
/// @return The pointer: position, held and clicked flags, wheel, edges.
[[nodiscard]] GameUi::UiPointerInput uiPointerInput(const Input::InputSystem& input, float pixelRatio,
                                                    std::uint32_t width, std::uint32_t height,
                                                    std::vector<GameUi::UiPointerEdge>& edges);

/// @brief Whether Ctrl+V was pressed this frame: the app reads its clipboard for uiNavigationInput() only then.
/// @param input The input.
/// @return True on a paste.
[[nodiscard]] bool uiPasteRequested(const Input::InputSystem& input);

/// @brief Keyboard and gamepad navigation and text editing this frame: arrows or the D-pad move the focus, Enter or
///        the South button submit, Escape or East cancel; Ctrl+A, C, X and V; typed text.
/// @param input     The input.
/// @param clipboard The clipboard's text when uiPasteRequested(), else empty; must outlive the result's use.
/// @return The navigation.
[[nodiscard]] GameUi::UiNavigationInput uiNavigationInput(const Input::InputSystem& input, std::string_view clipboard);
} // namespace Meow2::Game
