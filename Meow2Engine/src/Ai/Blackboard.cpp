/// @file
/// @brief Blackboard (Blackboard.h).

#include <Meow2/Ai/Blackboard.h>

#include <algorithm>
#include <format>

namespace Meow2::Ai
{
Blackboard::Blackboard(std::span<const BlackboardKey> keys)
    : m_values(keys.begin(), keys.end())
{
}

Result<Value> Blackboard::get(std::string_view name) const
{
    const auto found = std::ranges::find(m_values, name, &BlackboardKey::name);
    if (found == m_values.end())
    {
        return fail(ErrorCode::NotFound, std::format("the behaviour tree has no key \"{}\"", name));
    }
    return found->value;
}

Result<void> Blackboard::set(std::string_view name, const Value& value)
{
    const auto found = std::ranges::find(m_values, name, &BlackboardKey::name);
    if (found == m_values.end())
    {
        return fail(ErrorCode::NotFound, std::format("the behaviour tree has no key \"{}\"", name));
    }
    Result<Value> typed = valueAs(value, found->type);
    if (!typed)
    {
        return fail(typed.error().code, std::format("key \"{}\": {}", name, typed.error().message));
    }
    found->value = std::move(*typed);
    return {};
}

void Blackboard::take(const Blackboard& other)
{
    for (BlackboardKey& key : m_values)
    {
        const auto found = std::ranges::find(other.m_values, key.name, &BlackboardKey::name);
        if (found != other.m_values.end() && found->type == key.type)
        {
            key.value = found->value;
        }
    }
}
} // namespace Meow2::Ai
