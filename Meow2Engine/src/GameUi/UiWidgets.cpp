/// @file
/// @brief The game UI's widgets at run time (UiWidgets.h).

#include <Meow2/Core/Text/Regex.h>
#include <Meow2/Core/Text/Utf8.h>
#include <Meow2/GameUi/UiComponents.h>
#include <Meow2/GameUi/UiDraw.h>
#include <Meow2/GameUi/UiEffects.h>
#include <Meow2/GameUi/UiWidgets.h>
#include <Meow2/Scene/TransformHierarchy.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>

namespace Meow2::GameUi
{
namespace
{
/// @brief How far the pointer must move from a press before it drags a scroll rect instead of clicking, pixels.
constexpr float c_dragThreshold = 8.0F;

/// @brief The caret is shown, then hidden, for this long each, in seconds.
constexpr float c_blinkSeconds = 0.53F;

/// @brief How far along its range a value is, 0..1 (0 for an empty range).
float fraction(float value, float minValue, float maxValue) noexcept
{
    const float range = maxValue - minValue;
    return range > 0.0F ? std::clamp((value - minValue) / range, 0.0F, 1.0F) : 0.0F;
}

/// @brief Whether a direction runs along y.
bool vertical(UiDirection direction) noexcept
{
    return direction == UiDirection::BottomToTop || direction == UiDirection::TopToBottom;
}

/// @brief Whether a direction starts at the far end (right or top).
bool reversed(UiDirection direction) noexcept
{
    return direction == UiDirection::RightToLeft || direction == UiDirection::TopToBottom;
}

/// @brief Sets a value only when it differs, so EnTT's patch signals and the world's revision stay quiet.
template <typename T>
bool assign(T& target, const T& value)
{
    if (target == value)
    {
        return false;
    }
    target = value;
    return true;
}

/// @brief Stretches a fill's anchors over the part 0..t along a direction; across, its anchors stay.
void placeFill(Scene::Scene::Registry& registry, entt::entity fill, float t, UiDirection direction)
{
    // An arc is filled along its sweep instead of being stretched.
    if (UiArc* arc = registry.valid(fill) ? registry.try_get<UiArc>(fill) : nullptr)
    {
        if (assign(arc->fill, t))
        {
            registry.patch<UiArc>(fill);
        }
        return;
    }
    UiRect* rect = registry.valid(fill) ? registry.try_get<UiRect>(fill) : nullptr;
    if (rect == nullptr)
    {
        return;
    }
    const float low = reversed(direction) ? 1.0F - t : 0.0F;
    const float high = reversed(direction) ? 1.0F : t;
    bool changed = false;
    if (vertical(direction))
    {
        changed |= assign(rect->anchorMinY, low);
        changed |= assign(rect->anchorMaxY, high);
    }
    else
    {
        changed |= assign(rect->anchorMinX, low);
        changed |= assign(rect->anchorMaxX, high);
    }
    if (changed)
    {
        registry.patch<UiRect>(fill);
    }
}

/// @brief Puts a handle's anchors at t along a direction; across, its anchors stay.
void placeHandle(Scene::Scene::Registry& registry, entt::entity handle, float t, UiDirection direction)
{
    UiRect* rect = registry.valid(handle) ? registry.try_get<UiRect>(handle) : nullptr;
    if (rect == nullptr)
    {
        return;
    }
    const float at = reversed(direction) ? 1.0F - t : t;
    bool changed = false;
    if (vertical(direction))
    {
        changed |= assign(rect->anchorMinY, at);
        changed |= assign(rect->anchorMaxY, at);
    }
    else
    {
        changed |= assign(rect->anchorMinX, at);
        changed |= assign(rect->anchorMaxX, at);
    }
    if (changed)
    {
        registry.patch<UiRect>(handle);
    }
}

/// @brief Sets an element's text when it differs.
void showText(Scene::Scene::Registry& registry, entt::entity entity, const std::string& text, bool richText)
{
    UiText* shown = registry.valid(entity) ? registry.try_get<UiText>(entity) : nullptr;
    if (shown == nullptr)
    {
        return;
    }
    bool changed = assign(shown->text, text);
    changed |= assign(shown->richText, richText);
    if (changed)
    {
        registry.patch<UiText>(entity);
    }
}

/// @brief Shows or hides an element when it differs.
void showElement(Scene::Scene::Registry& registry, entt::entity entity, bool visible)
{
    UiRect* rect = registry.valid(entity) ? registry.try_get<UiRect>(entity) : nullptr;
    if (rect != nullptr && assign(rect->visible, visible))
    {
        registry.patch<UiRect>(entity);
    }
}

/// @brief A laid-out element, or nothing when it isn't on screen this frame.
const UiElement* elementOf(std::span<const UiElement> elements, entt::entity entity)
{
    const auto it =
        std::ranges::find_if(elements, [entity](const UiElement& element) { return element.entity == entity; });
    return it != elements.end() ? &*it : nullptr;
}

/// @brief The element an element is under in the UI tree: its Scene::Parent, or a drop-down item's own link.
entt::entity parentElement(const Scene::Scene::Registry& registry, entt::entity entity)
{
    if (const Scene::Parent* parent = registry.try_get<Scene::Parent>(entity))
    {
        return parent->entity;
    }
    if (const UiDropdownItem* item = registry.try_get<UiDropdownItem>(entity))
    {
        return item->parent;
    }
    return entt::null;
}

/// @brief The nearest entity at or above @p entity, up to its canvas, that passes @p test; null when none.
template <typename Test>
entt::entity findUp(const Scene::Scene& scene, entt::entity entity, Test test)
{
    const Scene::Scene::Registry& registry = scene.registry();
    // A depth limit guards against a parent loop in a broken file.
    for (int depth = 0; depth < 256 && registry.valid(entity); ++depth)
    {
        if (test(entity))
        {
            return entity;
        }
        if (registry.all_of<UiCanvas>(entity))
        {
            break;
        }
        entity = parentElement(registry, entity);
    }
    return entt::null;
}

/// @brief The interactable widget an element belongs to: itself, or the nearest one above it (a button's label
///        counts as the button). Stops at the canvas.
entt::entity widgetFor(const Scene::Scene& scene, entt::entity entity)
{
    return findUp(scene, entity, [&](entt::entity at) { return isInteractable(scene, at); });
}

/// @brief The nearest scroll rect at or above an element; null when none.
entt::entity scrollRectFor(const Scene::Scene& scene, entt::entity entity)
{
    return findUp(scene, entity, [&](entt::entity at) { return scene.registry().all_of<UiScrollRect>(at); });
}

/// @brief Writes a slider's value (clamped, rounded when whole); true when it changed.
bool setSlider(UiSlider& slider, float value)
{
    value = std::clamp(value, std::min(slider.minValue, slider.maxValue), std::max(slider.minValue, slider.maxValue));
    if (slider.wholeNumbers)
    {
        value = std::round(value);
    }
    return assign(slider.value, value);
}

/// @brief One step of a slider: 1 for whole numbers, else a tenth of its range.
float sliderStep(const UiSlider& slider) noexcept
{
    return slider.wholeNumbers ? 1.0F : (slider.maxValue - slider.minValue) * 0.1F;
}

/// @brief Whether a field draws its characters as '*'.
bool masked(const UiInputField& field) noexcept
{
    return field.contentType == UiContentType::Password || field.contentType == UiContentType::Pin;
}

/// @brief The byte offset of code point @p index in @p text (its size when there are fewer).
std::size_t offsetOfCodepoint(std::string_view text, std::size_t index)
{
    std::size_t offset = 0;
    for (std::size_t i = 0; i < index && offset < text.size(); ++i)
    {
        (void)Text::decodeUtf8(text, offset);
    }
    return offset;
}

/// @brief Whether a code point counts as part of a word for Ctrl+arrows (letters, digits, '_', anything non-ASCII).
bool wordCharacter(char32_t codepoint) noexcept
{
    return codepoint >= 0x80 || codepoint == U'_' || (codepoint >= U'0' && codepoint <= U'9') ||
           (codepoint >= U'a' && codepoint <= U'z') || (codepoint >= U'A' && codepoint <= U'Z');
}

/// @brief The code point just before byte @p offset.
char32_t codepointBefore(std::string_view text, std::size_t offset)
{
    std::size_t at = Text::previousUtf8(text, offset);
    return Text::decodeUtf8(text, at);
}

/// @brief The start of the word before @p offset (spaces skipped first), as Ctrl+Left goes.
std::size_t wordLeft(std::string_view text, std::size_t offset)
{
    while (offset > 0 && !wordCharacter(codepointBefore(text, offset)))
    {
        offset = Text::previousUtf8(text, offset);
    }
    while (offset > 0 && wordCharacter(codepointBefore(text, offset)))
    {
        offset = Text::previousUtf8(text, offset);
    }
    return offset;
}

/// @brief The end of the word after @p offset and the spaces after it, as Ctrl+Right goes.
std::size_t wordRight(std::string_view text, std::size_t offset)
{
    const auto at = [&](std::size_t where)
    {
        std::size_t copy = where;
        return Text::decodeUtf8(text, copy);
    };
    while (offset < text.size() && wordCharacter(at(offset)))
    {
        (void)Text::decodeUtf8(text, offset);
    }
    while (offset < text.size() && !wordCharacter(at(offset)))
    {
        (void)Text::decodeUtf8(text, offset);
    }
    return offset;
}

/// @brief The start of the line holding byte @p offset.
std::size_t lineStart(std::string_view text, std::size_t offset)
{
    const std::size_t newline = offset == 0 ? std::string_view::npos : text.rfind('\n', offset - 1);
    return newline == std::string_view::npos ? 0 : newline + 1;
}

/// @brief The end of the line holding byte @p offset (before its '\n').
std::size_t lineEnd(std::string_view text, std::size_t offset)
{
    const std::size_t newline = text.find('\n', offset);
    return newline == std::string_view::npos ? text.size() : newline;
}

/// @brief Whether a field's content type takes a code point, typed at @p position into @p text; @p accepted is
///        what this edit already took before it.
bool acceptsCharacter(const UiInputField& field, char32_t codepoint, std::string_view text, std::size_t position,
                      std::string_view accepted)
{
    const bool digit = codepoint >= U'0' && codepoint <= U'9';
    // A leading minus: typed first, and the text doesn't start with one already.
    const bool leadingMinus = codepoint == U'-' && position + accepted.size() == 0 && (text.empty() || text[0] != '-');
    switch (field.contentType)
    {
        case UiContentType::Integer:
            return digit || leadingMinus;
        case UiContentType::Decimal:
            return digit || leadingMinus ||
                   (codepoint == U'.' && text.find('.') == std::string_view::npos &&
                    accepted.find('.') == std::string_view::npos);
        case UiContentType::Alphanumeric:
            return digit || (codepoint >= U'a' && codepoint <= U'z') || (codepoint >= U'A' && codepoint <= U'Z');
        case UiContentType::Pin:
            return digit;
        case UiContentType::Standard:
        case UiContentType::Password:
            break;
    }
    return codepoint >= 0x20 && codepoint != 0x7F;
}

/// @brief Compiles a pattern, or nothing when it's empty or doesn't compile.
std::optional<Text::Regex> compiled(const std::string& pattern)
{
    if (pattern.empty())
    {
        return std::nullopt;
    }
    Result<Text::Regex> regex = Text::Regex::compile(pattern);
    return regex ? std::optional<Text::Regex>{std::move(*regex)} : std::nullopt;
}

/// @brief The box around an element and everything under it (the elements after it with a greater depth, up to a
///        pop-up drawn after the canvas, which isn't under it).
UiBox extentOf(std::span<const UiElement> elements, const UiElement& root)
{
    const auto index = static_cast<std::size_t>(&root - elements.data());
    float right = root.box.x + root.box.width;
    float bottom = root.box.y + root.box.height;
    for (std::size_t i = index + 1; i < elements.size() && elements[i].depth > root.depth && !elements[i].popup; ++i)
    {
        right = std::max(right, elements[i].box.x + elements[i].box.width);
        bottom = std::max(bottom, elements[i].box.y + elements[i].box.height);
    }
    return {.x = root.box.x, .y = root.box.y, .width = right - root.box.x, .height = bottom - root.box.y};
}

/// @brief How far a scroll rect can scroll, canvas units.
struct ScrollLimits
{
    float maxX = 0.0F;  ///< Right.
    float maxY = 0.0F;  ///< Down.
    float scale = 1.0F; ///< Screen pixels per canvas unit.
};

/// @brief A scroll rect's limits, or nothing when its content or viewport isn't laid out.
std::optional<ScrollLimits> scrollLimits(const Scene::Scene& scene, std::span<const UiElement> elements,
                                         entt::entity scrollRect)
{
    const UiScrollRect& data = scene.registry().get<UiScrollRect>(scrollRect);
    const UiElement* content = elementOf(elements, data.content);
    const UiElement* viewport = elementOf(elements, scene.registry().valid(data.viewport) ? data.viewport : scrollRect);
    if (content == nullptr || viewport == nullptr || content->scale <= 0.0F)
    {
        return std::nullopt;
    }
    const UiBox extent = extentOf(elements, *content);
    return ScrollLimits{.maxX = std::max(0.0F, (extent.width - viewport->box.width) / content->scale),
                        .maxY = std::max(0.0F, (extent.height - viewport->box.height) / content->scale),
                        .scale = content->scale};
}
} // namespace

bool isInteractable(const Scene::Scene& scene, entt::entity entity)
{
    const Scene::Scene::Registry& registry = scene.registry();
    if (!registry.valid(entity))
    {
        return false;
    }
    if (const UiButton* button = registry.try_get<UiButton>(entity))
    {
        return button->interactable;
    }
    if (const UiToggle* toggle = registry.try_get<UiToggle>(entity))
    {
        return toggle->interactable;
    }
    if (const UiSlider* slider = registry.try_get<UiSlider>(entity))
    {
        return slider->interactable;
    }
    if (const UiInputField* field = registry.try_get<UiInputField>(entity))
    {
        return field->interactable;
    }
    if (const UiDropdown* dropdown = registry.try_get<UiDropdown>(entity))
    {
        return dropdown->interactable;
    }
    return false;
}

std::optional<double> widgetValue(const Scene::Scene& scene, entt::entity entity)
{
    const Scene::Scene::Registry& registry = scene.registry();
    if (!registry.valid(entity))
    {
        return std::nullopt;
    }
    if (const UiSlider* slider = registry.try_get<UiSlider>(entity))
    {
        return static_cast<double>(slider->value);
    }
    if (const UiToggle* toggle = registry.try_get<UiToggle>(entity))
    {
        return toggle->isOn ? 1.0 : 0.0;
    }
    if (const UiProgressBar* bar = registry.try_get<UiProgressBar>(entity))
    {
        return static_cast<double>(bar->value);
    }
    if (const UiDropdown* dropdown = registry.try_get<UiDropdown>(entity))
    {
        return static_cast<double>(dropdown->value);
    }
    return std::nullopt;
}

bool setWidgetValue(Scene::Scene& scene, entt::entity entity, double value)
{
    Scene::Scene::Registry& registry = scene.registry();
    if (!registry.valid(entity))
    {
        return false;
    }
    if (UiSlider* slider = registry.try_get<UiSlider>(entity))
    {
        if (setSlider(*slider, static_cast<float>(value)))
        {
            registry.patch<UiSlider>(entity);
        }
        return true;
    }
    if (UiToggle* toggle = registry.try_get<UiToggle>(entity))
    {
        if (assign(toggle->isOn, value != 0.0))
        {
            registry.patch<UiToggle>(entity);
        }
        return true;
    }
    if (UiProgressBar* bar = registry.try_get<UiProgressBar>(entity))
    {
        if (assign(bar->value, std::clamp(static_cast<float>(value), 0.0F, 1.0F)))
        {
            registry.patch<UiProgressBar>(entity);
        }
        return true;
    }
    if (UiDropdown* dropdown = registry.try_get<UiDropdown>(entity))
    {
        const auto last = static_cast<double>(std::max<std::size_t>(dropdown->options.size(), 1) - 1);
        if (assign(dropdown->value, static_cast<std::int32_t>(std::clamp(std::round(value), 0.0, last))))
        {
            registry.patch<UiDropdown>(entity);
        }
        return true;
    }
    return false;
}

std::string inputFieldDisplay(const UiInputField& field)
{
    return masked(field) ? std::string(Text::utf8Length(field.text), '*') : field.text;
}

std::size_t inputFieldDisplayOffset(const UiInputField& field, std::size_t textOffset)
{
    textOffset = std::min(textOffset, field.text.size());
    return masked(field) ? Text::utf8Length(std::string_view{field.text}.substr(0, textOffset)) : textOffset;
}

std::size_t inputFieldTextOffset(const UiInputField& field, std::size_t displayOffset)
{
    return masked(field) ? offsetOfCodepoint(field.text, displayOffset) : std::min(displayOffset, field.text.size());
}

bool takesPointer(const Scene::Scene& scene, entt::entity entity)
{
    return entity != entt::null &&
           (widgetFor(scene, entity) != entt::null || scrollRectFor(scene, entity) != entt::null);
}

void applyUiWidgets(Scene::Scene& scene)
{
    Scene::Scene::Registry& registry = scene.registry();
    for (const auto [entity, toggle] : registry.view<const UiToggle>().each())
    {
        showElement(registry, toggle.checkmark, toggle.isOn);
    }
    for (const auto [entity, slider] : registry.view<const UiSlider>().each())
    {
        const float t = fraction(slider.value, slider.minValue, slider.maxValue);
        placeFill(registry, slider.fill, t, slider.direction);
        placeHandle(registry, slider.handle, t, slider.direction);
    }
    for (const auto [entity, bar] : registry.view<const UiProgressBar>().each())
    {
        placeFill(registry, bar.fill, std::clamp(bar.value, 0.0F, 1.0F), bar.direction);
    }
    for (const auto [entity, field] : registry.view<UiInputField>().each())
    {
        // Typed text is shown as typed: tags in it are characters, not formatting.
        showText(registry, field.textElement, inputFieldDisplay(field), false);
        showElement(registry, field.placeholder, field.text.empty());
        // Kept up to date for text set by scripts too, not only typing; a pattern that doesn't compile is never met.
        bool valid = true;
        if (!field.validPattern.empty())
        {
            const std::optional<Text::Regex> regex = compiled(field.validPattern);
            valid = regex.has_value() && regex->matchWhole(field.text).has_value();
        }
        if (assign(field.valid, valid))
        {
            registry.patch<UiInputField>(entity);
        }
    }
    for (const auto [entity, dropdown] : registry.view<const UiDropdown>().each())
    {
        const bool inRange = dropdown.value >= 0 && static_cast<std::size_t>(dropdown.value) < dropdown.options.size();
        showText(registry, dropdown.caption, inRange ? dropdown.options[static_cast<std::size_t>(dropdown.value)] : "",
                 true);
    }
    for (const auto [entity, scroll] : registry.view<const UiScrollRect>().each())
    {
        UiRect* content = registry.valid(scroll.content) ? registry.try_get<UiRect>(scroll.content) : nullptr;
        if (content == nullptr)
        {
            continue;
        }
        // Scrolling down moves the content up (y is up in canvas units).
        bool changed = assign(content->x, -scroll.scrollX);
        changed |= assign(content->y, scroll.scrollY);
        if (changed)
        {
            registry.patch<UiRect>(scroll.content);
        }
    }
}

Math::Color tintColor(const UiColorTint& tint, const Scene::Scene& scene, entt::entity widget, const UiStates& states)
{
    if (!isInteractable(scene, widget))
    {
        return tint.disabled;
    }
    // Held, or clicked a moment ago: a click is usually a press and release within one frame, which would
    // otherwise never be drawn pressed (Unity's Button does the same after a submit).
    if (states.pressed == widget || (states.flashed == widget && states.flashSeconds > 0.0F))
    {
        return tint.pressed;
    }
    if (states.hovered == widget)
    {
        return tint.highlighted;
    }
    if (states.focused == widget)
    {
        return tint.selected;
    }
    return tint.normal;
}

void UiInteraction::update(Scene::Scene& scene, std::span<const UiElement> elements, const UiPointerInput& pointer,
                           const UiNavigationInput& navigation, std::vector<UiEvent>& events, float deltaSeconds,
                           const UiFontLookup* fonts)
{
    Scene::Scene::Registry& registry = scene.registry();
    m_states.flashSeconds = std::max(0.0F, m_states.flashSeconds - deltaSeconds);
    m_blinkSeconds += deltaSeconds;
    m_states.caretVisible = std::fmod(m_blinkSeconds, 2.0F * c_blinkSeconds) < c_blinkSeconds;

    // A drop-down that closed without us (destroyed, made non-interactable, reset()) leaves no items behind.
    const bool dropdownAlive =
        isInteractable(scene, m_states.openDropdown) && elementOf(elements, m_states.openDropdown) != nullptr;
    if (!dropdownAlive && (m_states.openDropdown != entt::null || !registry.view<UiDropdownItem>().empty()))
    {
        closeDropdown(scene, false);
    }

    // Widgets that went away, were hidden (not laid out) or turned off since the last frame let go of everything.
    const auto alive = [&](entt::entity entity)
    {
        return entity != entt::null && isInteractable(scene, entity) && elementOf(elements, entity) != nullptr;
    };
    for (entt::entity* state : {&m_states.hovered, &m_states.pressed})
    {
        if (!alive(*state))
        {
            *state = entt::null;
        }
    }
    if (m_states.focused != entt::null && !alive(m_states.focused))
    {
        setFocus(scene, entt::null, events);
    }
    syncScrollRects(scene, elements, {});
    // A scrollbar the player moved this frame scrolls its scroll rect, however update() returns below.
    struct SyncAtEnd
    {
        UiInteraction& self;
        Scene::Scene& scene;
        std::span<const UiElement> elements;
        std::vector<UiEvent>& events;
        std::size_t first;
        ~SyncAtEnd()
        {
            self.syncScrollRects(scene, elements, std::span<const UiEvent>{events}.subspan(first));
        }
    } syncAtEnd{*this, scene, elements, events, events.size()};

    m_states.hovered = pointer.inside ? widgetFor(scene, elementAt(elements, pointer.x, pointer.y)) : entt::null;

    // Every press and release in order, each where it happened. Spam clicking in a slow frame gives several, and
    // a release followed by a new press; one pair of flags would merge them and lose clicks (owner report, #289).
    std::array<UiPointerEdge, 2> fromFlags{};
    std::span<const UiPointerEdge> edges = pointer.edges;
    if (edges.empty())
    {
        std::size_t count = 0;
        if (pointer.pressed)
        {
            fromFlags[count++] = {.x = pointer.x, .y = pointer.y, .down = true};
        }
        if (pointer.released)
        {
            fromFlags[count++] = {.x = pointer.x, .y = pointer.y, .down = false};
        }
        edges = std::span<const UiPointerEdge>{fromFlags.data(), count};
    }
    const auto isSlider = [&registry](entt::entity widget)
    {
        return widget != entt::null && registry.all_of<UiSlider>(widget);
    };
    for (const UiPointerEdge& edge : edges)
    {
        const entt::entity under = elementAt(elements, edge.x, edge.y);
        const entt::entity hit = widgetFor(scene, under);
        if (edge.down)
        {
            // A press on nothing takes the focus away, as clicking beside a field does in any UI.
            m_states.pressed = hit;
            setFocus(scene, hit, events);
            m_dragScroll = scrollRectFor(scene, under);
            m_dragging = false;
            m_pressX = edge.x;
            m_pressY = edge.y;
            m_dragX = edge.x;
            m_dragY = edge.y;
            if (isSlider(hit))
            {
                dragSlider(scene, elements, hit, edge.x, edge.y, events);
            }
            if (hit != entt::null && hit == m_states.editing)
            {
                placeCaret(scene, elements, edge.x, edge.y, navigation.shift, fonts);
                m_selecting = true;
            }
            continue;
        }
        if (isSlider(m_states.pressed))
        {
            dragSlider(scene, elements, m_states.pressed, edge.x, edge.y, events); // lets go where it was dropped
        }
        // A click is a press and a release on the same widget; dragging off it, or scrolling, cancels it.
        else if (m_states.pressed != entt::null && m_states.pressed == hit && !m_dragging)
        {
            activate(scene, m_states.pressed, events);
        }
        m_states.pressed = entt::null;
        m_selecting = false;
        m_dragging = false;
        m_dragScroll = entt::null;
    }
    if (pointer.down)
    {
        if (isSlider(m_states.pressed))
        {
            dragSlider(scene, elements, m_states.pressed, pointer.x, pointer.y, events); // follows while held
        }
        else if (m_selecting)
        {
            placeCaret(scene, elements, pointer.x, pointer.y, true, fonts);
        }
        else if (registry.valid(m_dragScroll))
        {
            // Past a few pixels a press becomes a drag of the scroll rect under it, and no longer a click.
            if (!m_dragging && std::hypot(pointer.x - m_pressX, pointer.y - m_pressY) > c_dragThreshold)
            {
                m_dragging = true;
                m_states.pressed = entt::null;
            }
            if (m_dragging)
            {
                const std::optional<ScrollLimits> limits = scrollLimits(scene, elements, m_dragScroll);
                const float scale = limits ? limits->scale : 1.0F;
                // The content follows the pointer: dragging up shows what's further down.
                scrollBy(scene, elements, m_dragScroll, -(pointer.x - m_dragX) / scale, -(pointer.y - m_dragY) / scale);
            }
        }
        m_dragX = pointer.x;
        m_dragY = pointer.y;
    }
    else
    {
        m_states.pressed = entt::null; // a release that never reached us (focus lost) lets go too
        m_selecting = false;
        m_dragging = false;
        m_dragScroll = entt::null;
    }

    // The wheel: a slider under the pointer, else a scroll rect under it, else a focused slider.
    if (pointer.wheelX != 0.0F || pointer.wheelY != 0.0F)
    {
        const entt::entity scrollUnder =
            pointer.inside ? scrollRectFor(scene, elementAt(elements, pointer.x, pointer.y)) : entt::null;
        entt::entity slider = isSlider(m_states.hovered) ? m_states.hovered : entt::null;
        if (slider == entt::null && scrollUnder == entt::null && isSlider(m_states.focused))
        {
            slider = m_states.focused;
        }
        if (slider != entt::null)
        {
            UiSlider& data = registry.get<UiSlider>(slider);
            const float notches = pointer.wheelY != 0.0F ? pointer.wheelY : pointer.wheelX;
            if (setSlider(data, data.value + (notches * sliderStep(data))))
            {
                registry.patch<UiSlider>(slider);
                events.push_back(
                    {.kind = UiEventKind::ValueChanged, .entity = slider, .value = static_cast<double>(data.value)});
            }
        }
        else if (scrollUnder != entt::null)
        {
            const UiScrollRect& data = registry.get<UiScrollRect>(scrollUnder);
            // Wheel up scrolls up; a scroll rect that only scrolls sideways takes the wheel sideways.
            float dx = -pointer.wheelX * data.wheelSpeed;
            float dy = -pointer.wheelY * data.wheelSpeed;
            if (!data.vertical && data.horizontal && dx == 0.0F)
            {
                std::swap(dx, dy);
            }
            scrollBy(scene, elements, scrollUnder, dx, dy);
        }
    }

    if (registry.valid(m_states.editing))
    {
        editText(scene, elements, navigation, events);
        // Up and down leave a single-line field, as Unity's do; a multi-line field moves its caret with them.
        const UiInputField* field = registry.try_get<UiInputField>(m_states.editing);
        if (field != nullptr && field->lineType == UiLineType::SingleLine && navigation.moveY != 0)
        {
            navigate(scene, elements, 0, navigation.moveY, events);
        }
        return;
    }
    if (navigation.cancel && m_states.openDropdown != entt::null)
    {
        closeDropdown(scene, true);
        return;
    }
    if (navigation.submit && m_states.focused != entt::null)
    {
        activate(scene, m_states.focused, events);
    }
    if (navigation.moveX != 0 || navigation.moveY != 0)
    {
        navigate(scene, elements, navigation.moveX, navigation.moveY, events);
    }
}

bool UiInteraction::press(Scene::Scene& scene, entt::entity widget, std::vector<UiEvent>& events)
{
    const Scene::Scene::Registry& registry = scene.registry();
    if (!isInteractable(scene, widget) || !registry.any_of<UiButton, UiToggle>(widget))
    {
        return false;
    }
    setFocus(scene, widget, events);
    activate(scene, widget, events);
    return true;
}

bool UiInteraction::focus(Scene::Scene& scene, entt::entity widget)
{
    if (widget != entt::null && !isInteractable(scene, widget))
    {
        return false;
    }
    std::vector<UiEvent> ignored;
    setFocus(scene, widget, ignored);
    return true;
}

void UiInteraction::setFocus(Scene::Scene& scene, entt::entity widget, std::vector<UiEvent>& events)
{
    Scene::Scene::Registry& registry = scene.registry();
    if (widget == m_states.focused &&
        (widget == entt::null || widget != m_states.editing || registry.all_of<UiInputField>(widget)))
    {
        return;
    }
    // Leaving a multi-line field submits it (Enter adds lines there); a single-line one submitted on Enter already.
    if (registry.valid(m_states.editing) && m_states.editing != widget)
    {
        const UiInputField* field = registry.try_get<UiInputField>(m_states.editing);
        if (field != nullptr && field->lineType == UiLineType::MultiLine && field->text != m_editStartText)
        {
            events.push_back({.kind = UiEventKind::Submit, .entity = m_states.editing, .text = field->text});
        }
    }
    m_states.editing = entt::null;
    m_selecting = false;
    // Focus moving out of an open list closes it.
    if (m_states.openDropdown != entt::null && widget != m_states.openDropdown)
    {
        const UiDropdownItem* item = registry.valid(widget) ? registry.try_get<UiDropdownItem>(widget) : nullptr;
        if (item == nullptr || item->dropdown != m_states.openDropdown)
        {
            closeDropdown(scene, false);
        }
    }
    m_states.focused = widget;
    if (const UiInputField* field = registry.valid(widget) ? registry.try_get<UiInputField>(widget) : nullptr)
    {
        m_states.editing = widget;
        m_editStartText = field->text;
        m_states.caret = field->text.size();
        m_states.selectionAnchor = m_states.caret;
        m_blinkSeconds = 0.0F;
        m_states.caretVisible = true;
    }
}

void UiInteraction::activate(Scene::Scene& scene, entt::entity widget, std::vector<UiEvent>& events)
{
    Scene::Scene::Registry& registry = scene.registry();
    m_states.flashed = widget;
    const UiColorTint* tint = registry.try_get<UiColorTint>(widget);
    m_states.flashSeconds = tint != nullptr ? std::clamp(tint->fadeDuration, 0.0F, 1.0F) : 0.0F;
    if (registry.all_of<UiDropdownItem>(widget))
    {
        chooseItem(scene, widget, events);
    }
    else if (registry.all_of<UiButton>(widget))
    {
        events.push_back({.kind = UiEventKind::Click, .entity = widget});
    }
    else if (UiToggle* toggle = registry.try_get<UiToggle>(widget))
    {
        toggle->isOn = !toggle->isOn;
        registry.patch<UiToggle>(widget);
        events.push_back({.kind = UiEventKind::ValueChanged, .entity = widget, .value = toggle->isOn ? 1.0 : 0.0});
    }
    else if (registry.all_of<UiDropdown>(widget))
    {
        if (m_states.openDropdown == widget)
        {
            closeDropdown(scene, true);
        }
        else
        {
            openDropdown(scene, widget);
        }
    }
}

void UiInteraction::editText(Scene::Scene& scene, std::span<const UiElement> elements,
                             const UiNavigationInput& navigation, std::vector<UiEvent>& events)
{
    (void)elements;
    Scene::Scene::Registry& registry = scene.registry();
    UiInputField& field = registry.get<UiInputField>(m_states.editing);
    std::string& text = field.text;
    std::size_t& caret = m_states.caret;
    std::size_t& anchor = m_states.selectionAnchor;
    caret = std::min(caret, text.size());
    anchor = std::min(anchor, text.size());
    const bool canEdit = !field.readOnly;
    bool changed = false;
    bool moved = false;
    const auto low = [&]
    {
        return std::min(caret, anchor);
    };
    const auto high = [&]
    {
        return std::max(caret, anchor);
    };
    const auto deleteSelection = [&]
    {
        if (caret == anchor)
        {
            return false;
        }
        text.erase(low(), high() - low());
        caret = low();
        anchor = caret;
        changed = true;
        return true;
    };
    // The character pattern is compiled once per frame of typing, not per character.
    std::optional<std::optional<Text::Regex>> characterPattern;
    const auto insert = [&](std::string_view typed)
    {
        if (!characterPattern)
        {
            characterPattern = compiled(field.characterPattern);
        }
        // Accepted characters are worked out against the text without the selection, which they replace.
        std::string remaining = text;
        remaining.erase(low(), high() - low());
        const std::size_t position = low();
        std::size_t count = Text::utf8Length(remaining);
        std::string accepted;
        for (std::size_t offset = 0; offset < typed.size();)
        {
            const std::size_t start = offset;
            const char32_t codepoint = Text::decodeUtf8(typed, offset);
            if (codepoint == U'\r' || (codepoint == U'\n' && field.lineType == UiLineType::SingleLine))
            {
                continue;
            }
            if (field.characterLimit > 0 && count >= static_cast<std::size_t>(field.characterLimit))
            {
                break;
            }
            const std::string_view character = typed.substr(start, offset - start);
            const bool allowed =
                codepoint == U'\n' || acceptsCharacter(field, codepoint, remaining, position, accepted);
            if (!allowed || (*characterPattern && codepoint != U'\n' && !(*characterPattern)->matchWhole(character)))
            {
                continue;
            }
            accepted += character;
            ++count;
        }
        if (accepted.empty())
        {
            return;
        }
        deleteSelection();
        text.insert(caret, accepted);
        caret += accepted.size();
        anchor = caret;
        changed = true;
    };
    const auto moveTo = [&](std::size_t target)
    {
        caret = target;
        if (!navigation.shift)
        {
            anchor = caret;
        }
        moved = true;
    };

    if (navigation.selectAll)
    {
        anchor = 0;
        caret = text.size();
        moved = true;
    }
    if ((navigation.copy || navigation.cut) && caret != anchor && !masked(field))
    {
        events.push_back(
            {.kind = UiEventKind::Copy, .entity = m_states.editing, .text = text.substr(low(), high() - low())});
        if (navigation.cut && canEdit)
        {
            deleteSelection();
        }
    }
    if (navigation.paste && canEdit && !navigation.clipboard.empty())
    {
        insert(navigation.clipboard);
    }
    if (!navigation.text.empty() && canEdit)
    {
        insert(navigation.text);
    }
    if (navigation.backspace && canEdit && !deleteSelection() && caret > 0)
    {
        const std::size_t from = navigation.word ? wordLeft(text, caret) : Text::previousUtf8(text, caret);
        text.erase(from, caret - from);
        caret = from;
        anchor = caret;
        changed = true;
    }
    if (navigation.deleteKey && canEdit && !deleteSelection() && caret < text.size())
    {
        std::size_t to = caret;
        if (navigation.word)
        {
            to = wordRight(text, caret);
        }
        else
        {
            (void)Text::decodeUtf8(text, to);
        }
        text.erase(caret, to - caret);
        changed = true;
    }
    if (navigation.moveX != 0)
    {
        if (caret != anchor && !navigation.shift)
        {
            moveTo(navigation.moveX < 0 ? low() : high()); // an arrow first collapses the selection to its side
        }
        else if (navigation.moveX < 0 && caret > 0)
        {
            moveTo(navigation.word ? wordLeft(text, caret) : Text::previousUtf8(text, caret));
        }
        else if (navigation.moveX > 0 && caret < text.size())
        {
            std::size_t next = caret;
            if (navigation.word)
            {
                next = wordRight(text, caret);
            }
            else
            {
                (void)Text::decodeUtf8(text, next);
            }
            moveTo(next);
        }
    }
    if (navigation.moveY != 0 && field.lineType == UiLineType::MultiLine)
    {
        // The same column (in characters) on the line above or below, or that line's end if it's shorter.
        const std::size_t start = lineStart(text, caret);
        const std::size_t column = Text::utf8Length(std::string_view{text}.substr(start, caret - start));
        std::size_t target = caret;
        if (navigation.moveY > 0 && start > 0)
        {
            const std::size_t above = lineStart(text, start - 1);
            target = std::min(above + offsetOfCodepoint(std::string_view{text}.substr(above), column), start - 1);
        }
        else if (navigation.moveY < 0)
        {
            const std::size_t end = lineEnd(text, caret);
            if (end < text.size())
            {
                const std::size_t below = end + 1;
                target = std::min(below + offsetOfCodepoint(std::string_view{text}.substr(below), column),
                                  lineEnd(text, below));
            }
        }
        moveTo(target);
    }
    if (navigation.home)
    {
        moveTo(lineStart(text, caret));
    }
    if (navigation.end)
    {
        moveTo(lineEnd(text, caret));
    }
    if (navigation.submit)
    {
        if (field.lineType == UiLineType::MultiLine)
        {
            if (canEdit)
            {
                insert("\n");
            }
        }
        else
        {
            m_states.flashed = m_states.editing;
            events.push_back({.kind = UiEventKind::Submit, .entity = m_states.editing, .text = text});
        }
    }
    if (navigation.cancel && canEdit && text != m_editStartText)
    {
        text = m_editStartText;
        caret = text.size();
        anchor = caret;
        changed = true;
    }
    if (changed)
    {
        registry.patch<UiInputField>(m_states.editing);
        events.push_back({.kind = UiEventKind::TextChanged, .entity = m_states.editing, .text = text});
    }
    if (changed || moved)
    {
        m_blinkSeconds = 0.0F; // the caret shows at once where it went
        m_states.caretVisible = true;
    }
}

void UiInteraction::placeCaret(Scene::Scene& scene, std::span<const UiElement> elements, float x, float y, bool extend,
                               const UiFontLookup* fonts)
{
    const Scene::Scene::Registry& registry = scene.registry();
    const UiInputField& field = registry.get<UiInputField>(m_states.editing);
    std::size_t display = inputFieldDisplay(field).size();
    const UiElement* element = elementOf(elements, field.textElement);
    const UiText* text = registry.valid(field.textElement) ? registry.try_get<UiText>(field.textElement) : nullptr;
    UiTextLayout layout;
    if (fonts != nullptr && element != nullptr && text != nullptr &&
        layoutElementText(*text, *element, *fonts, layout) && !layout.lineBoxes.empty())
    {
        const float localX = x - element->box.x;
        const float localY = y - element->box.y;
        // The line under the pointer, or the nearest one above or below the text.
        std::size_t line = 0;
        float nearest = std::numeric_limits<float>::max();
        for (std::size_t i = 0; i < layout.lineBoxes.size(); ++i)
        {
            const UiTextLine& box = layout.lineBoxes[i];
            const float distance =
                localY < box.top ? box.top - localY : std::max(0.0F, localY - (box.top + box.height));
            if (distance < nearest)
            {
                nearest = distance;
                line = i;
            }
        }
        // The boundary nearest the pointer: before the first character whose middle is right of it.
        display = layout.lineBoxes[line].endOffset;
        for (const UiTextCharacter& character : layout.characters)
        {
            if (character.line == line && localX < character.x + (character.advance * 0.5F))
            {
                display = character.offset;
                break;
            }
        }
    }
    m_states.caret = inputFieldTextOffset(field, display);
    if (!extend)
    {
        m_states.selectionAnchor = m_states.caret;
    }
    m_blinkSeconds = 0.0F;
    m_states.caretVisible = true;
}

void UiInteraction::openDropdown(Scene::Scene& scene, entt::entity dropdown)
{
    Scene::Scene::Registry& registry = scene.registry();
    const UiDropdown& data = registry.get<UiDropdown>(dropdown);
    const UiRect* templateRect =
        registry.valid(data.itemTemplate) ? registry.try_get<UiRect>(data.itemTemplate) : nullptr;
    if (!registry.valid(data.list) || !registry.all_of<UiRect>(data.list) || templateRect == nullptr ||
        data.options.empty())
    {
        return;
    }
    closeDropdown(scene, false);
    const UiRect itemRect = *templateRect;
    // The template's parts (its label, a checkmark), copied into every item.
    std::vector<entt::entity> parts;
    for (const auto [entity, parent] : registry.view<const Scene::Parent>().each())
    {
        if (parent.entity == data.itemTemplate && registry.all_of<UiRect>(entity))
        {
            parts.push_back(entity);
        }
    }
    std::ranges::sort(parts, [&](entt::entity a, entt::entity b)
                      { return registry.get<UiRect>(a).order < registry.get<UiRect>(b).order; });
    // Copies the drawn components from one entity to a new one, with the option's text in place of any text.
    const auto copyLook = [&](entt::entity from, entt::entity to, const std::string& option)
    {
        if (const UiImage* image = registry.try_get<UiImage>(from))
        {
            registry.emplace<UiImage>(to, *image);
        }
        if (const UiText* text = registry.try_get<UiText>(from))
        {
            UiText copy = *text;
            copy.text = option;
            registry.emplace<UiText>(to, copy);
        }
    };
    const std::vector<std::string> options = data.options; // entity creation may move the component's storage
    const auto count = static_cast<std::int32_t>(options.size());
    entt::entity chosen = entt::null;
    for (std::int32_t i = 0; i < count; ++i)
    {
        const std::string& option = options[static_cast<std::size_t>(i)];
        const entt::entity item = scene.createTransient("Item");
        UiRect rect = itemRect;
        rect.visible = true;
        rect.y = itemRect.y - (static_cast<float>(i) * itemRect.height);
        registry.emplace<UiRect>(item, rect);
        copyLook(data.itemTemplate, item, option);
        registry.emplace<UiButton>(item);
        if (const UiColorTint* tint = registry.try_get<UiColorTint>(data.itemTemplate))
        {
            UiColorTint copy = *tint;
            copy.target = entt::null; // its own image (the template's target is the template)
            registry.emplace<UiColorTint>(item, copy);
        }
        registry.emplace<UiDropdownItem>(item, UiDropdownItem{.dropdown = dropdown, .index = i, .parent = data.list});
        for (const entt::entity part : parts)
        {
            const entt::entity copy = scene.createTransient("ItemPart");
            registry.emplace<UiRect>(copy, registry.get<UiRect>(part));
            copyLook(part, copy, option);
            registry.emplace<UiDropdownItem>(copy, UiDropdownItem{.dropdown = dropdown, .index = i, .parent = item});
        }
        if (i == registry.get<UiDropdown>(dropdown).value)
        {
            chosen = item;
        }
    }
    // A list that isn't stretched up and down is sized to its items.
    UiRect& list = registry.get<UiRect>(data.list);
    bool changed = assign(list.visible, true);
    if (list.anchorMinY == list.anchorMaxY)
    {
        changed |= assign(list.height, static_cast<float>(count) * itemRect.height);
    }
    if (changed)
    {
        registry.patch<UiRect>(data.list);
    }
    m_states.openDropdown = dropdown;
    m_states.focused = chosen != entt::null ? chosen : dropdown;
}

void UiInteraction::closeDropdown(Scene::Scene& scene, bool refocus)
{
    Scene::Scene::Registry& registry = scene.registry();
    std::vector<entt::entity> items;
    for (const auto [entity, item] : registry.view<const UiDropdownItem>().each())
    {
        items.push_back(entity);
        // Hide the list of any drop-down whose items these are (a stray list after reset() too).
        if (const UiDropdown* dropdown =
                registry.valid(item.dropdown) ? registry.try_get<UiDropdown>(item.dropdown) : nullptr)
        {
            showElement(registry, dropdown->list, false);
        }
    }
    if (const UiDropdown* open =
            registry.valid(m_states.openDropdown) ? registry.try_get<UiDropdown>(m_states.openDropdown) : nullptr)
    {
        showElement(registry, open->list, false);
    }
    for (const entt::entity item : items)
    {
        for (entt::entity* state : {&m_states.hovered, &m_states.pressed, &m_states.focused, &m_states.flashed})
        {
            if (*state == item)
            {
                *state = entt::null;
            }
        }
        scene.destroy(item);
    }
    if (refocus && registry.valid(m_states.openDropdown))
    {
        m_states.focused = m_states.openDropdown;
    }
    m_states.openDropdown = entt::null;
}

void UiInteraction::chooseItem(Scene::Scene& scene, entt::entity item, std::vector<UiEvent>& events)
{
    Scene::Scene::Registry& registry = scene.registry();
    const UiDropdownItem data = registry.get<UiDropdownItem>(item);
    if (UiDropdown* dropdown = registry.valid(data.dropdown) ? registry.try_get<UiDropdown>(data.dropdown) : nullptr)
    {
        if (assign(dropdown->value, data.index))
        {
            registry.patch<UiDropdown>(data.dropdown);
            events.push_back(
                {.kind = UiEventKind::ValueChanged, .entity = data.dropdown, .value = static_cast<double>(data.index)});
        }
        m_states.flashed = data.dropdown;
    }
    closeDropdown(scene, true);
}

void UiInteraction::scrollBy(Scene::Scene& scene, std::span<const UiElement> elements, entt::entity scrollRect,
                             float dx, float dy)
{
    Scene::Scene::Registry& registry = scene.registry();
    UiScrollRect* data = registry.valid(scrollRect) ? registry.try_get<UiScrollRect>(scrollRect) : nullptr;
    const std::optional<ScrollLimits> limits =
        data != nullptr ? scrollLimits(scene, elements, scrollRect) : std::nullopt;
    if (!limits)
    {
        return;
    }
    bool changed = false;
    if (data->horizontal)
    {
        changed |= assign(data->scrollX, std::clamp(data->scrollX + dx, 0.0F, limits->maxX));
    }
    if (data->vertical)
    {
        changed |= assign(data->scrollY, std::clamp(data->scrollY + dy, 0.0F, limits->maxY));
    }
    if (changed)
    {
        registry.patch<UiScrollRect>(scrollRect);
    }
}

void UiInteraction::scrollIntoView(Scene::Scene& scene, std::span<const UiElement> elements, entt::entity widget)
{
    const Scene::Scene::Registry& registry = scene.registry();
    const UiElement* target = elementOf(elements, widget);
    if (target == nullptr)
    {
        return;
    }
    // Every scroll rect around it, innermost first; boxes are this frame's, so each moves by what it lacks.
    for (entt::entity at = scrollRectFor(scene, parentElement(registry, widget)); at != entt::null;
         at = scrollRectFor(scene, parentElement(registry, at)))
    {
        const UiScrollRect& data = registry.get<UiScrollRect>(at);
        const UiElement* viewport = elementOf(elements, registry.valid(data.viewport) ? data.viewport : at);
        if (viewport == nullptr || viewport->scale <= 0.0F)
        {
            continue;
        }
        const UiBox& box = target->box;
        const UiBox& view = viewport->box;
        float dx = 0.0F;
        float dy = 0.0F;
        if (box.y < view.y)
        {
            dy = box.y - view.y;
        }
        else if (box.y + box.height > view.y + view.height)
        {
            dy = std::min(box.y + box.height - (view.y + view.height), box.y - view.y);
        }
        if (box.x < view.x)
        {
            dx = box.x - view.x;
        }
        else if (box.x + box.width > view.x + view.width)
        {
            dx = std::min(box.x + box.width - (view.x + view.width), box.x - view.x);
        }
        scrollBy(scene, elements, at, dx / viewport->scale, dy / viewport->scale);
    }
}

void UiInteraction::syncScrollRects(Scene::Scene& scene, std::span<const UiElement> elements,
                                    std::span<const UiEvent> moved)
{
    Scene::Scene::Registry& registry = scene.registry();
    for (const auto [entity, data] : registry.view<UiScrollRect>().each())
    {
        const std::optional<ScrollLimits> limits = scrollLimits(scene, elements, entity);
        if (!limits)
        {
            continue;
        }
        bool changed = assign(data.scrollX, std::clamp(data.scrollX, 0.0F, limits->maxX));
        changed |= assign(data.scrollY, std::clamp(data.scrollY, 0.0F, limits->maxY));
        // A bar the player moved drives the scroll rect; otherwise the bar follows it, so a scroll position set by a
        // script or the wheel shows on the bar.
        const auto syncBar = [&](entt::entity bar, float& scroll, float maximum, bool fromTop)
        {
            UiSlider* slider = registry.valid(bar) ? registry.try_get<UiSlider>(bar) : nullptr;
            if (slider == nullptr)
            {
                return;
            }
            const bool wasMoved =
                std::ranges::any_of(moved, [bar](const UiEvent& event)
                                    { return event.kind == UiEventKind::ValueChanged && event.entity == bar; });
            if (wasMoved)
            {
                const float t = fraction(slider->value, slider->minValue, slider->maxValue);
                changed |= assign(scroll, (fromTop ? 1.0F - t : t) * maximum);
                return;
            }
            const float t = maximum > 0.0F ? scroll / maximum : 0.0F;
            if (setSlider(*slider,
                          slider->minValue + ((fromTop ? 1.0F - t : t) * (slider->maxValue - slider->minValue))))
            {
                registry.patch<UiSlider>(bar);
            }
        };
        syncBar(data.horizontalBar, data.scrollX, limits->maxX, false);
        syncBar(data.verticalBar, data.scrollY, limits->maxY, true); // a vertical bar's top is the content's top
        if (changed)
        {
            registry.patch<UiScrollRect>(entity);
        }
    }
}

void UiInteraction::dragSlider(Scene::Scene& scene, std::span<const UiElement> elements, entt::entity slider, float x,
                               float y, std::vector<UiEvent>& events)
{
    Scene::Scene::Registry& registry = scene.registry();
    UiSlider* data = registry.try_get<UiSlider>(slider);
    const UiElement* element = elementOf(elements, slider);
    if (data == nullptr || element == nullptr)
    {
        return;
    }
    const UiBox& box = element->box;
    float t = 0.0F;
    if (vertical(data->direction))
    {
        // Screen y grows downwards, the value upwards (BottomToTop).
        t = box.height > 0.0F ? (box.y + box.height - y) / box.height : 0.0F;
    }
    else
    {
        t = box.width > 0.0F ? (x - box.x) / box.width : 0.0F;
    }
    t = std::clamp(t, 0.0F, 1.0F);
    if (reversed(data->direction))
    {
        t = 1.0F - t;
    }
    if (setSlider(*data, data->minValue + (t * (data->maxValue - data->minValue))))
    {
        registry.patch<UiSlider>(slider);
        events.push_back(
            {.kind = UiEventKind::ValueChanged, .entity = slider, .value = static_cast<double>(data->value)});
    }
}

void UiInteraction::navigate(Scene::Scene& scene, std::span<const UiElement> elements, int moveX, int moveY,
                             std::vector<UiEvent>& events)
{
    Scene::Scene::Registry& registry = scene.registry();
    // A focused slider takes moves along its own direction as steps.
    if (UiSlider* slider = m_states.focused != entt::null ? registry.try_get<UiSlider>(m_states.focused) : nullptr)
    {
        int along = vertical(slider->direction) ? moveY : moveX;
        if (along != 0)
        {
            if (reversed(slider->direction))
            {
                along = -along;
            }
            if (setSlider(*slider, slider->value + (static_cast<float>(along) * sliderStep(*slider))))
            {
                registry.patch<UiSlider>(m_states.focused);
                events.push_back({.kind = UiEventKind::ValueChanged,
                                  .entity = m_states.focused,
                                  .value = static_cast<double>(slider->value)});
            }
            return;
        }
    }

    // With a list open, the focus moves only among its items.
    const auto candidate = [&](entt::entity entity)
    {
        if (!isInteractable(scene, entity))
        {
            return false;
        }
        if (m_states.openDropdown == entt::null)
        {
            return true;
        }
        const UiDropdownItem* item = registry.try_get<UiDropdownItem>(entity);
        return item != nullptr && item->dropdown == m_states.openDropdown && item->parent != entt::null &&
               !registry.all_of<UiDropdownItem>(item->parent);
    };
    const auto moveFocus = [&](entt::entity to)
    {
        setFocus(scene, to, events);
        scrollIntoView(scene, elements, to);
    };

    const UiElement* from = m_states.focused != entt::null ? elementOf(elements, m_states.focused) : nullptr;
    if (from == nullptr)
    {
        // Nothing focused yet: the first move focuses the first widget, as a game's menu starts on its top entry.
        for (const UiElement& element : elements)
        {
            if (candidate(element.entity))
            {
                moveFocus(element.entity);
                return;
            }
        }
        return;
    }
    // An explicit link wins over the nearest widget that way.
    if (const UiNavigation* links = registry.try_get<UiNavigation>(m_states.focused))
    {
        entt::entity linked = entt::null;
        if (moveX < 0)
        {
            linked = links->left;
        }
        else if (moveX > 0)
        {
            linked = links->right;
        }
        else if (moveY > 0)
        {
            linked = links->up;
        }
        else if (moveY < 0)
        {
            linked = links->down;
        }
        if (linked != entt::null && candidate(linked) && elementOf(elements, linked) != nullptr)
        {
            moveFocus(linked);
            return;
        }
    }
    const auto space = [&registry, &scene](const UiElement& element)
    {
        const bool apart = registry.all_of<UiWorldCanvas>(element.canvas) || canvasLens(scene, element.canvas) != 0.0F;
        return apart ? element.canvas : entt::entity{entt::null};
    };
    // Screen space: x right, y down; the move's up is −y.
    const float dirX = static_cast<float>(moveX);
    const float dirY = static_cast<float>(-moveY);
    const float fromX = from->box.x + (from->box.width * 0.5F);
    const float fromY = from->box.y + (from->box.height * 0.5F);
    entt::entity best = entt::null;
    float bestScore = std::numeric_limits<float>::max();
    for (const UiElement& element : elements)
    {
        // The focus stays on the screen, or on its panel in the world: where the two are side by side here means
        // nothing to the player.
        if (element.entity == m_states.focused || !candidate(element.entity) || space(element) != space(*from))
        {
            continue;
        }
        const float dx = element.box.x + (element.box.width * 0.5F) - fromX;
        const float dy = element.box.y + (element.box.height * 0.5F) - fromY;
        const float length = std::sqrt((dirX * dirX) + (dirY * dirY));
        const float along = ((dx * dirX) + (dy * dirY)) / length;
        if (along <= 0.5F)
        {
            continue; // behind, or level with it
        }
        // Sideways distance counts double, so the widget straight ahead beats a nearer one off to the side.
        const float across = std::abs((dx * dirY) - (dy * dirX)) / length;
        const float score = along + (2.0F * across);
        if (score < bestScore)
        {
            bestScore = score;
            best = element.entity;
        }
    }
    if (best != entt::null)
    {
        moveFocus(best);
    }
}
} // namespace Meow2::GameUi
