#pragma once

/// @file
/// @brief The game UI's widgets at run time: their values, the parts placed from them (fills, handles,
///        checkmarks), and UiInteraction, which turns the pointer, keys and gamepad into clicks, drags, focus and
///        value changes.

#include <Meow2/GameUi/UiLayout.h>
#include <Meow2/Math/Color.h>
#include <Meow2/Scene/Scene.h>

#include <optional>
#include <span>
#include <vector>

namespace Meow2::GameUi
{
struct UiColorTint;

/// @brief Which widgets the pointer and focus are on, for drawing their tints. Plain data.
struct UiStates
{
    entt::entity hovered = entt::null; ///< Under the pointer.
    entt::entity pressed = entt::null; ///< Held down by the pointer.
    entt::entity focused = entt::null; ///< Has the focus (keyboard and gamepad act on it).
    entt::entity flashed = entt::null; ///< Just clicked: drawn pressed for a moment, so even a quick click shows.
    float flashSeconds = 0.0F;         ///< How much longer `flashed` is drawn pressed, in seconds.
};

/// @brief The primary button going down or up, and where, in screen pixels. Plain data.
struct UiPointerEdge
{
    float x = 0.0F;    ///< Pixels from the left.
    float y = 0.0F;    ///< Pixels from the top.
    bool down = false; ///< Pressed (`true`) or released.
};

/// @brief The pointer this frame, in screen pixels (the same space as UiElement::box). Plain data.
///
/// Clicks come either from `edges` (every press and release of the frame, in order: nothing is lost however many
/// clicks a slow frame holds) or, when it's empty, from the `pressed` and `released` flags (a press before a
/// release when both are set).
struct UiPointerInput
{
    bool inside = false;   ///< Over the screen at all; outside, nothing is hovered.
    float x = 0.0F;        ///< Pixels from the left.
    float y = 0.0F;        ///< Pixels from the top.
    bool down = false;     ///< The primary button is held.
    bool pressed = false;  ///< It went down this frame.
    bool released = false; ///< It went up this frame.
    std::span<const UiPointerEdge>
        edges{}; ///< The frame's presses and releases in order; when set, the flags are ignored.
};

/// @brief Keyboard and gamepad navigation this frame (edges, not held keys). Plain data.
struct UiNavigationInput
{
    int moveX = 0;       ///< −1 left, +1 right.
    int moveY = 0;       ///< −1 down, +1 up.
    bool submit = false; ///< Enter or the gamepad's South button: clicks the focused widget.
};

/// @brief What a UiEvent says happened.
enum class UiEventKind : std::uint8_t
{
    Click,        ///< A button was clicked: scripts' `onClick()`.
    ValueChanged, ///< A toggle flipped or a slider moved: scripts' `onValueChanged(value)`.
};

/// @brief Something a widget did. Plain data.
struct UiEvent
{
    UiEventKind kind = UiEventKind::Click; ///< What.
    entt::entity entity = entt::null;      ///< The widget.
    double value = 0.0;                    ///< ValueChanged: the new value (a toggle's is 1 or 0).
};

/// @brief Whether an entity is a widget the pointer and focus can act on: a UiButton, UiToggle or UiSlider that's
///        interactable.
/// @param scene  The scene.
/// @param entity The entity.
/// @return True for an interactable widget.
[[nodiscard]] bool isInteractable(const Scene::Scene& scene, entt::entity entity);

/// @brief A widget's value: a slider's value, a toggle's 1 or 0, a progress bar's 0..1.
/// @param scene  The scene.
/// @param entity The entity.
/// @return The value, or nothing for an entity without one of those components.
[[nodiscard]] std::optional<double> widgetValue(const Scene::Scene& scene, entt::entity entity);

/// @brief Sets a widget's value without calling its scripts back: a slider's (clamped to its range, rounded when
///        whole), a toggle's (non-zero is on), a progress bar's (clamped to 0..1).
/// @param scene  The scene.
/// @param entity The entity.
/// @param value  The value.
/// @return False for an entity that isn't one of those widgets.
bool setWidgetValue(Scene::Scene& scene, entt::entity entity, double value);

/// @brief Places the parts the widgets drive: each toggle's checkmark is shown while it's on, each slider's and
///        progress bar's fill gets anchors from the minimum end to the value along its direction (across it, its
///        anchors stay as they are), each slider's handle gets both anchors at the value. Changes only what differs.
/// @param scene The scene. Call before layoutUi(), so the frame is laid out with the values it has.
void applyUiWidgets(Scene::Scene& scene);

/// @brief The colour a widget's tint gives its state.
/// @param tint   The tint.
/// @param scene  The scene.
/// @param widget The entity the tint is on.
/// @param states Where the pointer and focus are.
/// @return Disabled when not interactable, else pressed, highlighted, selected or normal, in that order.
[[nodiscard]] Math::Color tintColor(const UiColorTint& tint, const Scene::Scene& scene, entt::entity widget,
                                    const UiStates& states);

/// @brief Turns input into what the game UI's widgets do (Unity's EventSystem, Selectables and their navigation).
///
/// - **Pointer:** the widget under it (the topmost element, or the nearest widget above it: a button's label
///   counts as the button) is hovered. A press on a widget gives it the focus; on nothing, the focus goes. A button
///   clicks and a toggle flips when released over the widget it was pressed on. A slider follows the pointer from
///   the press until the release, even off it.
/// - **Navigation:** a move gives the focus to the nearest interactable widget that way (by the centres of their
///   rectangles; with none focused, the first one); on a focused slider a move along its direction steps it (a
///   tenth of its range, or 1 for whole numbers) instead. Submit clicks a button or flips a toggle.
/// - Widgets that were destroyed, hidden or made non-interactable lose the hover, press and focus.
/// @par Thread safety
/// Not thread-safe; with the scene on the main thread.
class UiInteraction
{
public:
    /// @brief One frame of input.
    /// @param scene       The scene the elements are from; values change in it.
    /// @param elements    The UI as laid out on the screen this frame (layoutUi()).
    /// @param pointer     The pointer.
    /// @param navigation  Keys and gamepad.
    /// @param[out] events What the widgets did, in order; appended to.
    /// @param deltaSeconds The frame's length, in seconds: it runs down a click's pressed flash
    /// (UiColorTint::fadeDuration).
    void update(Scene::Scene& scene, std::span<const UiElement> elements, const UiPointerInput& pointer,
                const UiNavigationInput& navigation, std::vector<UiEvent>& events, float deltaSeconds = 0.0F);

    /// @brief Activates a widget as a submit would: a button clicks, a toggle flips; it takes the focus.
    /// @param scene       The scene.
    /// @param widget      The widget.
    /// @param[out] events What it did; appended to.
    /// @return False when it isn't an interactable button or toggle.
    bool press(Scene::Scene& scene, entt::entity widget, std::vector<UiEvent>& events);

    /// @brief Where the pointer and focus are, for drawing.
    /// @return The states.
    [[nodiscard]] const UiStates& states() const
    {
        return m_states;
    }

    /// @brief Forgets the hover, press and focus (Play stopped, a scene opened).
    void reset()
    {
        m_states = {};
    }

private:
    /// @brief Clicks a button or flips a toggle, and starts its pressed flash.
    void activate(Scene::Scene& scene, entt::entity widget, std::vector<UiEvent>& events);
    /// @brief Sets a slider from the pointer along its rectangle.
    void dragSlider(Scene::Scene& scene, std::span<const UiElement> elements, entt::entity slider, float x, float y,
                    std::vector<UiEvent>& events);
    /// @brief Moves the focus, or steps a focused slider.
    void navigate(Scene::Scene& scene, std::span<const UiElement> elements, int moveX, int moveY,
                  std::vector<UiEvent>& events);

    UiStates m_states; ///< Hover, press, focus.
};
} // namespace Meow2::GameUi
