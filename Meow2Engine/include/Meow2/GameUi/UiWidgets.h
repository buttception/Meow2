#pragma once

/// @file
/// @brief The game UI's widgets at run time: their values, the parts placed from them (fills, handles,
///        checkmarks), and UiInteraction, which turns the pointer, keys and gamepad into clicks, drags, focus and
///        value changes.

#include <Meow2/GameUi/UiDraw.h>
#include <Meow2/GameUi/UiLayout.h>
#include <Meow2/Math/Color.h>
#include <Meow2/Scene/Scene.h>

#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace Meow2::GameUi
{
struct UiColorTint;

/// @brief Which widgets the pointer and focus are on, for drawing their tints. Plain data.
struct UiStates
{
    entt::entity hovered = entt::null;      ///< Under the pointer.
    entt::entity pressed = entt::null;      ///< Held down by the pointer.
    entt::entity focused = entt::null;      ///< Has the focus (keyboard and gamepad act on it).
    entt::entity flashed = entt::null;      ///< Just clicked: drawn pressed for a moment, so even a quick click shows.
    float flashSeconds = 0.0F;              ///< How much longer `flashed` is drawn pressed, in seconds.
    entt::entity editing = entt::null;      ///< The input field being typed into (the focused one).
    std::size_t caret = 0;                  ///< Editing: the caret, a byte offset into the field's text.
    std::size_t selectionAnchor = 0;        ///< Editing: the selection's other end; equal to `caret`: nothing selected.
    bool caretVisible = true;               ///< Editing: the caret is drawn (it blinks).
    entt::entity openDropdown = entt::null; ///< The drop-down whose list is open.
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
        edges{};         ///< The frame's presses and releases in order; when set, the flags are ignored.
    float wheelX = 0.0F; ///< Wheel notches to the right this frame.
    float wheelY = 0.0F; ///< Wheel notches away from the user (up) this frame.
};

/// @brief Keyboard and gamepad navigation, and text editing, this frame (edges, not held keys). Plain data.
struct UiNavigationInput
{
    int moveX = 0;                ///< −1 left, +1 right.
    int moveY = 0;                ///< −1 down, +1 up.
    bool submit = false;          ///< Enter or the gamepad's South button: clicks the focused widget.
    bool cancel = false;          ///< Escape or the gamepad's East button: closes a drop-down, undoes an edit.
    std::string_view text{};      ///< Typed text, UTF-8 (InputSystem::typedText()).
    bool backspace = false;       ///< Deletes before the caret (or the selection).
    bool deleteKey = false;       ///< Deletes after the caret (or the selection).
    bool home = false;            ///< The caret to the line's start.
    bool end = false;             ///< The caret to the line's end.
    bool shift = false;           ///< Held: caret moves extend the selection.
    bool word = false;            ///< Held (Ctrl): left, right, Backspace and Delete go by words.
    bool selectAll = false;       ///< Ctrl+A.
    bool copy = false;            ///< Ctrl+C: a Copy event carries the selection.
    bool cut = false;             ///< Ctrl+X: copies, then deletes the selection.
    bool paste = false;           ///< Ctrl+V: inserts `clipboard`.
    std::string_view clipboard{}; ///< Paste: the clipboard's text.
};

/// @brief What a UiEvent says happened.
enum class UiEventKind : std::uint8_t
{
    Click,        ///< A button was clicked: scripts' `onClick()`.
    ValueChanged, ///< A toggle flipped, a slider moved, a drop-down chose: scripts' `onValueChanged(value)`.
    TextChanged,  ///< An input field's text changed: scripts' `onTextChanged(text)`.
    Submit,       ///< Enter in a single-line field, or a multi-line one losing the focus: `onSubmit(text)`.
    Copy,         ///< Ctrl+C or Ctrl+X: `text` should go on the clipboard (the app does that).
};

/// @brief Something a widget did. Plain data.
struct UiEvent
{
    UiEventKind kind = UiEventKind::Click; ///< What.
    entt::entity entity = entt::null;      ///< The widget.
    double value = 0.0;                    ///< ValueChanged: the new value (a toggle's is 1 or 0).
    std::string text{};                    ///< TextChanged, Submit: the field's text; Copy: what was copied.
};

/// @brief Whether an entity is a widget the pointer and focus can act on: a UiButton, UiToggle, UiSlider,
///        UiInputField or UiDropdown that's interactable.
/// @param scene  The scene.
/// @param entity The entity.
/// @return True for an interactable widget.
[[nodiscard]] bool isInteractable(const Scene::Scene& scene, entt::entity entity);

/// @brief Whether the pointer does something on an element: it's on a widget, or in a scroll rect.
/// @param scene  The scene.
/// @param entity The element under the pointer (elementAt()); null: no.
/// @return True if so. A plain image, a crosshair or brackets let the pointer through to panels in the world.
[[nodiscard]] bool takesPointer(const Scene::Scene& scene, entt::entity entity);

/// @brief A widget's value: a slider's value, a toggle's 1 or 0, a progress bar's 0..1, a drop-down's index.
/// @param scene  The scene.
/// @param entity The entity.
/// @return The value, or nothing for an entity without one of those components.
[[nodiscard]] std::optional<double> widgetValue(const Scene::Scene& scene, entt::entity entity);

/// @brief Sets a widget's value without calling its scripts back: a slider's (clamped to its range, rounded when
///        whole), a toggle's (non-zero is on), a progress bar's (clamped to 0..1), a drop-down's (clamped to its
///        options).
/// @param scene  The scene.
/// @param entity The entity.
/// @param value  The value.
/// @return False for an entity that isn't one of those widgets.
bool setWidgetValue(Scene::Scene& scene, entt::entity entity, double value);

/// @brief What an input field's text element shows: its text, or one '*' per character for a password or PIN.
/// @param field The field.
/// @return The text to show.
[[nodiscard]] std::string inputFieldDisplay(const UiInputField& field);

/// @brief Where a byte offset into an input field's text falls in what it shows (inputFieldDisplay()).
/// @param field      The field.
/// @param textOffset A byte offset into `field.text`.
/// @return The byte offset into the shown text.
[[nodiscard]] std::size_t inputFieldDisplayOffset(const UiInputField& field, std::size_t textOffset);

/// @brief The byte offset into an input field's text of an offset into what it shows (the inverse of
///        inputFieldDisplayOffset()).
/// @param field         The field.
/// @param displayOffset A byte offset into the shown text.
/// @return The byte offset into `field.text`.
[[nodiscard]] std::size_t inputFieldTextOffset(const UiInputField& field, std::size_t displayOffset);

/// @brief Places the parts the widgets drive: each toggle's checkmark is shown while it's on, each slider's and
///        progress bar's fill gets anchors from the minimum end to the value along its direction (across it, its
///        anchors stay as they are), each slider's handle gets both anchors at the value; each input field's text
///        element shows its text (masked for passwords, rich text off) and its placeholder only while empty; each
///        drop-down's caption shows its option; each scroll rect's content is moved to its scroll position. Changes
///        only what differs.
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
///   tenth of its range, or 1 for whole numbers) instead. Submit clicks a button or flips a toggle. A UiNavigation
///   on the focused widget names where each move goes instead.
/// - **Wheel:** over a scroll rect it scrolls (Shift-less: vertical first); over a slider, or on a focused one, it
///   steps the slider.
/// - **Input fields:** the focused one is edited (UiInputField); typing goes nowhere else.
/// - **Scroll rects:** dragging empty space in one scrolls it; focus moving onto a widget inside scrolls it into
///   view; their bars follow, and dragging a bar scrolls.
/// - **Drop-downs:** a click or submit opens the list and focuses the chosen item; a click on an item, or submit,
///   chooses it; cancel, or a click elsewhere, closes it.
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
    /// (UiColorTint::fadeDuration) and blinks the caret.
    /// @param fonts       Fonts, for placing the caret where an input field is clicked; none: at the text's end.
    void update(Scene::Scene& scene, std::span<const UiElement> elements, const UiPointerInput& pointer,
                const UiNavigationInput& navigation, std::vector<UiEvent>& events, float deltaSeconds = 0.0F,
                const UiFontLookup* fonts = nullptr);

    /// @brief Activates a widget as a submit would: a button clicks, a toggle flips; it takes the focus.
    /// @param scene       The scene.
    /// @param widget      The widget.
    /// @param[out] events What it did; appended to.
    /// @return False when it isn't an interactable button or toggle.
    bool press(Scene::Scene& scene, entt::entity widget, std::vector<UiEvent>& events);

    /// @brief Gives a widget the focus (an input field starts editing with the caret at its end); none takes it away.
    /// @param scene  The scene.
    /// @param widget The widget, or entt::null.
    /// @return False when it isn't an interactable widget (the focus doesn't move).
    bool focus(Scene::Scene& scene, entt::entity widget);

    /// @brief Where the pointer and focus are, for drawing.
    /// @return The states.
    [[nodiscard]] const UiStates& states() const
    {
        return m_states;
    }

    /// @brief Forgets the hover, press, focus and editing (Play stopped, a scene opened). An open drop-down's items
    ///        are removed by the next update().
    void reset()
    {
        m_states = {};
        m_dragScroll = entt::null;
        m_dragging = false;
        m_selecting = false;
        m_editStartText.clear();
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

    /// @brief Moves the focus to a widget, ending and starting edits and closing drop-downs as needed.
    void setFocus(Scene::Scene& scene, entt::entity widget, std::vector<UiEvent>& events);
    /// @brief Applies this frame's typing and edit keys to the field being edited.
    void editText(Scene::Scene& scene, std::span<const UiElement> elements, const UiNavigationInput& navigation,
                  std::vector<UiEvent>& events);
    /// @brief Places the caret where the pointer is over the field's text.
    void placeCaret(Scene::Scene& scene, std::span<const UiElement> elements, float x, float y, bool extend,
                    const UiFontLookup* fonts);
    /// @brief Opens a drop-down's list: makes its items and focuses the chosen one.
    void openDropdown(Scene::Scene& scene, entt::entity dropdown);
    /// @brief Closes the open drop-down's list, removing its items; with `refocus`, the drop-down takes the focus.
    void closeDropdown(Scene::Scene& scene, bool refocus);
    /// @brief Chooses an open drop-down's item and closes the list.
    void chooseItem(Scene::Scene& scene, entt::entity item, std::vector<UiEvent>& events);
    /// @brief Scrolls a scroll rect by a distance in canvas units, clamped to its content.
    void scrollBy(Scene::Scene& scene, std::span<const UiElement> elements, entt::entity scrollRect, float dx,
                  float dy);
    /// @brief Scrolls the scroll rects around a widget so it's inside their viewports.
    void scrollIntoView(Scene::Scene& scene, std::span<const UiElement> elements, entt::entity widget);
    /// @brief Keeps each scroll rect and its bars in step and clamped to its content.
    /// @param scene    The scene.
    /// @param elements From layoutUi().
    /// @param moved    This frame's events so far: a bar with a ValueChanged among them was moved by the player
    ///                 and drives its scroll rect; every other bar follows its scroll rect.
    void syncScrollRects(Scene::Scene& scene, std::span<const UiElement> elements, std::span<const UiEvent> moved);

    UiStates m_states;                      ///< Hover, press, focus, editing.
    entt::entity m_dragScroll = entt::null; ///< The scroll rect under the press, which a drag would scroll.
    bool m_dragging = false;                ///< The pointer moved far enough from the press to drag `m_dragScroll`.
    float m_pressX = 0.0F;                  ///< Where the press was, pixels.
    float m_pressY = 0.0F;                  ///< Pixels.
    float m_dragX = 0.0F;                   ///< The pointer's last position while dragging, pixels.
    float m_dragY = 0.0F;                   ///< Pixels.
    bool m_selecting = false;               ///< The pointer is dragging a selection in the field being edited.
    float m_blinkSeconds = 0.0F;            ///< Time since the caret last moved or blinked.
    std::string m_editStartText;            ///< The field's text when editing started (cancel restores it).
};
} // namespace Meow2::GameUi
