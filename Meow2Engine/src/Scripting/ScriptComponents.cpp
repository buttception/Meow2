/// @file
/// @brief The Script component's registration (ScriptComponents.h).

#include <Meow2/Scripting/ScriptComponents.h>

namespace Meow2::Scripting
{
void registerScriptComponents(Scene::ComponentRegistry& registry)
{
    using Scene::component;
    using Scene::field;
    registry.add(
        component<Script>("Script", 1, {field<Script>("scripts", [](Script& c) -> auto& { return c.scripts; })}));
}
} // namespace Meow2::Scripting
