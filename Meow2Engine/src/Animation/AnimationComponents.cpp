/// @file
/// @brief Registration of the animation components (AnimationComponents.h).

#include <Meow2/Animation/AnimationComponents.h>
#include <Meow2/Scene/ComponentRegistry.h>

namespace Meow2::Animation
{
void registerAnimationComponents(Scene::ComponentRegistry& registry)
{
    using Scene::component;
    using Scene::field;
    using A = Animator;
    registry.add(component<A>(
        "Animator", 1,
        {Scene::withAssetKind(field<A>("animation", [](A& c) -> auto& { return c.animation; }), "animation"),
         field<A>("playing", [](A& c) -> auto& { return c.playing; }),
         field<A>("loop", [](A& c) -> auto& { return c.loop; }),
         field<A>("speed", [](A& c) -> auto& { return c.speed; }),
         field<A>("time", [](A& c) -> auto& { return c.time; }), field<A>("fade", [](A& c) -> auto& { return c.fade; }),
         field<A>("returnToBlend", [](A& c) -> auto& { return c.returnToBlend; }),
         field<A>("alwaysPosed", [](A& c) -> auto& { return c.alwaysPosed; })}));
    using B = AnimationBlend;
    registry.add(component<B>(
        "AnimationBlend", 1,
        {Scene::withAssetKind(field<B>("animations", [](B& c) -> auto& { return c.animations; }), "animation"),
         field<B>("positions", [](B& c) -> auto& { return c.positions; }),
         field<B>("value", [](B& c) -> auto& { return c.value; }),
         field<B>("smoothing", [](B& c) -> auto& { return c.smoothing; })}));
    using S = SkinnedMesh;
    registry.add(component<S>("SkinnedMesh", 1,
                              {field<S>("root", [](S& c) -> auto& { return c.root; }),
                               field<S>("skin", [](S& c) -> auto& { return c.skin; }),
                               field<S>("weights", [](S& c) -> auto& { return c.weights; })}));
}
} // namespace Meow2::Animation
