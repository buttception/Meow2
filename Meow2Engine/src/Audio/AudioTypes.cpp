/// @file
/// @brief Bus names and duck triggers (AudioTypes.h).

#include <Meow2/Audio/AudioTypes.h>

#include <algorithm>
#include <array>
#include <cctype>

namespace Meow2::Audio
{
namespace
{
/// @brief The names, by Bus.
constexpr std::array<std::string_view, c_busCount> c_busNames{"master", "music", "effects", "ui", "voice"};
} // namespace

std::string_view busName(Bus bus) noexcept
{
    const auto index = static_cast<std::size_t>(bus);
    return index < c_busNames.size() ? c_busNames[index] : std::string_view{"unknown"};
}

std::optional<Bus> busFromName(std::string_view name) noexcept
{
    for (std::size_t i = 0; i < c_busNames.size(); ++i)
    {
        const std::string_view known = c_busNames[i];
        if (std::ranges::equal(
                name, known, [](char a, char b)
                { return std::tolower(static_cast<unsigned char>(a)) == std::tolower(static_cast<unsigned char>(b)); }))
        {
            return static_cast<Bus>(i);
        }
    }
    return std::nullopt;
}

Bus duckBus(DuckBy by) noexcept
{
    switch (by)
    {
        case DuckBy::Music:
            return Bus::Music;
        case DuckBy::Effects:
            return Bus::Effects;
        case DuckBy::Ui:
            return Bus::Ui;
        case DuckBy::Voice:
            return Bus::Voice;
        case DuckBy::None:
            break;
    }
    return Bus::Count;
}
} // namespace Meow2::Audio
