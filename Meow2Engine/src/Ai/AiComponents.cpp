/// @file
/// @brief Registration of the behaviour tree component (AiComponents.h).

#include <Meow2/Ai/AiComponents.h>
#include <Meow2/Scene/ComponentRegistry.h>

namespace Meow2::Ai
{
void registerAiComponents(Scene::ComponentRegistry& registry)
{
    using Scene::component;
    using Scene::field;
    using B = BehaviorTreeComponent;
    registry.add(
        component<B>("BehaviorTree", 1,
                     {Scene::withAssetKind(field<B>("tree", [](B& c) -> auto& { return c.tree; }), "behaviorTree"),
                      field<B>("enabled", [](B& c) -> auto& { return c.enabled; }),
                      field<B>("values", [](B& c) -> auto& { return c.values; })}));
}
} // namespace Meow2::Ai
