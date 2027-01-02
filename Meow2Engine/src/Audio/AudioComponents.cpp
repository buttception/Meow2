/// @file
/// @brief The audio components' and settings' registration (AudioComponents.h).

#include <Meow2/Audio/AudioComponents.h>

#include <string>

namespace Meow2::Audio
{
namespace
{
/// @brief The bus settings' names, by Bus.
constexpr std::array<std::string_view, c_busCount> c_busSettingNames{"MasterBus", "MusicBus", "EffectsBus", "UiBus",
                                                                     "VoiceBus"};

/// @brief The scene setting of bus `I`: a BusMix inside the scene's AudioMix (one context value for all five).
/// @tparam I The bus's index.
template <std::size_t I>
Scene::ComponentDesc busSetting()
{
    using Scene::field;
    using M = BusMix;
    Scene::ComponentDesc desc =
        Scene::component<M>(std::string{c_busSettingNames[I]}, 1,
                            {field<M>("duckedBy", [](M& c) -> auto& { return c.duckedBy; }),
                             field<M>("duckVolume", [](M& c) -> auto& { return c.duckVolume; }),
                             field<M>("duckAttack", [](M& c) -> auto& { return c.duckAttack; }),
                             field<M>("duckRelease", [](M& c) -> auto& { return c.duckRelease; }),
                             field<M>("lowPass", [](M& c) -> auto& { return c.lowPass; }),
                             field<M>("lowPassCutoff", [](M& c) -> auto& { return c.lowPassCutoff; }),
                             field<M>("highPass", [](M& c) -> auto& { return c.highPass; }),
                             field<M>("highPassCutoff", [](M& c) -> auto& { return c.highPassCutoff; }),
                             field<M>("echo", [](M& c) -> auto& { return c.echo; }),
                             field<M>("echoDelay", [](M& c) -> auto& { return c.echoDelay; }),
                             field<M>("echoDecay", [](M& c) -> auto& { return c.echoDecay; }),
                             field<M>("echoWet", [](M& c) -> auto& { return c.echoWet; }),
                             field<M>("reverb", [](M& c) -> auto& { return c.reverb; }),
                             field<M>("reverbRoomSize", [](M& c) -> auto& { return c.reverbRoomSize; }),
                             field<M>("reverbDamping", [](M& c) -> auto& { return c.reverbDamping; }),
                             field<M>("reverbWet", [](M& c) -> auto& { return c.reverbWet; })});
    desc.setting = true;
    desc.settingOf = [](Scene::Scene& scene) -> void*
    {
        return &scene.registry().ctx().emplace<AudioMix>().buses[I];
    };
    desc.findSetting = [](const Scene::Scene& scene) -> const void*
    {
        const AudioMix* mix = scene.registry().ctx().find<AudioMix>();
        return mix != nullptr ? &mix->buses[I] : nullptr;
    };
    desc.settingDefault = []() -> const void*
    {
        static const BusMix c_default{};
        return &c_default;
    };
    return desc;
}

/// @brief Version 2 → 3 of AudioSource, which gained `keepPlaying` (and back).
Scene::Migration addedKeepPlaying()
{
    return {.from = 2,
            .up = [](Scene::FieldTable& table) { table.emplace("keepPlaying", false); },
            .down =
                [](Scene::FieldTable& table)
            {
                table.erase("keepPlaying");
            }};
}

/// @brief Version 1 → 2 of a component that gained float fields with these defaults (and back).
Scene::Migration addedFloats(std::initializer_list<std::pair<const char*, double>> fields)
{
    std::vector<std::pair<std::string, double>> added;
    for (const auto& [name, value] : fields)
    {
        added.emplace_back(name, value);
    }
    return {.from = 1,
            .up =
                [added](Scene::FieldTable& table)
            {
                for (const auto& [name, value] : added)
                {
                    table.emplace(name, value);
                }
            },
            .down =
                [added](Scene::FieldTable& table)
            {
                for (const auto& [name, value] : added)
                {
                    table.erase(name);
                }
            }};
}
} // namespace

Bus toBus(SourceBus bus) noexcept
{
    switch (bus)
    {
        case SourceBus::Music:
            return Bus::Music;
        case SourceBus::Ui:
            return Bus::Ui;
        case SourceBus::Voice:
            return Bus::Voice;
        case SourceBus::Effects:
            break;
    }
    return Bus::Effects;
}

AudioMix audioMix(const Scene::Scene& scene)
{
    const AudioMix* mix = scene.registry().ctx().find<AudioMix>();
    return mix != nullptr ? *mix : AudioMix{};
}

void setAudioMix(Scene::Scene& scene, const AudioMix& mix)
{
    scene.registry().ctx().insert_or_assign(mix);
}

std::string_view busSettingName(Bus bus) noexcept
{
    const auto index = static_cast<std::size_t>(bus);
    return index < c_busSettingNames.size() ? c_busSettingNames[index] : std::string_view{};
}

void registerAudioComponents(Scene::ComponentRegistry& registry)
{
    using Scene::component;
    using Scene::field;
    using S = AudioSource;
    // Version 2 added the variations (and the voice bus, a new name an older build reads as unknown),
    // version 3 keepPlaying.
    Scene::ComponentDesc source =
        component<S>("AudioSource", 3,
                     {Scene::withAssetKind(field<S>("sound", [](S& c) -> auto& { return c.sound; }), "sound"),
                      field<S>("bus", [](S& c) -> auto& { return c.bus; }),
                      field<S>("volume", [](S& c) -> auto& { return c.volume; }),
                      field<S>("pitch", [](S& c) -> auto& { return c.pitch; }),
                      field<S>("loop", [](S& c) -> auto& { return c.loop; }),
                      field<S>("playOnStart", [](S& c) -> auto& { return c.playOnStart; }),
                      field<S>("spatial", [](S& c) -> auto& { return c.spatial; }),
                      field<S>("minDistance", [](S& c) -> auto& { return c.minDistance; }),
                      field<S>("maxDistance", [](S& c) -> auto& { return c.maxDistance; }),
                      field<S>("rolloff", [](S& c) -> auto& { return c.rolloff; }),
                      field<S>("volumeVariation", [](S& c) -> auto& { return c.volumeVariation; }),
                      field<S>("pitchVariation", [](S& c) -> auto& { return c.pitchVariation; }),
                      field<S>("keepPlaying", [](S& c) -> auto& { return c.keepPlaying; })});
    source.migrations.push_back(addedFloats({{"volumeVariation", 0.0}, {"pitchVariation", 0.0}}));
    source.migrations.push_back(addedKeepPlaying());
    registry.add(std::move(source));
    using L = AudioListener;
    // Version 2 added the 2D pan width.
    Scene::ComponentDesc listener = component<L>("AudioListener", 2,
                                                 {field<L>("active", [](L& c) -> auto& { return c.active; }),
                                                  field<L>("panWidth2D", [](L& c) -> auto& { return c.panWidth2D; })});
    listener.migrations.push_back(addedFloats({{"panWidth2D", 10.0}}));
    registry.add(std::move(listener));
    registry.add(busSetting<0>());
    registry.add(busSetting<1>());
    registry.add(busSetting<2>());
    registry.add(busSetting<3>());
    registry.add(busSetting<4>());
    static_assert(c_busCount == 5, "a bus setting per bus");
}
} // namespace Meow2::Audio
