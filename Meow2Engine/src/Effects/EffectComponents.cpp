/// @file
/// @brief Registration of the effect components (EffectComponents.h).

#include <Meow2/Effects/ComputeScene.h>
#include <Meow2/Effects/EffectComponents.h>
#include <Meow2/Effects/Nebula.h>

namespace Meow2::Effects
{
void registerEffectComponents(Scene::ComponentRegistry& registry)
{
    using Scene::component;
    using Scene::field;
    using P = ParticleEmitter;
    registry.add(
        component<P>("ParticleEmitter", 1,
                     {field<P>("playing", [](P& c) -> auto& { return c.playing; }),
                      field<P>("loop", [](P& c) -> auto& { return c.loop; }),
                      field<P>("duration", [](P& c) -> auto& { return c.duration; }),
                      field<P>("rate", [](P& c) -> auto& { return c.rate; }),
                      field<P>("ratePerMetre", [](P& c) -> auto& { return c.ratePerMetre; }),
                      field<P>("burst", [](P& c) -> auto& { return c.burst; }),
                      field<P>("maxParticles", [](P& c) -> auto& { return c.maxParticles; }),
                      field<P>("shape", [](P& c) -> auto& { return c.shape; }),
                      field<P>("radius", [](P& c) -> auto& { return c.radius; }),
                      field<P>("coneAngle", [](P& c) -> auto& { return c.coneAngle; }),
                      field<P>("boxSize", [](P& c) -> auto& { return c.boxSize; }),
                      field<P>("lifetimeMin", [](P& c) -> auto& { return c.lifetimeMin; }),
                      field<P>("lifetimeMax", [](P& c) -> auto& { return c.lifetimeMax; }),
                      field<P>("speedMin", [](P& c) -> auto& { return c.speedMin; }),
                      field<P>("speedMax", [](P& c) -> auto& { return c.speedMax; }),
                      field<P>("inheritVelocity", [](P& c) -> auto& { return c.inheritVelocity; }),
                      field<P>("gravity", [](P& c) -> auto& { return c.gravity; }),
                      field<P>("drag", [](P& c) -> auto& { return c.drag; }),
                      field<P>("turbulence", [](P& c) -> auto& { return c.turbulence; }),
                      field<P>("turbulenceSize", [](P& c) -> auto& { return c.turbulenceSize; }),
                      field<P>("sizeStart", [](P& c) -> auto& { return c.sizeStart; }),
                      field<P>("sizeEnd", [](P& c) -> auto& { return c.sizeEnd; }),
                      field<P>("sizeVariation", [](P& c) -> auto& { return c.sizeVariation; }),
                      field<P>("colorStart", [](P& c) -> auto& { return c.colorStart; }),
                      field<P>("colorEnd", [](P& c) -> auto& { return c.colorEnd; }),
                      field<P>("brightness", [](P& c) -> auto& { return c.brightness; }),
                      field<P>("fadeIn", [](P& c) -> auto& { return c.fadeIn; }),
                      field<P>("spin", [](P& c) -> auto& { return c.spin; }),
                      field<P>("stretch", [](P& c) -> auto& { return c.stretch; }),
                      field<P>("worldSpace", [](P& c) -> auto& { return c.worldSpace; }),
                      Scene::withAssetKind(field<P>("texture", [](P& c) -> auto& { return c.texture; }), "texture"),
                      field<P>("cloudiness", [](P& c) -> auto& { return c.cloudiness; }),
                      field<P>("columns", [](P& c) -> auto& { return c.columns; }),
                      field<P>("rows", [](P& c) -> auto& { return c.rows; }),
                      field<P>("blend", [](P& c) -> auto& { return c.blend; }),
                      field<P>("softness", [](P& c) -> auto& { return c.softness; }),
                      field<P>("destroyWhenDone", [](P& c) -> auto& { return c.destroyWhenDone; })}));
    using T = Trail;
    registry.add(
        component<T>("Trail", 1,
                     {field<T>("emitting", [](T& c) -> auto& { return c.emitting; }),
                      field<T>("duration", [](T& c) -> auto& { return c.duration; }),
                      field<T>("widthStart", [](T& c) -> auto& { return c.widthStart; }),
                      field<T>("widthEnd", [](T& c) -> auto& { return c.widthEnd; }),
                      field<T>("colorStart", [](T& c) -> auto& { return c.colorStart; }),
                      field<T>("colorEnd", [](T& c) -> auto& { return c.colorEnd; }),
                      field<T>("brightness", [](T& c) -> auto& { return c.brightness; }),
                      field<T>("minDistance", [](T& c) -> auto& { return c.minDistance; }),
                      Scene::withAssetKind(field<T>("texture", [](T& c) -> auto& { return c.texture; }), "texture"),
                      field<T>("textureLength", [](T& c) -> auto& { return c.textureLength; }),
                      field<T>("blend", [](T& c) -> auto& { return c.blend; }),
                      field<T>("softness", [](T& c) -> auto& { return c.softness; })}));
    using B = Beam;
    registry.add(component<B>(
        "Beam", 1,
        {field<B>("on", [](B& c) -> auto& { return c.on; }), field<B>("target", [](B& c) -> auto& { return c.target; }),
         field<B>("length", [](B& c) -> auto& { return c.length; }),
         field<B>("widthStart", [](B& c) -> auto& { return c.widthStart; }),
         field<B>("widthEnd", [](B& c) -> auto& { return c.widthEnd; }),
         field<B>("colorStart", [](B& c) -> auto& { return c.colorStart; }),
         field<B>("colorEnd", [](B& c) -> auto& { return c.colorEnd; }),
         field<B>("brightness", [](B& c) -> auto& { return c.brightness; }),
         field<B>("jitter", [](B& c) -> auto& { return c.jitter; }),
         field<B>("jitterRate", [](B& c) -> auto& { return c.jitterRate; }),
         Scene::withAssetKind(field<B>("texture", [](B& c) -> auto& { return c.texture; }), "texture"),
         field<B>("textureLength", [](B& c) -> auto& { return c.textureLength; }),
         field<B>("scroll", [](B& c) -> auto& { return c.scroll; }),
         field<B>("blend", [](B& c) -> auto& { return c.blend; }),
         field<B>("softness", [](B& c) -> auto& { return c.softness; })}));
    registerNebulaComponents(registry);
    registerComputeComponents(registry);
}
} // namespace Meow2::Effects
