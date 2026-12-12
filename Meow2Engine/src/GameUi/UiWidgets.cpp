/// @file
/// @brief The game UI's widgets at run time (UiWidgets.h).

#include <Meow2/GameUi/UiComponents.h>
#include <Meow2/GameUi/UiDraw.h>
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

/// @brief Sets a float only when it differs, so EnTT's patch signals and the world's revision stay quiet.
bool assign(float& target, float value) noexcept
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

/// @brief A laid-out element's box, or nothing when it isn't on screen this frame.
const UiElement* elementOf(std::span<const UiElement> elements, entt::entity entity)
{
    const auto it =
        std::ranges::find_if(elements, [entity](const UiElement& element) { return element.entity == entity; });
    return it != elements.end() ? &*it : nullptr;
}

/// @brief The interactable widget an element belongs to: itself, or the nearest one above it (a button's label
///        counts as the button). Stops at the canvas.
entt::entity widgetFor(const Scene::Scene& scene, entt::entity entity)
{
    const Scene::Scene::Registry& registry = scene.registry();
    // A depth limit guards against a parent loop in a broken file.
    for (int depth = 0; depth < 256 && registry.valid(entity); ++depth)
    {
        if (isInteractable(scene, entity))
        {
            return entity;
        }
        if (registry.all_of<UiCanvas>(entity))
        {
            break;
        }
        const Scene::Parent* parent = registry.try_get<Scene::Parent>(entity);
        if (parent == nullptr)
        {
            break;
        }
        entity = parent->entity;
    }
    return entt::null;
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
        if (toggle->isOn != (value != 0.0))
        {
            toggle->isOn = value != 0.0;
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
    return false;
}

void applyUiWidgets(Scene::Scene& scene)
{
    Scene::Scene::Registry& registry = scene.registry();
    for (const auto [entity, toggle] : registry.view<const UiToggle>().each())
    {
        UiRect* mark = registry.valid(toggle.checkmark) ? registry.try_get<UiRect>(toggle.checkmark) : nullptr;
        if (mark != nullptr && mark->visible != toggle.isOn)
        {
            mark->visible = toggle.isOn;
            registry.patch<UiRect>(toggle.checkmark);
        }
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
                           const UiNavigationInput& navigation, std::vector<UiEvent>& events, float deltaSeconds)
{
    m_states.flashSeconds = std::max(0.0F, m_states.flashSeconds - deltaSeconds);
    // Widgets that went away, were hidden (not laid out) or turned off since the last frame let go of everything.
    const auto alive = [&](entt::entity entity)
    {
        return entity != entt::null && isInteractable(scene, entity) && elementOf(elements, entity) != nullptr;
    };
    for (entt::entity* state : {&m_states.hovered, &m_states.pressed, &m_states.focused})
    {
        if (!alive(*state))
        {
            *state = entt::null;
        }
    }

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
    const auto isSlider = [&scene](entt::entity widget)
    {
        return widget != entt::null && scene.registry().all_of<UiSlider>(widget);
    };
    for (const UiPointerEdge& edge : edges)
    {
        const entt::entity hit = widgetFor(scene, elementAt(elements, edge.x, edge.y));
        if (edge.down)
        {
            // A press on nothing takes the focus away, as clicking beside a field does in any UI.
            m_states.pressed = hit;
            m_states.focused = hit;
            if (isSlider(hit))
            {
                dragSlider(scene, elements, hit, edge.x, edge.y, events);
            }
            continue;
        }
        if (isSlider(m_states.pressed))
        {
            dragSlider(scene, elements, m_states.pressed, edge.x, edge.y, events); // lets go where it was dropped
        }
        // A click is a press and a release on the same widget; dragging off it and letting go cancels it.
        else if (m_states.pressed != entt::null && m_states.pressed == hit)
        {
            activate(scene, m_states.pressed, events);
        }
        m_states.pressed = entt::null;
    }
    if (pointer.down && isSlider(m_states.pressed))
    {
        dragSlider(scene, elements, m_states.pressed, pointer.x, pointer.y, events); // follows the pointer while held
    }
    else if (!pointer.down)
    {
        m_states.pressed = entt::null; // a release that never reached us (focus lost) lets go too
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
    m_states.focused = widget;
    activate(scene, widget, events);
    return true;
}

void UiInteraction::activate(Scene::Scene& scene, entt::entity widget, std::vector<UiEvent>& events)
{
    Scene::Scene::Registry& registry = scene.registry();
    m_states.flashed = widget;
    const UiColorTint* tint = registry.try_get<UiColorTint>(widget);
    m_states.flashSeconds = tint != nullptr ? std::clamp(tint->fadeDuration, 0.0F, 1.0F) : 0.0F;
    if (registry.all_of<UiButton>(widget))
    {
        events.push_back({.kind = UiEventKind::Click, .entity = widget});
    }
    else if (UiToggle* toggle = registry.try_get<UiToggle>(widget))
    {
        toggle->isOn = !toggle->isOn;
        registry.patch<UiToggle>(widget);
        events.push_back({.kind = UiEventKind::ValueChanged, .entity = widget, .value = toggle->isOn ? 1.0 : 0.0});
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
            const float step = slider->wholeNumbers ? 1.0F : (slider->maxValue - slider->minValue) * 0.1F;
            if (setSlider(*slider, slider->value + (static_cast<float>(along) * step)))
            {
                registry.patch<UiSlider>(m_states.focused);
                events.push_back({.kind = UiEventKind::ValueChanged,
                                  .entity = m_states.focused,
                                  .value = static_cast<double>(slider->value)});
            }
            return;
        }
    }

    const UiElement* from = m_states.focused != entt::null ? elementOf(elements, m_states.focused) : nullptr;
    if (from == nullptr)
    {
        // Nothing focused yet: the first move focuses the first widget, as a game's menu starts on its top entry.
        for (const UiElement& element : elements)
        {
            if (isInteractable(scene, element.entity))
            {
                m_states.focused = element.entity;
                return;
            }
        }
        return;
    }
    // Screen space: x right, y down; the move's up is −y.
    const float dirX = static_cast<float>(moveX);
    const float dirY = static_cast<float>(-moveY);
    const float fromX = from->box.x + (from->box.width * 0.5F);
    const float fromY = from->box.y + (from->box.height * 0.5F);
    entt::entity best = entt::null;
    float bestScore = std::numeric_limits<float>::max();
    for (const UiElement& element : elements)
    {
        if (element.entity == m_states.focused || !isInteractable(scene, element.entity))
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
        m_states.focused = best;
    }
}
} // namespace Meow2::GameUi
