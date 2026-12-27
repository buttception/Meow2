/// @file
/// @brief InputCommands (InputCommands.h).

#include "Editing/InputCommands.h"

#include "Commands/CommandSchema.h"
#include "Project/SceneDocument.h"

#include <Meow2/Platform/Input/InputControls.h>

#include <algorithm>
#include <format>
#include <QJsonArray>
#include <QJsonObject>
#include <string>
#include <utility>

namespace Meow2::Editor
{
using namespace Qt::StringLiterals;

namespace
{
/// @brief An action by name, ignoring case as scripts do; end() when there's none.
std::vector<Input::InputAction>::iterator findAction(std::vector<Input::InputAction>& actions, const QString& name)
{
    return std::ranges::find_if(
        actions, [&name](const Input::InputAction& action)
        { return QString::fromStdString(action.name).compare(name, Qt::CaseInsensitive) == 0; });
}

/// @brief One action as `input.actions` answers it.
QJsonObject actionJson(const Input::InputAction& action)
{
    QJsonArray controls;
    for (const std::string& name : Input::controlNames(action.controls))
    {
        controls.append(QString::fromStdString(name));
    }
    // As the user typed it: 0.2, not the float's 0.20000000298.
    const double deadZone = QString::number(static_cast<double>(action.deadZone), 'g', 6).toDouble();
    return {{u"name"_s, QString::fromStdString(action.name)}, {u"controls"_s, controls}, {u"deadZone"_s, deadZone}};
}
} // namespace

InputCommands::InputCommands(const InputCommandsDeps& deps)
    : m_deps(deps)
{
    const auto add = [this](CommandInfo info, CommandHandler handler)
    {
        const QString name = info.name;
        if (const Result<void> added = m_deps.commands.add(std::move(info), std::move(handler)); !added)
        {
            MEOW2_LOG_ERROR(m_deps.log, "{}", added.error());
            return;
        }
        m_commandNames.push_back(name);
    };
    const auto notPlaying = [this]
    {
        return !m_deps.document.playing();
    };

    add({.name = u"input.actions"_s,
         .description = u"The project's input actions: what scripts ask for by name (input.isDown(\"Fire\")), each "
                        u"with the controls that do it and its dead zone."_s,
         .kind = CommandKind::Query},
        [this](const QJsonObject&) -> Result<CommandOutcome>
        {
            QJsonArray actions;
            for (const Input::InputAction& action : m_deps.document.project().actions)
            {
                actions.append(actionJson(action));
            }
            return CommandOutcome{.result = QJsonObject{{u"actions"_s, actions}}};
        });

    add({.name = u"input.controls"_s,
         .description = u"The name of every control an action can have, or a script can ask for directly: keys, mouse "
                        u"buttons and wheel, gamepad buttons, triggers and stick directions."_s,
         .kind = CommandKind::Query},
        [](const QJsonObject&) -> Result<CommandOutcome>
        {
            QJsonArray names;
            for (const Input::NamedControl& control : Input::namedControls())
            {
                names.append(QString::fromUtf8(control.name));
            }
            return CommandOutcome{.result = QJsonObject{{u"controls"_s, names}}};
        });

    QJsonObject controls = propertySchema(
        u"array"_s, u"The controls that do it, by name (input.controls), e.g. [\"MouseLeft\", \"PadRightTrigger\"]; "
                    u"replaces the ones it has."_s);
    controls.insert(u"items", QJsonObject{{u"type"_s, u"string"_s}});
    QJsonObject deadZone =
        propertySchema(u"number"_s, u"How far a stick or trigger moves before it counts: 0 to 0.9; 0.2 by default."_s);
    deadZone.insert(u"minimum", 0.0);
    deadZone.insert(u"maximum", 0.9);
    add({.name = u"input.setAction"_s,
         .description =
             u"Adds an input action to the project, or changes one: what isn't given stays as it is. Scripts "
             u"ask for it by its name, so a renamed one has to be renamed in them too."_s,
         .parameters = objectSchema(
             {{.name = u"name"_s,
               .schema = propertySchema(u"string"_s, u"Its name: letters, digits and _, not a control's name."_s),
               .required = true},
              {.name = u"controls"_s, .schema = controls},
              {.name = u"deadZone"_s, .schema = deadZone},
              {.name = u"newName"_s, .schema = propertySchema(u"string"_s, u"Renames an existing action."_s)}}),
         .isEnabled = notPlaying},
        [this](const QJsonObject& parameters) -> Result<CommandOutcome>
        {
            const QString name = parameters.value(u"name").toString();
            std::vector<Input::InputAction> actions = m_deps.document.project().actions;
            auto action = findAction(actions, name);
            const bool isNew = action == actions.end();
            if (isNew)
            {
                if (parameters.contains(u"newName"))
                {
                    return fail(ErrorCode::NotFound, std::format("there's no action '{}'", name.toStdString()));
                }
                action = actions.insert(actions.end(), Input::InputAction{.name = name.toStdString()});
            }
            if (parameters.contains(u"newName"))
            {
                action->name = parameters.value(u"newName").toString().toStdString();
            }
            if (parameters.contains(u"controls"))
            {
                std::vector<std::string> names;
                for (const QJsonValue& control : parameters.value(u"controls").toArray())
                {
                    names.push_back(control.toString().toStdString());
                }
                Result<std::vector<Input::InputControl>> parsed = Input::parseControls(names);
                if (!parsed)
                {
                    return Unexpected<Error>{parsed.error()};
                }
                action->controls = std::move(*parsed);
            }
            if (parameters.contains(u"deadZone"))
            {
                action->deadZone = static_cast<float>(parameters.value(u"deadZone").toDouble());
            }
            return change(std::move(actions), (isNew ? u"Add action "_s : u"Change action "_s) + name);
        });

    add({.name = u"input.removeAction"_s,
         .description = u"Removes an input action from the project. Scripts that ask for it get an error then."_s,
         .parameters = objectSchema(
             {{.name = u"name"_s, .schema = propertySchema(u"string"_s, u"The action's name."_s), .required = true}}),
         .isEnabled = notPlaying},
        [this](const QJsonObject& parameters) -> Result<CommandOutcome>
        {
            const QString name = parameters.value(u"name").toString();
            std::vector<Input::InputAction> actions = m_deps.document.project().actions;
            const auto action = findAction(actions, name);
            if (action == actions.end())
            {
                return fail(ErrorCode::NotFound, std::format("there's no action '{}'", name.toStdString()));
            }
            actions.erase(action);
            return change(std::move(actions), u"Remove action "_s + name);
        });

    add({.name = u"input.addDefaultActions"_s,
         .description =
             u"Adds the actions most games need, with keyboard, mouse and gamepad controls: moving, looking, "
             u"Jump, Fire, Aim, Interact and Menu. Those the project has already stay as they are."_s,
         .isEnabled = notPlaying},
        [this](const QJsonObject&) -> Result<CommandOutcome>
        {
            std::vector<Input::InputAction> actions = m_deps.document.project().actions;
            for (Input::InputAction& common : Input::commonActions())
            {
                if (findAction(actions, QString::fromStdString(common.name)) == actions.end())
                {
                    actions.push_back(std::move(common));
                }
            }
            return change(std::move(actions), u"Add common actions"_s);
        });
}

InputCommands::~InputCommands()
{
    for (const QString& name : m_commandNames)
    {
        m_deps.commands.remove(name);
    }
}

Result<CommandOutcome> InputCommands::change(std::vector<Input::InputAction> actions, QString label)
{
    std::vector<Input::InputAction> before = m_deps.document.project().actions;
    if (actions == before)
    {
        return CommandOutcome{};
    }
    if (const Result<void> set = m_deps.document.setInputActions(actions); !set)
    {
        return Unexpected<Error>{set.error()};
    }
    const auto apply = [this](const std::vector<Input::InputAction>& list)
    {
        if (const Result<void> set = m_deps.document.setInputActions(list); !set)
        {
            MEOW2_LOG_ERROR(m_deps.log, "Input actions not written: {}", set.error());
        }
    };
    return CommandOutcome{.undoStep = UndoStep{.label = std::move(label),
                                               .undo = [apply, old = std::move(before)] { apply(old); },
                                               .redo =
                                                   [apply, now = std::move(actions)]
                                               {
                                                   apply(now);
                                               }}};
}
} // namespace Meow2::Editor
