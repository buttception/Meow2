/// @file
/// @brief SceneEditor's game UI commands (`ui.create`, `ui.layout`; SceneEditor.h).

#include "Commands/CommandSchema.h"
#include "Editing/SceneEditor.h"

#include <Meow2/Core/Assert.h>
#include <Meow2/GameUi/UiComponents.h>
#include <Meow2/GameUi/UiLayout.h>
#include <Meow2/Scene/TransformHierarchy.h>

#include <memory>
#include <QJsonArray>
#include <QJsonObject>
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

/// @brief The first root canvas in the scene, or null.
entt::entity anyCanvas(const Scene::Scene& scene)
{
    const Scene::Scene::Registry& registry = scene.registry();
    entt::entity found = entt::null;
    EntityId foundId{};
    for (const auto [entity, canvas] : registry.view<const GameUi::UiCanvas>().each())
    {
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

/// @brief The `kind` parameter: canvas, image, text or rect.
QJsonObject kindSchema()
{
    QJsonObject schema = propertySchema(u"string"_s, u"What to make."_s);
    schema.insert(u"enum", QJsonArray{u"canvas"_s, u"image"_s, u"text"_s, u"rect"_s});
    return schema;
}
} // namespace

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
             u"the canvas's. Change its fields with component.setField (UiRect, UiImage, UiText, ...)."_s,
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
            if (kind != u"canvas" && kind != u"image" && kind != u"text" && kind != u"rect")
            {
                return fail(ErrorCode::InvalidArgument, "kind is canvas, image, text or rect");
            }
            Scene::Scene& scene = m_deps.world.scene();
            Scene::Scene::Registry& registry = scene.registry();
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
                if (kind != u"canvas" && canvasAbove(scene, *found) == entt::null)
                {
                    return fail(ErrorCode::InvalidArgument, "the parent isn't a canvas or under one");
                }
                parent = *found;
            }
            else if (kind != u"canvas")
            {
                parent = anyCanvas(scene);
            }

            // The first entity made: undo destroys it and everything under it.
            entt::entity first = entt::null;
            entt::entity canvas = parent != entt::null ? canvasAbove(scene, parent) : entt::null;
            if (kind == u"canvas" || parent == entt::null)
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
            if (kind != u"canvas")
            {
                const QString defaultName = kind == u"image" ? u"Image"_s : kind == u"text" ? u"Text"_s : u"Rect"_s;
                element = scene.create(parameters.value(u"name").toString(defaultName).toStdString());
                m_deps.world.hierarchy().add(element, {}, parent);
                if (kind == u"text")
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
                }
                if (first == entt::null)
                {
                    first = element;
                }
            }
            m_deps.world.markChanged();
            auto made = std::make_shared<std::vector<EntitySnapshot>>(snapshot(first));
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

    add({.name = u"ui.layout"_s,
         .description = u"The game UI laid out for a screen size: every visible element's rectangle in pixels (x, y "
                        u"from the top-left, y down), its canvas, the canvas's scale and its depth under it, in "
                        u"drawing order."_s,
         .kind = CommandKind::Query,
         .parameters =
             objectSchema({{.name = u"width"_s,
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
            GameUi::layoutUi(scene, static_cast<float>(width), static_cast<float>(height), elements);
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
}
} // namespace Meow2::Editor
