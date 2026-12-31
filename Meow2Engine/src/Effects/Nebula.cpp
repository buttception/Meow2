/// @file
/// @brief Registration of the nebula components (Nebula.h).

#include <Meow2/Effects/Nebula.h>

namespace Meow2::Effects
{
void registerNebulaComponents(Scene::ComponentRegistry& registry)
{
    using Scene::component;
    using Scene::field;
    using N = Nebula;
    registry.add(component<N>("Nebula", 1,
                              {field<N>("enabled", [](N& c) -> auto& { return c.enabled; }),
                               field<N>("shape", [](N& c) -> auto& { return c.shape; }),
                               field<N>("size", [](N& c) -> auto& { return c.size; }),
                               field<N>("visibility", [](N& c) -> auto& { return c.visibility; }),
                               field<N>("coverage", [](N& c) -> auto& { return c.coverage; }),
                               field<N>("softness", [](N& c) -> auto& { return c.softness; }),
                               field<N>("puffSize", [](N& c) -> auto& { return c.puffSize; }),
                               field<N>("detail", [](N& c) -> auto& { return c.detail; }),
                               field<N>("seed", [](N& c) -> auto& { return c.seed; }),
                               field<N>("drift", [](N& c) -> auto& { return c.drift; }),
                               field<N>("color", [](N& c) -> auto& { return c.color; }),
                               field<N>("colorDeep", [](N& c) -> auto& { return c.colorDeep; }),
                               field<N>("glow", [](N& c) -> auto& { return c.glow; }),
                               field<N>("glowStrength", [](N& c) -> auto& { return c.glowStrength; }),
                               field<N>("sunlight", [](N& c) -> auto& { return c.sunlight; }),
                               field<N>("anisotropy", [](N& c) -> auto& { return c.anisotropy; }),
                               field<N>("lightning", [](N& c) -> auto& { return c.lightning; }),
                               field<N>("flashesPerMinute", [](N& c) -> auto& { return c.flashesPerMinute; }),
                               field<N>("strikesPerMinute", [](N& c) -> auto& { return c.strikesPerMinute; }),
                               field<N>("strikeStrength", [](N& c) -> auto& { return c.strikeStrength; }),
                               field<N>("lightningLength", [](N& c) -> auto& { return c.lightningLength; }),
                               field<N>("lightningColor", [](N& c) -> auto& { return c.lightningColor; }),
                               field<N>("lightningBrightness", [](N& c) -> auto& { return c.lightningBrightness; })}));
    using T = LightningTarget;
    registry.add(component<T>("LightningTarget", 1,
                              {field<T>("enabled", [](T& c) -> auto& { return c.enabled; }),
                               field<T>("chance", [](T& c) -> auto& { return c.chance; })}));
}
} // namespace Meow2::Effects
