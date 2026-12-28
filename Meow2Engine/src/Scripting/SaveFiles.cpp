/// @file
/// @brief Saved games (SaveFiles.h).

#include "Meow2/Scripting/SaveFiles.h"

#include "Meow2/Core/Text/FileNames.h"

#include <toml++/toml.h>

#include <algorithm>
#include <cmath>
#include <format>
#include <system_error>
#include <type_traits>
#include <utility>

namespace Meow2::Scripting
{
namespace
{
constexpr std::string_view c_extension = ".m2save";
constexpr int c_deepest = 32; ///< Records in records: enough for any game, and an end for the recursion.

/// @brief A TOML basic string: quotes, backslashes and control characters escaped; other UTF-8 kept as it is.
std::string quotedText(std::string_view text)
{
    std::string out = "\"";
    for (const char c : text)
    {
        if (c == '"' || c == '\\')
        {
            out += '\\';
            out += c;
        }
        else if (static_cast<unsigned char>(c) < 0x20 || c == 0x7F)
        {
            out += std::format("\\u{:04X}", static_cast<unsigned char>(c));
        }
        else
        {
            out += c;
        }
    }
    return out + '"';
}

/// @brief A number that reads back as a number, not as a whole number: `2.0`, `1e+20`, `inf`, `nan`.
std::string numberText(double number)
{
    if (std::isnan(number))
    {
        return "nan"; // a NaN's sign means nothing, and std::format writes it
    }
    std::string text = std::format("{}", number); // the shortest text that reads back the same
    if (text.find_first_of(".en") == std::string::npos)
    {
        text += ".0";
    }
    return text;
}

/// @brief A list as `[a, b]`.
template <class T, class Text>
std::string listText(const std::vector<T>& list, const Text& textOf)
{
    std::string text = "[";
    for (const T& item : list)
    {
        text += text.size() > 1 ? ", " : "";
        text += textOf(item);
    }
    return text + "]";
}

/// @brief Writes a record's fields under a table header that's already written.
/// @param out    The file's text.
/// @param record The record.
/// @param path   The table's dotted path, its keys quoted.
/// @param depth  How deep the record is.
Result<void> writeFields(std::string& out, const ScriptRecord& record, const std::string& path, int depth)
{
    if (depth > c_deepest)
    {
        return fail(ErrorCode::InvalidArgument, std::format("records are more than {} deep", c_deepest));
    }
    const auto wrong = [](const ScriptField& field, std::string_view why)
    {
        return fail(ErrorCode::InvalidArgument, std::format("'{}' can't be saved: {}", field.name, why));
    };
    // Plain values first: in TOML a key after a sub-table's header would belong to the sub-table.
    for (const ScriptField& field : record.fields)
    {
        if (!Text::isUtf8(field.name))
        {
            return fail(ErrorCode::InvalidArgument, "a field's name isn't valid UTF-8 text");
        }
        std::string value;
        if (const auto* flag = std::get_if<bool>(&field.value))
        {
            value = *flag ? "true" : "false";
        }
        else if (const auto* whole = std::get_if<std::int64_t>(&field.value))
        {
            value = std::format("{}", *whole);
        }
        else if (const auto* number = std::get_if<double>(&field.value))
        {
            value = numberText(*number);
        }
        else if (const auto* text = std::get_if<std::string>(&field.value))
        {
            if (!Text::isUtf8(*text))
            {
                return wrong(field, "its text isn't valid UTF-8");
            }
            value = quotedText(*text);
        }
        else if (const auto* numbers = std::get_if<std::vector<double>>(&field.value))
        {
            value = listText(*numbers, numberText);
        }
        else if (const auto* texts = std::get_if<std::vector<std::string>>(&field.value))
        {
            if (!std::ranges::all_of(*texts, Text::isUtf8))
            {
                return wrong(field, "a text in it isn't valid UTF-8");
            }
            value = listText(*texts, quotedText);
        }
        else if (const auto* records = std::get_if<std::vector<ScriptRecord>>(&field.value))
        {
            if (!records->empty())
            {
                continue; // tables, below
            }
            value = "[]";
        }
        else if (std::holds_alternative<ScriptEntity>(field.value) ||
                 std::holds_alternative<std::vector<ScriptEntity>>(field.value))
        {
            return wrong(field, "an entity only exists while its scene plays (save its name or place instead)");
        }
        else
        {
            continue; // nil isn't written; records are tables, below
        }
        out += std::format("{} = {}\n", quotedText(field.name), value);
    }
    for (const ScriptField& field : record.fields)
    {
        const std::string table = std::format("{}.{}", path, quotedText(field.name));
        if (const auto* inner = std::get_if<ScriptRecord>(&field.value))
        {
            out += std::format("\n[{}]\n", table);
            if (Result<void> written = writeFields(out, *inner, table, depth + 1); !written)
            {
                return written;
            }
        }
        else if (const auto* records = std::get_if<std::vector<ScriptRecord>>(&field.value))
        {
            for (const ScriptRecord& item : *records)
            {
                out += std::format("\n[[{}]]\n", table);
                if (Result<void> written = writeFields(out, item, table, depth + 1); !written)
                {
                    return written;
                }
            }
        }
    }
    return {};
}

Result<ScriptRecord> readRecord(const toml::table& table, int depth);

/// @brief One TOML value as a script's.
Result<ScriptValue> readValue(const toml::node& node, int depth)
{
    if (const auto flag = node.value_exact<bool>())
    {
        return ScriptValue{*flag};
    }
    if (const auto whole = node.value_exact<std::int64_t>())
    {
        return ScriptValue{*whole};
    }
    if (const auto number = node.value_exact<double>())
    {
        return ScriptValue{*number};
    }
    if (const auto text = node.value_exact<std::string>())
    {
        return ScriptValue{*text};
    }
    if (const toml::table* table = node.as_table())
    {
        Result<ScriptRecord> record = readRecord(*table, depth + 1);
        return record ? Result<ScriptValue>{std::move(*record)}
                      : Result<ScriptValue>{Unexpected<Error>{record.error()}};
    }
    if (const toml::array* array = node.as_array())
    {
        std::vector<double> numbers;
        std::vector<std::string> texts;
        std::vector<ScriptRecord> records;
        for (const toml::node& item : *array)
        {
            if (item.is_number())
            {
                numbers.push_back(item.value_or(0.0));
            }
            else if (item.is_string())
            {
                texts.push_back(item.value_or(std::string{}));
            }
            else if (const toml::table* table = item.as_table())
            {
                Result<ScriptRecord> record = readRecord(*table, depth + 1);
                if (!record)
                {
                    return Unexpected<Error>{record.error()};
                }
                records.push_back(std::move(*record));
            }
        }
        if (numbers.size() == array->size()) // an empty list too: languages can't tell empty lists apart
        {
            return ScriptValue{std::move(numbers)};
        }
        if (texts.size() == array->size())
        {
            return ScriptValue{std::move(texts)};
        }
        if (records.size() == array->size())
        {
            return ScriptValue{std::move(records)};
        }
        return fail(ErrorCode::ParseError, "a list holds values of several kinds");
    }
    return fail(ErrorCode::ParseError, "a value isn't one a save can hold");
}

/// @brief A TOML table as a record (sorted by name, as toml++ keeps tables).
Result<ScriptRecord> readRecord(const toml::table& table, int depth)
{
    if (depth > c_deepest)
    {
        return fail(ErrorCode::ParseError, std::format("records are more than {} deep", c_deepest));
    }
    ScriptRecord record;
    record.fields.reserve(table.size());
    for (const auto& [key, node] : table)
    {
        Result<ScriptValue> value = readValue(node, depth);
        if (!value)
        {
            return Unexpected<Error>{value.error()};
        }
        record.fields.push_back(ScriptField{.name = std::string{key.str()}, .value = std::move(*value)});
    }
    return record;
}
} // namespace

Result<std::string> writeSaveText(const SaveFile& save)
{
    std::string text =
        std::format("# A saved game (Meow2).\nformat = {}\nversion = {}\n\n[values]\n", c_saveFormat, save.version);
    if (Result<void> written = writeFields(text, save.values, "values", 1); !written)
    {
        return Unexpected<Error>{written.error()};
    }
    return text;
}

Result<SaveFile> parseSaveText(std::string_view text)
{
    const toml::parse_result parsed = toml::parse(text);
    if (!parsed)
    {
        return fail(ErrorCode::ParseError,
                    std::format("the save is damaged (line {}: {})", parsed.error().source().begin.line,
                                parsed.error().description()));
    }
    const toml::table& table = parsed.table();
    const std::optional<std::int64_t> format = table["format"].value_exact<std::int64_t>();
    const std::optional<std::int64_t> version = table["version"].value_exact<std::int64_t>();
    if (format && *format > c_saveFormat)
    {
        return fail(ErrorCode::Unsupported,
                    std::format("the save was written by a newer engine (format {}, this one reads up to {})", *format,
                                c_saveFormat));
    }
    const toml::table* values = table["values"].as_table();
    if (!format || *format < 1 || !version || values == nullptr)
    {
        return fail(ErrorCode::ParseError, "the save is damaged (its format, version or values are missing)");
    }
    Result<ScriptRecord> record = readRecord(*values, 1);
    if (!record)
    {
        return fail(record.error().code, std::format("the save is damaged ({})", record.error().message));
    }
    return SaveFile{.version = *version, .values = std::move(*record)};
}

SaveFiles::SaveFiles(FileSystem::FileSystem& files, std::filesystem::path folder)
    : m_files(files)
    , m_folder(std::move(folder))
{
}

SaveFiles::~SaveFiles()
{
    if (m_mounted)
    {
        m_files.unmount(c_mount);
    }
}

Result<bool> SaveFiles::mount()
{
    if (m_mounted)
    {
        return true;
    }
    std::error_code error;
    if (!std::filesystem::is_directory(m_folder, error))
    {
        return false;
    }
    if (Result<void> mounted = m_files.mountDirectory(c_mount, m_folder, FileSystem::MountAccess::ReadWrite); !mounted)
    {
        return Unexpected<Error>{mounted.error()};
    }
    m_mounted = true;
    return true;
}

Result<std::string> SaveFiles::pathOf(std::string_view name)
{
    if (Result<void> checked = Text::checkFileName(name); !checked)
    {
        return Unexpected<Error>{checked.error()};
    }
    return std::format("{}/{}{}", c_mount, name, c_extension);
}

Result<void> SaveFiles::write(std::string_view name, const SaveFile& save)
{
    const Result<std::string> path = pathOf(name);
    if (!path)
    {
        return Unexpected<Error>{path.error()};
    }
    const Result<std::string> text = writeSaveText(save);
    if (!text)
    {
        return Unexpected<Error>{text.error()};
    }
    if (m_folder.empty())
    {
        return fail(ErrorCode::NotFound, "this PC has no folder for saved games");
    }
    std::error_code error;
    std::filesystem::create_directories(m_folder, error); // a failure shows below: there's nothing to mount
    const Result<bool> mounted = mount();
    if (!mounted)
    {
        return Unexpected<Error>{mounted.error()};
    }
    if (!*mounted)
    {
        return fail(ErrorCode::AccessDenied,
                    std::format("the folder for saved games can't be made: {}", error.message()));
    }
    return m_files.writeText(*path, *text);
}

Result<std::optional<SaveFile>> SaveFiles::read(std::string_view name)
{
    const Result<bool> found = exists(name);
    if (!found)
    {
        return Unexpected<Error>{found.error()};
    }
    if (!*found)
    {
        return std::optional<SaveFile>{};
    }
    const Result<std::string> text = m_files.readText(*pathOf(name));
    if (!text)
    {
        return Unexpected<Error>{text.error()};
    }
    Result<SaveFile> save = parseSaveText(*text);
    if (!save)
    {
        return fail(save.error().code, std::format("'{}': {}", name, save.error().message));
    }
    return std::optional<SaveFile>{std::move(*save)};
}

Result<bool> SaveFiles::exists(std::string_view name)
{
    const Result<std::string> path = pathOf(name);
    if (!path)
    {
        return Unexpected<Error>{path.error()};
    }
    const Result<bool> mounted = mount();
    return mounted && *mounted ? Result<bool>{m_files.fileSize(*path).has_value()} : mounted;
}

Result<bool> SaveFiles::remove(std::string_view name)
{
    const Result<bool> found = exists(name);
    if (!found || !*found)
    {
        return found;
    }
    if (Result<void> removed = m_files.removeFile(*pathOf(name)); !removed)
    {
        return Unexpected<Error>{removed.error()};
    }
    return true;
}

Result<std::vector<std::string>> SaveFiles::list()
{
    const Result<bool> mounted = mount();
    if (!mounted)
    {
        return Unexpected<Error>{mounted.error()};
    }
    std::vector<std::string> names;
    if (!*mounted)
    {
        return names;
    }
    const Result<std::vector<FileSystem::DirectoryEntry>> entries = m_files.list(c_mount);
    if (!entries)
    {
        return Unexpected<Error>{entries.error()};
    }
    for (const FileSystem::DirectoryEntry& entry : *entries)
    {
        if (!entry.isDirectory && entry.name.ends_with(c_extension))
        {
            names.push_back(entry.name.substr(0, entry.name.size() - c_extension.size()));
        }
    }
    std::ranges::sort(names); // without the extension the order can differ from the folder's
    return names;
}
} // namespace Meow2::Scripting
