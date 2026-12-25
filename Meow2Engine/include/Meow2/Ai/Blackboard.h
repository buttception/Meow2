#pragma once

/// @file
/// @brief Blackboard: the values one character's behaviour tree remembers.

#include <Meow2/Ai/BehaviorTree.h>
#include <Meow2/Core/Result.h>

#include <span>
#include <string_view>
#include <vector>

namespace Meow2::Ai
{
/// @brief One character's values: the keys its tree declares, each of a fixed type.
///
/// Only declared keys exist, so a misspelt name is an error rather than a new value nobody reads.
/// @par Thread safety
/// Not thread-safe; the main thread, with the BehaviorRunner that owns it.
class Blackboard
{
public:
    /// @brief A blackboard with its keys at their defaults.
    /// @param keys The keys; names are unique.
    explicit Blackboard(std::span<const BlackboardKey> keys);

    /// @brief A key's value.
    /// @param name The key.
    /// @return The value; ErrorCode::NotFound for a key the tree doesn't declare.
    [[nodiscard]] Result<Value> get(std::string_view name) const;

    /// @brief Writes a key.
    /// @param name  The key.
    /// @param value The value: of the key's type (a whole number is a number), or nothing for the type's empty value.
    /// @return Nothing; ErrorCode::NotFound for an unknown key; ErrorCode::InvalidArgument for another type.
    Result<void> set(std::string_view name, const Value& value);

    /// @brief Takes the values of another blackboard's keys that have the same name and type here (a reloaded tree).
    /// @param other The blackboard to copy from.
    void take(const Blackboard& other);

    /// @brief Every key with its current value, in the tree's order.
    /// @return The keys.
    [[nodiscard]] std::span<const BlackboardKey> values() const
    {
        return m_values;
    }

private:
    std::vector<BlackboardKey> m_values; ///< The keys; `value` is the current one. Few, so searched in order.
};
} // namespace Meow2::Ai
