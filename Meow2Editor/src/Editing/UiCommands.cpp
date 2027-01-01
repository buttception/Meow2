/// @file
/// @brief SceneEditor's game UI commands (`ui.create`, `ui.setRect`, `ui.anchorPreset`, `ui.press`, `ui.layout`;

#include "Commands/CommandSchema.h"
#include "Editing/SceneEditor.h"

#include <Meow2/Core/Assert.h>
#include <Meow2/Core/Text/Regex.h>
#include <Meow2/GameUi/UiComponents.h>
#include <Meow2/GameUi/UiLayout.h>
#include <Meow2/GameUi/UiRectEdit.h>
#include <Meow2/GameUi/UiWidgets.h>
#include <Meow2/GameUi/UiWorld.h>
#include <Meow2/Scene/TransformHierarchy.h>

#include <array>
#include <cmath>
#include <format>
#include <memory>
#include <optional>
#include <QJsonArray>
#include <QJsonObject>
#include <QStringList>
#include <string>

namespace Meow2::Editor
{
using namespace Qt::StringLiterals;

namespace
{
/// @brief An entity ID as text.
QString idText(const EntityId id)
{
    return QString::fromStdString(id.uuid().toString());
}

/// @brief The nearest entity with a UiCanvas at or above `entity`, or null.
entt::entity canvasAbove(const Scene::Scene& scene, entt::entity entity)
{
    const Scene::Scene::Registry& registry = scene.registry();
    while (entity != entt::null && registry.valid(entity))
    {
        if (registry.all_of<GameUi::UiCanvas>(entity))
        {
            return entity;
        }
        const auto* parent = registry.try_get<Scene::Parent>(entity);
        entity = parent != nullptr ? parent->entity : entt::null;
    }
    return entt::null;
}

/// @brief The first canvas over the screen in the scene, or null.
entt::entity anyCanvas(const Scene::Scene& scene)
{
    const Scene::Scene::Registry& registry = scene.registry();
    entt::entity found = entt::null;
    EntityId foundId{};
    for (const auto [entity, canvas] : registry.view<const GameUi::UiCanvas>().each())
    {
        if (registry.all_of<GameUi::UiWorldCanvas>(entity))
        {
            continue; // a panel in the world only gets what is put on it by name
        }
        // The lowest ID, so the choice doesn't depend on the registry's order.
        const EntityId id = scene.idOf(entity);
        if (found == entt::null || id < foundId)
        {
            found = entity;
            foundId = id;
        }
    }
    return found;
}

/// @brief The `kind` parameter: what ui.create makes.
QJsonObject kindSchema()
{
    QJsonObject schema = propertySchema(u"string"_s, u"What to make."_s);
    schema.insert(u"enum", QJsonArray{u"canvas"_s, u"image"_s, u"text"_s, u"rect"_s, u"button"_s, u"toggle"_s,
                                      u"slider"_s, u"progressBar"_s, u"inputField"_s, u"scrollView"_s, u"dropdown"_s,
                                      u"arc"_s, u"brackets"_s, u"targetMarker"_s, u"worldCanvas"_s});
    return schema;
}

/// @brief A string parameter with a fixed set of values.
QJsonObject choiceSchema(const QString& description, const QStringList& values)
{
    QJsonObject schema = propertySchema(u"string"_s, description);
    schema.insert(u"enum", QJsonArray::fromStringList(values));
    return schema;
}

/// @brief A UiRect's number fields by name, for `ui.setRect`.
float* rectField(GameUi::UiRect& rect, const QString& name)
{
    const std::array<std::pair<QStringView, float GameUi::UiRect::*>, 10> fields{{
        {u"anchorMinX", &GameUi::UiRect::anchorMinX},
        {u"anchorMinY", &GameUi::UiRect::anchorMinY},
        {u"anchorMaxX", &GameUi::UiRect::anchorMaxX},
        {u"anchorMaxY", &GameUi::UiRect::anchorMaxY},
        {u"pivotX", &GameUi::UiRect::pivotX},
        {u"pivotY", &GameUi::UiRect::pivotY},
        {u"x", &GameUi::UiRect::x},
        {u"y", &GameUi::UiRect::y},
        {u"width", &GameUi::UiRect::width},
        {u"height", &GameUi::UiRect::height},
    }};
    for (const auto& [fieldName, member] : fields)
    {
        if (fieldName == name)
        {
            return &(rect.*member);
        }
    }
    return nullptr;
}

/// @brief `rect` with the number fields in `values` set; an unknown field or a value that isn't a finite number is
///        an error naming `parameter`.
Result<GameUi::UiRect> withRectFields(GameUi::UiRect rect, const QJsonObject& values, const QString& parameter)
{
    for (auto it = values.begin(); it != values.end(); ++it)
    {
        float* field = rectField(rect, it.key());
        if (field == nullptr)
        {
            return fail(ErrorCode::InvalidArgument, std::format("{}: UiRect has no number field '{}'",
                                                                parameter.toStdString(), it.key().toStdString()));
        }
        const double value = it.value().toDouble(std::nan(""));
        if (!it.value().isDouble() || !std::isfinite(value))
        {
            return fail(ErrorCode::InvalidArgument,
                        std::format("{}.{}: expected a number", parameter.toStdString(), it.key().toStdString()));
        }
        *field = static_cast<float>(value);
    }
    return rect;
}
} // namespace

void SceneEditor::makeWidget(entt::entity element, const QString& kind)
{
    using namespace GameUi;
    Scene::Scene& scene = m_deps.world.scene();
    Scene::Scene::Registry& registry = scene.registry();
    // Linear colours: a dark panel, a lighter track, the theme's red for what's filled, near-white for handles.
    constexpr Math::Color c_panel{.r = 0.03F, .g = 0.03F, .b = 0.03F, .a = 1.0F};
    constexpr Math::Color c_track{.r = 0.1F, .g = 0.1F, .b = 0.1F, .a = 1.0F};
    constexpr Math::Color c_accent{.r = 0.75F, .g = 0.02F, .b = 0.02F, .a = 1.0F};
    constexpr Math::Color c_white{.r = 1.0F, .g = 1.0F, .b = 1.0F, .a = 1.0F};
    const auto grey = [](float value, float alpha = 1.0F)
    {
        return Math::Color{.r = value, .g = value, .b = value, .a = alpha};
    };
    // As in Unity: the tinted image is white and the tint's colours are the look, so hover and press are clearly
    // different colours. (A tint multiplies the image: on a dark image, Unity's near-white defaults change nothing
    // that can be seen.)
    const UiColorTint c_buttonTint{.normal = grey(0.06F),
                                   .highlighted = grey(0.16F),
                                   .pressed = c_accent,
                                   .selected = grey(0.11F),
                                   .disabled = grey(0.04F, 0.5F)};
    const UiColorTint c_knobTint{.normal = grey(0.7F),
                                 .highlighted = c_white,
                                 .pressed = c_accent,
                                 .selected = grey(0.85F),
                                 .disabled = grey(0.3F, 0.5F)};
    // A rectangle that fills its parent.
    constexpr UiRect c_fill{
        .anchorMinX = 0.0F, .anchorMinY = 0.0F, .anchorMaxX = 1.0F, .anchorMaxY = 1.0F, .width = 0.0F, .height = 0.0F};
    const auto part = [&](entt::entity parent, const char* name, const UiRect& rect)
    {
        const entt::entity entity = scene.create(name);
        m_deps.world.hierarchy().add(entity, {}, parent);
        registry.emplace<UiRect>(entity, rect);
        return entity;
    };
    const auto label = [&](entt::entity parent, const UiRect& rect, const char* text, UiAlignX alignX)
    {
        const entt::entity entity = part(parent, "Label", rect);
        registry.emplace<UiText>(entity,
                                 UiText{.text = text, .size = 24.0F, .alignX = alignX, .alignY = UiAlignY::Middle});
        return entity;
    };
    if (kind == u"button")
    {
        registry.emplace<UiRect>(element, UiRect{.width = 160.0F, .height = 40.0F});
        registry.emplace<UiImage>(element, UiImage{.color = c_white});
        registry.emplace<UiButton>(element);
        registry.emplace<UiColorTint>(element, c_buttonTint);
        label(element, c_fill, "Button", UiAlignX::Center);
    }
    else if (kind == u"toggle")
    {
        registry.emplace<UiRect>(element, UiRect{.width = 200.0F, .height = 40.0F});
        UiToggle toggle;
        // The box at the left, middle; the checkmark inside it; the label in the rest.
        const entt::entity box = part(
            element, "Background",
            UiRect{.anchorMinX = 0.0F, .anchorMaxX = 0.0F, .pivotX = 0.0F, .x = 4.0F, .width = 32.0F, .height = 32.0F});
        registry.emplace<UiImage>(box, UiImage{.color = c_white});
        toggle.checkmark = part(box, "Checkmark", UiRect{.width = 20.0F, .height = 20.0F, .visible = false});
        registry.emplace<UiImage>(toggle.checkmark, UiImage{.color = c_accent});
        UiRect rest = c_fill;
        rest.x = 22.0F;
        rest.width = -44.0F;
        label(element, rest, "Toggle", UiAlignX::Left);
        registry.emplace<UiToggle>(element, toggle);
        UiColorTint boxTint = c_knobTint;
        boxTint.target = box;
        registry.emplace<UiColorTint>(element, boxTint);
    }
    else if (kind == u"slider")
    {
        registry.emplace<UiRect>(element, UiRect{.width = 300.0F, .height = 20.0F});
        UiSlider slider{.value = 0.5F};
        registry.emplace<UiImage>(part(element, "Background", c_fill), UiImage{.color = c_track});
        UiRect fill = c_fill;
        fill.anchorMaxX = 0.5F;
        slider.fill = part(element, "Fill", fill);
        registry.emplace<UiImage>(slider.fill, UiImage{.color = c_accent});
        // The handle stands 5 units above and below the track.
        slider.handle =
            part(element, "Handle", UiRect{.anchorMinY = 0.0F, .anchorMaxY = 1.0F, .width = 20.0F, .height = 10.0F});
        registry.emplace<UiImage>(slider.handle, UiImage{.color = c_white});
        registry.emplace<UiSlider>(element, slider);
        UiColorTint handleTint = c_knobTint;
        handleTint.target = slider.handle;
        registry.emplace<UiColorTint>(element, handleTint);
    }
    else if (kind == u"inputField")
    {
        registry.emplace<UiRect>(element, UiRect{.width = 300.0F, .height = 40.0F});
        registry.emplace<UiImage>(element, UiImage{.color = c_white});
        registry.emplace<UiColorTint>(element, c_buttonTint);
        // Text and placeholder fill it, 10 units in from each side.
        UiRect inside = c_fill;
        inside.width = -20.0F;
        inside.height = -8.0F;
        UiInputField field;
        field.placeholder = label(element, inside, "Enter text...", UiAlignX::Left);
        registry.get<UiText>(field.placeholder).color = grey(0.45F);
        registry.get<Scene::NameComponent>(field.placeholder).name = "Placeholder";
        field.textElement = label(element, inside, "", UiAlignX::Left);
        registry.get<UiText>(field.textElement).richText = false;
        registry.get<Scene::NameComponent>(field.textElement).name = "Text";
        field.selectionColor = Math::Color{.r = 0.75F, .g = 0.02F, .b = 0.02F, .a = 0.5F};
        registry.emplace<UiInputField>(element, field);
    }
    else if (kind == u"scrollView")
    {
        // A masked panel whose content (a column of children) scrolls up and down, with a bar on its right.
        registry.emplace<UiRect>(element, UiRect{.width = 300.0F, .height = 200.0F});
        registry.emplace<UiImage>(element, UiImage{.color = c_panel});
        registry.emplace<UiMask>(element);
        UiScrollRect scroll;
        scroll.content = part(element, "Content",
                              UiRect{.anchorMinX = 0.0F,
                                     .anchorMinY = 1.0F,
                                     .anchorMaxX = 1.0F,
                                     .anchorMaxY = 1.0F,
                                     .pivotY = 1.0F,
                                     .x = -7.0F,
                                     .width = -14.0F,
                                     .height = 400.0F});
        registry.emplace<UiLayoutGroup>(scroll.content, UiLayoutGroup{.kind = UiLayoutKind::Vertical,
                                                                      .paddingLeft = 8.0F,
                                                                      .paddingRight = 8.0F,
                                                                      .paddingTop = 8.0F,
                                                                      .paddingBottom = 8.0F,
                                                                      .spacing = 8.0F});
        UiSlider bar{.value = 1.0F, .direction = UiDirection::BottomToTop};
        const entt::entity barEntity = part(element, "Scrollbar",
                                            UiRect{.anchorMinX = 1.0F,
                                                   .anchorMinY = 0.0F,
                                                   .anchorMaxX = 1.0F,
                                                   .anchorMaxY = 1.0F,
                                                   .pivotX = 1.0F,
                                                   .width = 12.0F,
                                                   .height = 0.0F});
        registry.emplace<UiImage>(barEntity, UiImage{.color = c_track});
        bar.handle =
            part(barEntity, "Handle", UiRect{.anchorMinX = 0.0F, .anchorMaxX = 1.0F, .width = 0.0F, .height = 40.0F});
        registry.emplace<UiImage>(bar.handle, UiImage{.color = c_white});
        registry.emplace<UiSlider>(barEntity, bar);
        UiColorTint handleTint = c_knobTint;
        handleTint.target = bar.handle;
        registry.emplace<UiColorTint>(barEntity, handleTint);
        scroll.verticalBar = barEntity;
        registry.emplace<UiScrollRect>(element, scroll);
    }
    else if (kind == u"dropdown")
    {
        registry.emplace<UiRect>(element, UiRect{.width = 300.0F, .height = 40.0F});
        registry.emplace<UiImage>(element, UiImage{.color = c_white});
        registry.emplace<UiColorTint>(element, c_buttonTint);
        UiRect captionRect = c_fill;
        captionRect.x = -10.0F;
        captionRect.width = -60.0F;
        UiDropdown dropdown{.options = {"Option A", "Option B", "Option C"}};
        dropdown.caption = label(element, captionRect, "Option A", UiAlignX::Left);
        registry.get<Scene::NameComponent>(dropdown.caption).name = "Caption";
        UiRect arrowRect = c_fill;
        arrowRect.anchorMinX = 1.0F;
        arrowRect.pivotX = 1.0F;
        arrowRect.x = -10.0F;
        arrowRect.width = 20.0F;
        registry.get<Scene::NameComponent>(label(element, arrowRect, "v", UiAlignX::Center)).name = "Arrow";
        // The list hangs under the drop-down, hidden until it opens; its items are copies of the hidden template.
        UiRect listRect{.anchorMinX = 0.0F,
                        .anchorMinY = 0.0F,
                        .anchorMaxX = 1.0F,
                        .anchorMaxY = 0.0F,
                        .pivotY = 1.0F,
                        .width = 0.0F,
                        .height = 0.0F,
                        .order = 100,
                        .visible = false};
        dropdown.list = part(element, "List", listRect);
        registry.emplace<UiImage>(dropdown.list, UiImage{.color = c_panel});
        UiRect itemRect{.anchorMinX = 0.0F,
                        .anchorMinY = 1.0F,
                        .anchorMaxX = 1.0F,
                        .anchorMaxY = 1.0F,
                        .pivotY = 1.0F,
                        .width = 0.0F,
                        .height = 36.0F,
                        .visible = false};
        dropdown.itemTemplate = part(dropdown.list, "Item", itemRect);
        registry.emplace<UiImage>(dropdown.itemTemplate, UiImage{.color = c_white});
        registry.emplace<UiColorTint>(dropdown.itemTemplate, c_buttonTint);
        UiRect itemLabel = c_fill;
        itemLabel.width = -20.0F;
        label(dropdown.itemTemplate, itemLabel, "Option", UiAlignX::Left);
        registry.emplace<UiDropdown>(element, dropdown);
    }
    else if (kind == u"targetMarker")
    {
        // Brackets around the target and, at the screen's edge, a short arc pointing to it.
        registry.emplace<UiRect>(element, UiRect{.width = 120.0F, .height = 120.0F});
        UiFollow follow{.fit = true, .stayOnScreen = true};
        follow.frame = part(element, "Frame", c_fill);
        registry.emplace<UiBrackets>(follow.frame, UiBrackets{.color = c_accent});
        follow.pointer = part(element, "Pointer", UiRect{.width = 64.0F, .height = 64.0F});
        registry.emplace<UiArc>(follow.pointer,
                                UiArc{.color = c_accent, .startAngle = -30.0F, .sweep = 60.0F, .thickness = 8.0F});
        registry.emplace<UiFollow>(element, follow);
    }
    else // progressBar
    {
        registry.emplace<UiRect>(element, UiRect{.width = 300.0F, .height = 20.0F});
        UiProgressBar bar{.value = 0.5F};
        registry.emplace<UiImage>(part(element, "Background", c_fill), UiImage{.color = c_panel});
        UiRect fill = c_fill;
        fill.anchorMaxX = 0.5F;
        bar.fill = part(element, "Fill", fill);
        registry.emplace<UiImage>(bar.fill, UiImage{.color = c_accent});
        registry.emplace<UiProgressBar>(element, bar);
    }
}

void SceneEditor::registerUiCommands()
{
    const auto add = [this](CommandInfo info, CommandHandler handler)
    {
        m_commandNames.push_back(info.name);
        [[maybe_unused]] const Result<void> added = m_deps.commands.add(std::move(info), std::move(handler));
        MEOW2_ASSERT(added, "UI commands are registered once, by the one scene editor");
    };

    add({.name = u"ui.create"_s,
         .description =
             u"Creates a game UI element: a canvas (the screen, scaled from a reference resolution), an image (a "
             u"texture or a solid colour), a text, or an empty rectangle (for layout groups). An element goes under "
             u"`parent`, or the scene's first canvas; a canvas is made first when there's none. Returns its ID and "
             u"the canvas's. Widgets come with their parts: a button with a label, a toggle with a box, a checkmark "
             u"and a "
             u"label, a slider with a background, a fill and a handle, a progress bar with a background and a fill, an "
             u"input "
             u"field with a text and a placeholder, a scroll view with a masked content column and a scrollbar, a "
             u"drop-down with a caption and a hidden list holding the item template. "
             u"worldCanvas is a canvas that stands in the world as a panel (UiWorldCanvas: metres, curve, facing); "
             u"name it as `parent` to put elements on it. arc is a ring or part of one (a gauge), brackets mark the "
             u"corners of their rectangle, and targetMarker follows an entity on the screen (set UiFollow.target). "
             u"Change fields with component.setField (UiRect, UiImage, UiText, UiSlider, ...)."_s,
         .parameters = objectSchema(
             {{.name = u"kind"_s, .schema = kindSchema(), .required = true},
              {.name = u"name"_s, .schema = propertySchema(u"string"_s, u"Its name."_s), .required = false},
              {.name = u"parent"_s,
               .schema = propertySchema(u"string"_s, u"The parent's ID (a canvas or an element under one)."_s),
               .required = false},
              {.name = u"text"_s,
               .schema = propertySchema(u"string"_s, u"A text element's text (default \"New Text\")."_s),
               .required = false}})},
        [this](const QJsonObject& parameters) -> Result<CommandOutcome>
        {
            const QString kind = parameters.value(u"kind").toString();
            if (!kindSchema().value(u"enum").toArray().contains(kind))
            {
                return fail(ErrorCode::InvalidArgument,
                            "kind is canvas, image, text, rect, button, toggle, slider, progressBar, inputField, "
                            "scrollView, dropdown, arc, brackets, targetMarker or worldCanvas");
            }
            Scene::Scene& scene = m_deps.world.scene();
            Scene::Scene::Registry& registry = scene.registry();
            const bool worldCanvas = kind == u"worldCanvas";
            const bool isCanvas = kind == u"canvas" || worldCanvas;
            entt::entity parent = entt::null;
            if (!parameters.value(u"parent").toString().isEmpty())
            {
                Result<entt::entity> found = entityParameter(parameters, u"parent"_s);
                if (!found)
                {
                    return Unexpected<Error>{found.error()};
                }
                if (!registry.all_of<Scene::LocalTransform>(*found))
                {
                    return fail(ErrorCode::InvalidArgument, "the parent has no transform");
                }
                const entt::entity above = canvasAbove(scene, *found);
                if (!isCanvas && above == entt::null)
                {
                    return fail(ErrorCode::InvalidArgument, "the parent isn't a canvas or under one");
                }
                if (worldCanvas && above != entt::null)
                {
                    return fail(ErrorCode::InvalidArgument, "a canvas in the world can't be inside another canvas");
                }
                if (kind == u"targetMarker" && registry.all_of<GameUi::UiWorldCanvas>(GameUi::canvasOf(scene, *found)))
                {
                    return fail(ErrorCode::InvalidArgument,
                                "a target marker goes on a canvas over the screen, not on one in the world");
                }
                parent = *found;
            }
            else if (!isCanvas)
            {
                parent = anyCanvas(scene);
            }

            // The first entity made: undo destroys it and everything under it.
            entt::entity first = entt::null;
            entt::entity canvas = parent != entt::null ? canvasAbove(scene, parent) : entt::null;
            if (worldCanvas)
            {
                // A panel in front of wherever it's put: its size is in metres, so it has no rectangle of its own.
                canvas = scene.create(parameters.value(u"name").toString(u"World canvas"_s).toStdString());
                m_deps.world.hierarchy().add(canvas, {}, parent);
                registry.emplace<GameUi::UiCanvas>(canvas);
                registry.emplace<GameUi::UiWorldCanvas>(canvas);
                first = canvas;
            }
            else if (kind == u"canvas" || parent == entt::null)
            {
                // A canvas fills its parent (the screen): its rectangle stretched to every edge.
                const std::string name =
                    kind == u"canvas" ? parameters.value(u"name").toString(u"Canvas"_s).toStdString() : "Canvas";
                canvas = scene.create(name);
                m_deps.world.hierarchy().add(canvas, {}, parent);
                registry.emplace<GameUi::UiCanvas>(canvas);
                registry.emplace<GameUi::UiRect>(canvas, GameUi::UiRect{.anchorMinX = 0.0F,
                                                                        .anchorMinY = 0.0F,
                                                                        .anchorMaxX = 1.0F,
                                                                        .anchorMaxY = 1.0F,
                                                                        .width = 0.0F,
                                                                        .height = 0.0F});
                first = canvas;
                parent = canvas;
            }
            entt::entity element = canvas;
            if (!isCanvas)
            {
                QString defaultName = kind == u"targetMarker" ? u"target marker"_s : kind;
                defaultName[0] = defaultName[0].toUpper();
                element = scene.create(parameters.value(u"name").toString(defaultName).toStdString());
                m_deps.world.hierarchy().add(element, {}, parent);
                if (kind == u"button" || kind == u"toggle" || kind == u"slider" || kind == u"progressBar" ||
                    kind == u"inputField" || kind == u"scrollView" || kind == u"dropdown" || kind == u"targetMarker")
                {
                    makeWidget(element, kind);
                }
                else if (kind == u"text")
                {
                    registry.emplace<GameUi::UiRect>(element, GameUi::UiRect{.width = 400.0F, .height = 80.0F});
                    registry.emplace<GameUi::UiText>(
                        element,
                        GameUi::UiText{.text = parameters.value(u"text").toString(u"New Text"_s).toStdString()});
                }
                else
                {
                    registry.emplace<GameUi::UiRect>(element, GameUi::UiRect{});
                    if (kind == u"image")
                    {
                        registry.emplace<GameUi::UiImage>(element);
                    }
                    else if (kind == u"arc")
                    {
                        registry.emplace<GameUi::UiArc>(element);
                    }
                    else if (kind == u"brackets")
                    {
                        registry.emplace<GameUi::UiBrackets>(element);
                    }
                }
                if (first == entt::null)
                {
                    first = element;
                }
            }
            m_deps.world.markChanged();
            auto made = std::make_shared<std::vector<Scene::EntityRecord>>(snapshot(first));
            const QString label = u"Create UI "_s + kind;
            return CommandOutcome{.result = QJsonObject{{u"id"_s, idText(scene.idOf(element))},
                                                        {u"canvas"_s, idText(scene.idOf(canvas))}},
                                  .undoStep = UndoStep{.label = label,
                                                       .undo = [this, made] { destroyAll(*made); },
                                                       .redo =
                                                           [this, made]
                                                       {
                                                           restore(*made);
                                                       }}};
        });

    add({.name = u"ui.press"_s,
         .description = u"While playing: presses a game UI button or toggle as a click or Enter would (it takes the "
                        u"focus); its scripts' onClick (a button) or onValueChanged (a toggle) run in the next frame. "
                        u"Set a slider with component.setField instead."_s,
         .parameters = objectSchema({{.name = u"id"_s,
                                      .schema = propertySchema(u"string"_s, u"The button's or toggle's ID."_s),
                                      .required = true}}),
         .isEnabled =
             [this]
         {
             return m_deps.world.playing();
         }},
        [this](const QJsonObject& parameters) -> Result<CommandOutcome>
        {
            if (!m_deps.world.playing())
            {
                return fail(ErrorCode::InvalidArgument, "not playing");
            }
            Result<entt::entity> entity = entityParameter(parameters, u"id"_s);
            if (!entity)
            {
                return Unexpected<Error>{entity.error()};
            }
            if (!m_deps.world.pressUi(*entity))
            {
                return fail(ErrorCode::InvalidArgument, "not an interactable UiButton or UiToggle");
            }
            QJsonObject result{{u"pressed"_s, true}};
            if (const std::optional<double> value = GameUi::widgetValue(m_deps.world.scene(), *entity))
            {
                result.insert(u"value"_s, *value);
            }
            return CommandOutcome{.result = result}; // the game's state: nothing to undo (Stop puts it back)
        });

    add({.name = u"regex.test"_s,
         .description =
             u"Tries one of the engine's regular expressions (the ones UiInputField's characterPattern and "
             u"validPattern and scripts' regex module use: linear time, no backreferences) on a text: whether it "
             u"matches the whole text and anywhere in it, the first match's groups, every match, and the text with "
             u"matches replaced when `replacement` is given. A pattern that doesn't compile is an error saying where."_s,
         .kind = CommandKind::Query,
         .parameters = objectSchema(
             {{.name = u"pattern"_s, .schema = propertySchema(u"string"_s, u"The pattern."_s), .required = true},
              {.name = u"text"_s, .schema = propertySchema(u"string"_s, u"The text to try it on."_s), .required = true},
              {.name = u"flags"_s,
               .schema =
                   propertySchema(u"string"_s, u"Any of i (ignore case), m (multiline), s (dot matches newlines)."_s),
               .required = false},
              {.name = u"replacement"_s,
               .schema =
                   propertySchema(u"string"_s, u"A replacement: $0 the match, $1 a group, ${name} a named group."_s),
               .required = false}})},
        [](const QJsonObject& parameters) -> Result<CommandOutcome>
        {
            Text::RegexOptions options;
            for (const QChar flag : parameters.value(u"flags").toString())
            {
                if (flag == u'i')
                {
                    options.ignoreCase = true;
                }
                else if (flag == u'm')
                {
                    options.multiline = true;
                }
                else if (flag == u's')
                {
                    options.dotAll = true;
                }
                else
                {
                    return fail(ErrorCode::InvalidArgument, "flags: use i, m or s");
                }
            }
            const Result<Text::Regex> regex =
                Text::Regex::compile(parameters.value(u"pattern").toString().toStdString(), options);
            if (!regex)
            {
                return Unexpected<Error>{regex.error()};
            }
            const std::string text = parameters.value(u"text").toString().toStdString();
            QJsonArray groups;
            if (const std::optional<Text::RegexMatch> first = regex->search(text))
            {
                for (std::size_t i = 0; i < first->groupCount(); ++i)
                {
                    groups.append(first->groupSpan(i).matched()
                                      ? QJsonValue{QString::fromStdString(std::string{first->group(i)})}
                                      : QJsonValue{});
                }
            }
            QJsonArray all;
            for (const Text::RegexMatch& match : regex->findAll(text, 1000))
            {
                all.append(QString::fromStdString(std::string{match.text()}));
            }
            QJsonObject result{{u"matchesWhole"_s, regex->matchWhole(text).has_value()},
                               {u"found"_s, !groups.isEmpty()},
                               {u"groups"_s, groups},
                               {u"all"_s, all}};
            if (parameters.contains(u"replacement"))
            {
                result.insert(u"replaced"_s, QString::fromStdString(regex->replace(
                                                 text, parameters.value(u"replacement").toString().toStdString())));
            }
            return CommandOutcome{.result = result};
        });

    add({.name = u"ui.layout"_s,
         .description = u"The game UI laid out for a screen size: every visible element's rectangle in pixels (x, y "
                        u"from the top-left, y down), its canvas, the canvas's scale and its depth under it, in "
                        u"drawing order."_s,
         .kind = CommandKind::Query,
         .parameters =
             objectSchema({{.name = u"canvas"_s,
                            .schema = propertySchema(u"string"_s, u"The ID of a canvas in the world: laid out on its "
                                                                  u"own page, in its units, instead of the screen's "
                                                                  u"canvases."_s),
                            .required = false},
                           {.name = u"width"_s,
                            .schema = propertySchema(u"number"_s, u"The screen's width in pixels (default 1920)."_s),
                            .required = false},
                           {.name = u"height"_s,
                            .schema = propertySchema(u"number"_s, u"The screen's height in pixels (default 1080)."_s),
                            .required = false}})},
        [this](const QJsonObject& parameters) -> Result<CommandOutcome>
        {
            const double width = parameters.value(u"width").toDouble(1920.0);
            const double height = parameters.value(u"height").toDouble(1080.0);
            if (!(width >= 1.0 && height >= 1.0 && width <= 65536.0 && height <= 65536.0))
            {
                return fail(ErrorCode::InvalidArgument, "width and height are 1 to 65536 pixels");
            }
            const Scene::Scene& scene = m_deps.world.scene();
            std::vector<GameUi::UiElement> elements;
            if (!parameters.value(u"canvas").toString().isEmpty())
            {
                const Result<entt::entity> canvas = entityParameter(parameters, u"canvas"_s);
                if (!canvas)
                {
                    return Unexpected<Error>{canvas.error()};
                }
                const std::optional<GameUi::UiPanel> panel = GameUi::worldPanel(scene, *canvas);
                if (!panel)
                {
                    return fail(ErrorCode::InvalidArgument, "canvas: the entity isn't a canvas in the world");
                }
                const Math::Vec2 page = GameUi::panelPage(*panel);
                GameUi::layoutCanvas(scene, *canvas, page.x, page.y, 1.0F, elements);
            }
            else
            {
                GameUi::layoutUi(scene, static_cast<float>(width), static_cast<float>(height), elements);
            }
            QJsonArray list;
            for (const GameUi::UiElement& element : elements)
            {
                const auto* name = scene.registry().try_get<Scene::NameComponent>(element.entity);
                list.append(QJsonObject{{u"id"_s, idText(scene.idOf(element.entity))},
                                        {u"name"_s, name != nullptr ? QString::fromStdString(name->name) : QString{}},
                                        {u"canvas"_s, idText(scene.idOf(element.canvas))},
                                        {u"x"_s, static_cast<double>(element.box.x)},
                                        {u"y"_s, static_cast<double>(element.box.y)},
                                        {u"width"_s, static_cast<double>(element.box.width)},
                                        {u"height"_s, static_cast<double>(element.box.height)},
                                        {u"scale"_s, static_cast<double>(element.scale)},
                                        {u"depth"_s, static_cast<qint64>(element.depth)}});
            }
            return CommandOutcome{.result = QJsonObject{{u"elements"_s, list}}, .undoStep = std::nullopt};
        });

    // Writes a whole UiRect to an element by ID (undo and redo find it again after it was deleted and restored).
    const auto setRect = [this](EntityId id, const GameUi::UiRect& rect, bool announce)
    {
        const entt::entity entity = find(id);
        if (entity == entt::null || !m_deps.world.scene().registry().all_of<GameUi::UiRect>(entity))
        {
            return;
        }
        m_deps.world.scene().registry().replace<GameUi::UiRect>(entity, rect);
        if (announce)
        {
            m_deps.world.markChanged(); // the docks rebuild; not while dragging (see component.setField)
        }
    };
    const auto rectStep =
        [setRect](EntityId id, const GameUi::UiRect& before, const GameUi::UiRect& after, const QString& label)
    {
        return UndoStep{.label = label,
                        .undo = [setRect, id, before] { setRect(id, before, true); },
                        .redo =
                            [setRect, id, after]
                        {
                            setRect(id, after, true);
                        }};
    };

    add({.name = u"ui.setRect"_s,
         .description =
             u"Sets several fields of an element's UiRect at once, as one undo step (the Rect tool's command): any of "
             u"anchorMinX, anchorMinY, anchorMaxX, anchorMaxY, pivotX, pivotY, x, y, width, height in `rect`. "
             u"preview: apply without recording an undo step (while dragging). from: the fields undo goes back to "
             u"(where a drag began); by default the ones before this call."_s,
         .parameters = objectSchema(
             {{.name = u"id"_s, .schema = propertySchema(u"string"_s, u"The element's ID."_s), .required = true},
              {.name = u"rect"_s,
               .schema = propertySchema(u"object"_s, u"The fields to set, by name."_s),
               .required = true},
              {.name = u"preview"_s, .schema = propertySchema(u"boolean"_s, u"Apply without an undo step."_s)},
              {.name = u"from"_s, .schema = propertySchema(u"object"_s, u"What undo restores, shaped as rect."_s)}})},
        [this, setRect, rectStep](const QJsonObject& parameters) -> Result<CommandOutcome>
        {
            Result<entt::entity> entity = entityParameter(parameters, u"id"_s);
            if (!entity)
            {
                return Unexpected<Error>{entity.error()};
            }
            Scene::Scene& scene = m_deps.world.scene();
            const auto* current = scene.registry().try_get<GameUi::UiRect>(*entity);
            if (current == nullptr)
            {
                return fail(ErrorCode::NotFound, "the entity has no UiRect");
            }
            Result<GameUi::UiRect> after = withRectFields(*current, parameters.value(u"rect").toObject(), u"rect"_s);
            if (!after)
            {
                return Unexpected<Error>{after.error()};
            }
            GameUi::UiRect before = *current;
            if (parameters.contains(u"from"))
            {
                Result<GameUi::UiRect> from = withRectFields(*current, parameters.value(u"from").toObject(), u"from"_s);
                if (!from)
                {
                    return Unexpected<Error>{from.error()};
                }
                before = *from;
            }
            const bool preview = parameters.value(u"preview").toBool();
            setRect(scene.idOf(*entity), *after, !preview);
            if (preview)
            {
                return CommandOutcome{};
            }
            return CommandOutcome{.result = {},
                                  .undoStep = rectStep(scene.idOf(*entity), before, *after, u"Edit rect"_s)};
        });

    add({.name = u"ui.anchorPreset"_s,
         .description =
             u"Sets an element's anchors from a preset, as Unity's anchor grid: x left, center, right or stretch; y "
             u"top, middle, bottom or stretch. The element stays where it is on screen, unless position is true: then "
             u"it moves to the anchors (and fills the parent along a stretched axis). pivot true moves the pivot to "
             u"the preset's point too. Laid out at the size the UI view shows (the game view's)."_s,
         .parameters = objectSchema(
             {{.name = u"id"_s, .schema = propertySchema(u"string"_s, u"The element's ID."_s), .required = true},
              {.name = u"x"_s,
               .schema = choiceSchema(u"The column."_s, {u"left"_s, u"center"_s, u"right"_s, u"stretch"_s}),
               .required = true},
              {.name = u"y"_s,
               .schema = choiceSchema(u"The row."_s, {u"top"_s, u"middle"_s, u"bottom"_s, u"stretch"_s}),
               .required = true},
              {.name = u"pivot"_s, .schema = propertySchema(u"boolean"_s, u"Also move the pivot (Shift)."_s)},
              {.name = u"position"_s,
               .schema = propertySchema(u"boolean"_s, u"Also move the element to the anchors (Alt)."_s)}})},
        [this, setRect, rectStep](const QJsonObject& parameters) -> Result<CommandOutcome>
        {
            Result<entt::entity> entity = entityParameter(parameters, u"id"_s);
            if (!entity)
            {
                return Unexpected<Error>{entity.error()};
            }
            const std::optional<GameUi::UiAnchorX> column =
                GameUi::anchorXFromName(parameters.value(u"x").toString().toStdString());
            const std::optional<GameUi::UiAnchorY> row =
                GameUi::anchorYFromName(parameters.value(u"y").toString().toStdString());
            if (!column || !row)
            {
                return fail(ErrorCode::InvalidArgument,
                            "x is left, center, right or stretch; y is top, middle, bottom or stretch");
            }
            Scene::Scene& scene = m_deps.world.scene();
            const auto* current = scene.registry().try_get<GameUi::UiRect>(*entity);
            if (current == nullptr || scene.registry().all_of<GameUi::UiCanvas>(*entity))
            {
                return fail(ErrorCode::InvalidArgument, "the entity isn't a UI element (a canvas has no anchors)");
            }
            std::vector<GameUi::UiElement> elements;
            auto [width, height] = m_uiScreen;
            if (const std::optional<GameUi::UiPanel> panel =
                    GameUi::worldPanel(scene, GameUi::canvasOf(scene, *entity)))
            {
                const Math::Vec2 page = GameUi::panelPage(*panel);
                width = page.x;
                height = page.y;
                GameUi::layoutCanvas(scene, panel->canvas, width, height, 1.0F, elements);
            }
            else
            {
                GameUi::layoutUi(scene, width, height, elements);
            }
            const std::optional<GameUi::UiParentInfo> parent = GameUi::uiParentOf(scene, elements, *entity, height);
            if (!parent)
            {
                return fail(ErrorCode::InvalidArgument, "the element isn't laid out (hidden, or not under a canvas)");
            }
            const GameUi::UiRect before = *current;
            const GameUi::UiRect after =
                GameUi::applyAnchorPreset(before, *column, *row, parent->rect, parameters.value(u"pivot").toBool(),
                                          parameters.value(u"position").toBool());
            setRect(scene.idOf(*entity), after, true);
            return CommandOutcome{.result = {},
                                  .undoStep = rectStep(scene.idOf(*entity), before, after, u"Anchor preset"_s)};
        });
}
} // namespace Meow2::Editor
