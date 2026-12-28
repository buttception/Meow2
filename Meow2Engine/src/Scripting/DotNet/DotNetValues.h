#pragma once

/// @file
/// @brief The byte encoding ScriptValues cross into .NET in (private to Scripting); the twin of Managed/Values.cs.

#include <Meow2/Core/Result.h>
#include <Meow2/Scripting/ScriptApi.h>

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace Meow2::Scripting::DotNet
{
/// @brief The tag before each encoded value (the same numbers as Values.cs).
enum class Tag : std::uint8_t
{
    Nil = 0,      ///< No value.
    Bool = 1,     ///< One byte, 0 or 1.
    Int = 2,      ///< An int64.
    Number = 3,   ///< A double.
    String = 4,   ///< A uint32 byte count, then UTF-8.
    Numbers = 5,  ///< A uint32 count, then doubles.
    Strings = 6,  ///< A uint32 count, then strings.
    Entity = 7,   ///< A uint32 handle.
    Entities = 8, ///< A uint32 count, then handles.
    Record = 9,   ///< A uint32 count, then (string name, value) pairs.
    Records = 10, ///< A uint32 count, then records (each with its tag).
};

/// @brief Appends a uint32, little-endian.
/// @param out   The buffer.
/// @param value The value.
void writeUInt32(std::string& out, std::uint32_t value);

/// @brief Appends a string: its byte count, then its bytes.
/// @param out  The buffer.
/// @param text The text.
void writeString(std::string& out, std::string_view text);

/// @brief Appends one value (a tag, then its data).
/// @param out   The buffer.
/// @param value The value.
void encode(std::string& out, const ScriptValue& value);

/// @brief Reads one value.
/// @param data The encoded bytes.
/// @param at   [in,out] Where to read; moved past the value.
/// @return The value, or InvalidArgument for bytes that aren't one (truncated, an unknown tag).
[[nodiscard]] Result<ScriptValue> decode(std::string_view data, std::size_t& at);

/// @brief Reads values until the end.
/// @param data The encoded bytes.
/// @return The values, or InvalidArgument.
[[nodiscard]] Result<std::vector<ScriptValue>> decodeAll(std::string_view data);

/// @brief The API table for the managed host to generate bindings from: a count, then per function its module, name,
///        description, result kind and parameters (name, kind, optional), in order (a function's index is its
///        position).
/// @param api The table (scriptApi()).
/// @return The bytes.
[[nodiscard]] std::string encodeApi(std::span<const ApiFunction> api);
} // namespace Meow2::Scripting::DotNet
