/// @file
/// @brief The audio components' registration (AudioComponents.h).

#include <Meow2/Audio/AudioComponents.h>

namespace Meow2::Audio
{
Bus toBus(SourceBus bus) noexcept
{
    switch (bus)
    {
        case SourceBus::Music:
            return Bus::Music;
        case SourceBus::Ui:
            return Bus::Ui;
        case SourceBus::Effects:
            break;
    }
    return Bus::Effects;
}

void registerAudioComponents(Scene::ComponentRegistry& registry)
{
    using Scene::component;
    using Scene::field;
    using S = AudioSource;
    registry.add(component<S>("AudioSource", 1,
                              {Scene::withAssetKind(field<S>("sound", [](S& c) -> auto& { return c.sound; }), "sound"),
                               field<S>("bus", [](S& c) -> auto& { return c.bus; }),
                               field<S>("volume", [](S& c) -> auto& { return c.volume; }),
                               field<S>("pitch", [](S& c) -> auto& { return c.pitch; }),
                               field<S>("loop", [](S& c) -> auto& { return c.loop; }),
                               field<S>("playOnStart", [](S& c) -> auto& { return c.playOnStart; }),
                               field<S>("spatial", [](S& c) -> auto& { return c.spatial; }),
                               field<S>("minDistance", [](S& c) -> auto& { return c.minDistance; }),
                               field<S>("maxDistance", [](S& c) -> auto& { return c.maxDistance; }),
                               field<S>("rolloff", [](S& c) -> auto& { return c.rolloff; })}));
    registry.add(component<AudioListener>(
        "AudioListener", 1, {field<AudioListener>("active", [](AudioListener& c) -> auto& { return c.active; })}));
}
} // namespace Meow2::Audio
