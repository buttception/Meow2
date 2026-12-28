/// @file
/// @brief The value encoding (DotNetValues.h): little-endian, one tag byte per value.

#include "Scripting/DotNet/DotNetValues.h"

#include <bit>
#include <cstring>
#include <format>
#include <type_traits>

namespace Meow2::Scripting::DotNet
{
namespace
{
static_assert(std::endian::native == std::endian::little, "the encoding is little-endian, as every target is");

/// @brief Appends a value's bytes as they are in memory (little-endian on every target).
template <class T>
void writeRaw(std::string& out, T value)
{
    static_assert(std::is_trivially_copyable_v<T>);
    char bytes[sizeof(T)];
    std::memcpy(bytes, &value, sizeof(T));
    out.append(bytes, sizeof(T));
}

/// @brief Reads a value's bytes, or fails past the end.
template <class T>
Result<T> readRaw(std::string_view data, std::size_t& at)
{
    if (data.size() - at < sizeof(T) || at > data.size())
    {
        return fail(ErrorCode::InvalidArgument, "a value from .NET is cut short");
    }
    T value{};
    std::memcpy(&value, data.data() + at, sizeof(T));
    at += sizeof(T);
    return value;
}

/// @brief Reads a string.
Result<std::string> readString(std::string_view data, std::size_t& at)
{
    const Result<std::uint32_t> size = readRaw<std::uint32_t>(data, at);
    if (!size)
    {
        return Unexpected<Error>{size.error()};
    }
    if (data.size() - at < *size)
    {
        return fail(ErrorCode::InvalidArgument, "a text from .NET is cut short");
    }
    std::string text{data.substr(at, *size)};
    at += *size;
    return text;
}

/// @brief Reads a count, refusing one larger than the bytes left could hold (a corrupt count).
Result<std::uint32_t> readCount(std::string_view data, std::size_t& at, std::size_t minimumSize)
{
    const Result<std::uint32_t> count = readRaw<std::uint32_t>(data, at);
    if (count && static_cast<std::size_t>(*count) * minimumSize > data.size() - at)
    {
        return fail(ErrorCode::InvalidArgument, "a list from .NET is cut short");
    }
    return count;
}

#define MEOW2_TRY_READ(variable, expression)                                                                           \
    auto variable = (expression);                                                                                      \
    if (!variable)                                                                                                     \
    {                                                                                                                  \
        return Unexpected<Error>{variable.error()};                                                                    \
    }
} // namespace

void writeUInt32(std::string& out, std::uint32_t value)
{
    writeRaw(out, value);
}

void writeString(std::string& out, std::string_view text)
{
    writeUInt32(out, static_cast<std::uint32_t>(text.size()));
    out.append(text);
}

void encode(std::string& out, const ScriptValue& value)
{
    const auto tag = [&out](Tag t)
    {
        out.push_back(static_cast<char>(t));
    };
    std::visit(
        [&](const auto& v)
        {
            using T = std::decay_t<decltype(v)>;
            if constexpr (std::is_same_v<T, std::monostate>)
            {
                tag(Tag::Nil);
            }
            else if constexpr (std::is_same_v<T, bool>)
            {
                tag(Tag::Bool);
                out.push_back(v ? '\1' : '\0');
            }
            else if constexpr (std::is_same_v<T, std::int64_t>)
            {
                tag(Tag::Int);
                writeRaw(out, v);
            }
            else if constexpr (std::is_same_v<T, double>)
            {
                tag(Tag::Number);
                writeRaw(out, v);
            }
            else if constexpr (std::is_same_v<T, std::string>)
            {
                tag(Tag::String);
                writeString(out, v);
            }
            else if constexpr (std::is_same_v<T, std::vector<double>>)
            {
                tag(Tag::Numbers);
                writeUInt32(out, static_cast<std::uint32_t>(v.size()));
                for (const double number : v)
                {
                    writeRaw(out, number);
                }
            }
            else if constexpr (std::is_same_v<T, std::vector<std::string>>)
            {
                tag(Tag::Strings);
                writeUInt32(out, static_cast<std::uint32_t>(v.size()));
                for (const std::string& text : v)
                {
                    writeString(out, text);
                }
            }
            else if constexpr (std::is_same_v<T, ScriptEntity>)
            {
                tag(Tag::Entity);
                writeUInt32(out, static_cast<std::uint32_t>(entt::to_integral(v.entity)));
            }
            else if constexpr (std::is_same_v<T, std::vector<ScriptEntity>>)
            {
                tag(Tag::Entities);
                writeUInt32(out, static_cast<std::uint32_t>(v.size()));
                for (const ScriptEntity& entity : v)
                {
                    writeUInt32(out, static_cast<std::uint32_t>(entt::to_integral(entity.entity)));
                }
            }
            else if constexpr (std::is_same_v<T, ScriptRecord>)
            {
                tag(Tag::Record);
                writeUInt32(out, static_cast<std::uint32_t>(v.fields.size()));
                for (const ScriptField& field : v.fields)
                {
                    writeString(out, field.name);
                    encode(out, field.value);
                }
            }
            else if constexpr (std::is_same_v<T, std::vector<ScriptRecord>>)
            {
                tag(Tag::Records);
                writeUInt32(out, static_cast<std::uint32_t>(v.size()));
                for (const ScriptRecord& record : v)
                {
                    encode(out, ScriptValue{record});
                }
            }
        },
        value);
}

Result<ScriptValue> decode(std::string_view data, std::size_t& at)
{
    MEOW2_TRY_READ(tag, readRaw<std::uint8_t>(data, at));
    const auto entity = [](std::uint32_t handle)
    {
        return ScriptEntity{static_cast<entt::entity>(handle)};
    };
    switch (static_cast<Tag>(*tag))
    {
        case Tag::Nil:
            return ScriptValue{};
        case Tag::Bool:
        {
            MEOW2_TRY_READ(flag, readRaw<std::uint8_t>(data, at));
            return ScriptValue{*flag != 0};
        }
        case Tag::Int:
        {
            MEOW2_TRY_READ(number, readRaw<std::int64_t>(data, at));
            return ScriptValue{*number};
        }
        case Tag::Number:
        {
            MEOW2_TRY_READ(number, readRaw<double>(data, at));
            return ScriptValue{*number};
        }
        case Tag::String:
        {
            MEOW2_TRY_READ(text, readString(data, at));
            return ScriptValue{std::move(*text)};
        }
        case Tag::Numbers:
        {
            MEOW2_TRY_READ(count, readCount(data, at, sizeof(double)));
            std::vector<double> numbers;
            numbers.reserve(*count);
            for (std::uint32_t i = 0; i < *count; ++i)
            {
                MEOW2_TRY_READ(number, readRaw<double>(data, at));
                numbers.push_back(*number);
            }
            return ScriptValue{std::move(numbers)};
        }
        case Tag::Strings:
        {
            MEOW2_TRY_READ(count, readCount(data, at, sizeof(std::uint32_t)));
            std::vector<std::string> texts;
            texts.reserve(*count);
            for (std::uint32_t i = 0; i < *count; ++i)
            {
                MEOW2_TRY_READ(text, readString(data, at));
                texts.push_back(std::move(*text));
            }
            return ScriptValue{std::move(texts)};
        }
        case Tag::Entity:
        {
            MEOW2_TRY_READ(handle, readRaw<std::uint32_t>(data, at));
            return ScriptValue{entity(*handle)};
        }
        case Tag::Entities:
        {
            MEOW2_TRY_READ(count, readCount(data, at, sizeof(std::uint32_t)));
            std::vector<ScriptEntity> entities;
            entities.reserve(*count);
            for (std::uint32_t i = 0; i < *count; ++i)
            {
                MEOW2_TRY_READ(handle, readRaw<std::uint32_t>(data, at));
                entities.push_back(entity(*handle));
            }
            return ScriptValue{std::move(entities)};
        }
        case Tag::Record:
        {
            MEOW2_TRY_READ(count, readCount(data, at, sizeof(std::uint32_t) + 1));
            ScriptRecord record;
            record.fields.reserve(*count);
            for (std::uint32_t i = 0; i < *count; ++i)
            {
                MEOW2_TRY_READ(name, readString(data, at));
                MEOW2_TRY_READ(value, decode(data, at));
                record.fields.push_back(ScriptField{.name = std::move(*name), .value = std::move(*value)});
            }
            return ScriptValue{std::move(record)};
        }
        case Tag::Records:
        {
            MEOW2_TRY_READ(count, readCount(data, at, sizeof(std::uint32_t) + 1));
            std::vector<ScriptRecord> records;
            records.reserve(*count);
            for (std::uint32_t i = 0; i < *count; ++i)
            {
                MEOW2_TRY_READ(value, decode(data, at));
                auto* record = std::get_if<ScriptRecord>(&*value);
                if (record == nullptr)
                {
                    return fail(ErrorCode::InvalidArgument, "a list of records from .NET holds something else");
                }
                records.push_back(std::move(*record));
            }
            return ScriptValue{std::move(records)};
        }
    }
    return fail(ErrorCode::InvalidArgument, std::format("an unknown value tag {} from .NET", *tag));
}

Result<std::vector<ScriptValue>> decodeAll(std::string_view data)
{
    std::vector<ScriptValue> values;
    std::size_t at = 0;
    while (at < data.size())
    {
        MEOW2_TRY_READ(value, decode(data, at));
        values.push_back(std::move(*value));
    }
    return values;
}

std::string encodeApi(std::span<const ApiFunction> api)
{
    std::string out;
    writeUInt32(out, static_cast<std::uint32_t>(api.size()));
    for (const ApiFunction& function : api)
    {
        writeString(out, function.module);
        writeString(out, function.name);
        writeString(out, function.description);
        out.push_back(static_cast<char>(function.result));
        writeUInt32(out, static_cast<std::uint32_t>(function.params.size()));
        for (const ApiParam& param : function.params)
        {
            writeString(out, param.name);
            out.push_back(static_cast<char>(param.kind));
            out.push_back(param.optional ? '\1' : '\0');
        }
    }
    return out;
}

#undef MEOW2_TRY_READ
} // namespace Meow2::Scripting::DotNet
