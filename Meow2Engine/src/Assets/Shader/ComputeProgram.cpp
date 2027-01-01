/// @file
/// @brief ComputeProgram: reading `.m2compute` files and the HLSL put in front of their shaders.

#include <Meow2/Assets/Shader/ComputeProgram.h>

#include <toml++/toml.h>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <format>
#include <limits>

namespace Meow2::Assets
{
namespace
{
/// @brief Names a program can't use: the prelude's own, and the HLSL words people are likely to reach for.
constexpr std::array c_reservedNames{
    "inputs",  "Inputs",   "Instance", "time",   "deltaTime", "frame",   "seed",    "origin", "random",     "float",
    "float2",  "float3",   "float4",   "int",    "uint",      "bool",    "half",    "double", "matrix",     "vector",
    "texture", "sampler",  "buffer",   "struct", "static",    "const",   "if",      "else",   "for",        "while",
    "do",      "switch",   "case",     "return", "break",     "default", "discard", "in",     "out",        "inout",
    "void",    "register", "point",    "line",   "triangle",  "linear",  "sample",  "export", "groupshared"};

bool isName(std::string_view text)
{
    const auto letter = [](char c)
    {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_';
    };
    const auto digit = [](char c)
    {
        return c >= '0' && c <= '9';
    };
    return !text.empty() && text.size() <= 64 && letter(text.front()) &&
           std::ranges::all_of(text, [&](char c) { return letter(c) || digit(c); });
}

/// @brief Reads one file: every check says which entry is wrong, and on which line.
class Reader
{
public:
    explicit Reader(std::string_view path)
        : m_path(path)
    {
    }

    [[nodiscard]] bool failed() const
    {
        return !m_problem.empty();
    }

    [[nodiscard]] Error error() const
    {
        return {ErrorCode::ParseError, m_problem};
    }

    /// @brief Notes the first problem; later ones are usually its consequences.
    void problem(const toml::node* node, std::string_view text)
    {
        if (m_problem.empty())
        {
            m_problem = node != nullptr && node->source().begin
                            ? std::format("{}:{}: error: {}", m_path, node->source().begin.line, text)
                            : std::format("{}: error: {}", m_path, text);
        }
    }

    /// @brief Refuses keys nobody reads: a misspelt one would otherwise do nothing, silently.
    void known(const toml::table& table, std::string_view what, std::initializer_list<std::string_view> keys)
    {
        for (const auto& [key, node] : table)
        {
            if (std::ranges::find(keys, key.str()) == keys.end())
            {
                problem(&node, std::format("{} has no setting \"{}\"", what, key.str()));
            }
        }
    }

    [[nodiscard]] std::string text(const toml::table& table, std::string_view key, std::string_view what, bool required)
    {
        const toml::node* node = table.get(key);
        if (node == nullptr)
        {
            if (required)
            {
                problem(&table, std::format("{} needs {}", what, key));
            }
            return {};
        }
        const std::optional<std::string> value = node->value_exact<std::string>();
        if (!value)
        {
            problem(node, std::format("{} must be text", key));
        }
        return value.value_or("");
    }

    [[nodiscard]] std::uint32_t whole(const toml::node& node, std::string_view key, std::uint32_t most)
    {
        const std::optional<std::int64_t> value = node.value_exact<std::int64_t>();
        if (!value || *value < 1 || *value > std::int64_t{most})
        {
            problem(&node, std::format("{} must be a whole number from 1 to {}", key, most));
            return 1;
        }
        return static_cast<std::uint32_t>(*value);
    }

    [[nodiscard]] std::uint32_t whole(const toml::table& table, std::string_view key, std::uint32_t fallback,
                                      std::uint32_t most)
    {
        const toml::node* node = table.get(key);
        return node != nullptr ? whole(*node, key, most) : fallback;
    }

    [[nodiscard]] bool flag(const toml::table& table, std::string_view key, bool fallback)
    {
        const toml::node* node = table.get(key);
        if (node == nullptr)
        {
            return fallback;
        }
        const std::optional<bool> value = node->value_exact<bool>();
        if (!value)
        {
            problem(node, std::format("{} must be true or false", key));
        }
        return value.value_or(fallback);
    }

    /// @brief A new name for a buffer or a value: they're variables in the same shader.
    [[nodiscard]] std::string name(const toml::table& table, std::string_view what)
    {
        std::string value = text(table, "name", what, true);
        if (failed())
        {
            return value;
        }
        if (!isName(value))
        {
            problem(table.get("name"), std::format("\"{}\" can't be a name: letters, digits and _ only, and no digit "
                                                   "first",
                                                   value));
        }
        else if (std::ranges::find(c_reservedNames, std::string_view{value}) != c_reservedNames.end() ||
                 value.starts_with("meow2") || value.starts_with("Meow2"))
        {
            problem(table.get("name"), std::format("\"{}\" is taken by the shader language or the engine", value));
        }
        else if (std::ranges::find(m_names, value) != m_names.end())
        {
            problem(table.get("name"), std::format("there are two things called \"{}\"", value));
        }
        m_names.push_back(value);
        return value;
    }

    /// @brief The tables of a `[[key]]` list.
    [[nodiscard]] std::vector<const toml::table*> tables(const toml::table& root, std::string_view key)
    {
        std::vector<const toml::table*> out;
        const toml::node* node = root.get(key);
        if (node == nullptr)
        {
            return out;
        }
        const toml::array* list = node->as_array();
        if (list == nullptr)
        {
            problem(node, std::format("write [[{}]], with two brackets", key));
            return out;
        }
        for (const toml::node& entry : *list)
        {
            if (const toml::table* table = entry.as_table())
            {
                out.push_back(table);
            }
            else
            {
                problem(&entry, std::format("write [[{}]], with two brackets", key));
            }
        }
        return out;
    }

private:
    std::string_view m_path;
    std::string m_problem;
    std::vector<std::string> m_names;
};

std::optional<ComputeValueType> valueTypeOf(std::string_view name)
{
    for (const ComputeValueType type : {ComputeValueType::Float, ComputeValueType::Float2, ComputeValueType::Float3,
                                        ComputeValueType::Float4, ComputeValueType::Int})
    {
        if (computeValueTypeName(type) == name)
        {
            return type;
        }
    }
    return std::nullopt;
}

/// @brief What a buffer's numbers are for scripts, by a key of its.
ComputeRead readNumbers(Reader& read, const toml::table& table, std::string_view key)
{
    const std::string as = read.text(table, key, "a buffer", false);
    if (as.empty())
    {
        return ComputeRead::None;
    }
    const ComputeRead numbers = as == "float"  ? ComputeRead::Float
                                : as == "int"  ? ComputeRead::Int
                                : as == "uint" ? ComputeRead::UInt
                                               : ComputeRead::None;
    if (numbers == ComputeRead::None)
    {
        read.problem(table.get(key), std::format(R"({} must be "float", "int" or "uint")", key));
    }
    return numbers;
}

ComputeBuffer readBuffer(Reader& read, const toml::table& table)
{
    read.known(table, "a buffer", {"name", "stride", "count", "keep", "read", "write"});
    ComputeBuffer buffer;
    buffer.name = read.name(table, "a buffer");
    buffer.stride = read.whole(table, "stride", 4, c_maxComputeStride);
    buffer.count = read.whole(table, "count", 1, std::numeric_limits<std::int32_t>::max());
    buffer.keep = read.flag(table, "keep", true);
    if (buffer.stride % 4 != 0)
    {
        read.problem(table.get("stride"), "stride must be a multiple of 4");
    }
    if (std::uint64_t{buffer.stride} * buffer.count > c_maxComputeBytes)
    {
        read.problem(&table, std::format("\"{}\" is {} MB; a buffer can be {} MB", buffer.name,
                                         std::uint64_t{buffer.stride} * buffer.count / (1024 * 1024),
                                         c_maxComputeBytes / (1024 * 1024)));
    }
    buffer.write = readNumbers(read, table, "write");
    buffer.read = readNumbers(read, table, "read");
    if (buffer.read != ComputeRead::None &&
        std::uint64_t{buffer.stride} * buffer.count > std::uint64_t{c_maxComputeReadNumbers} * 4)
    {
        read.problem(table.get("read"), std::format("a buffer scripts read can hold {} numbers: count what they "
                                                    "need into a small one",
                                                    c_maxComputeReadNumbers));
    }
    return buffer;
}

ComputeValue readValue(Reader& read, const toml::table& table)
{
    read.known(table, "a value", {"name", "type", "count", "default"});
    ComputeValue value;
    value.name = read.name(table, "a value");
    const std::string typeName = read.text(table, "type", "a value", false);
    if (const std::optional<ComputeValueType> type = valueTypeOf(typeName.empty() ? "float" : typeName))
    {
        value.type = *type;
    }
    else
    {
        read.problem(table.get("type"), "type must be float, float2, float3, float4 or int");
    }
    value.count = read.whole(table, "count", 1, c_maxComputeNumbers);
    const std::size_t numbers = std::size_t{componentsOf(value.type)} * value.count;
    const toml::node* node = table.get("default");
    if (node == nullptr || numbers > c_maxComputeNumbers) // too many is reported for all values together
    {
        value.defaults.assign(std::min<std::size_t>(numbers, c_maxComputeNumbers), 0.0);
        return value;
    }
    const auto add = [&](const toml::node& entry)
    {
        const std::optional<double> number = entry.is_number() ? entry.value<double>() : std::nullopt;
        if (!number)
        {
            read.problem(&entry, "default must be a number or a list of numbers");
        }
        value.defaults.push_back(number.value_or(0.0));
    };
    if (const toml::array* list = node->as_array())
    {
        for (const toml::node& entry : *list)
        {
            add(entry);
        }
    }
    else
    {
        add(*node);
    }
    if (value.defaults.size() != numbers)
    {
        read.problem(node, std::format("the default of \"{}\" needs {} numbers, not {}", value.name, numbers,
                                       value.defaults.size()));
    }
    else if (const Result<void> fine = checkComputeNumbers(value, value.defaults); !fine)
    {
        read.problem(node, fine.error().message);
    }
    return value;
}

/// @brief The index of a buffer named in a step or the draw section.
std::optional<std::uint32_t> bufferOf(Reader& read, const ComputeProgram& program, const toml::table& table,
                                      std::string_view key)
{
    const std::string name = read.text(table, key, "it", false);
    const auto found = std::ranges::find(program.buffers, name, &ComputeBuffer::name);
    if (found == program.buffers.end())
    {
        read.problem(table.get(key), std::format("there's no buffer called \"{}\"", name));
        return std::nullopt;
    }
    return static_cast<std::uint32_t>(found - program.buffers.begin());
}

ComputeStep readStep(Reader& read, const ComputeProgram& program, const toml::table& table)
{
    read.known(table, "a step", {"entry", "over", "groups", "once"});
    ComputeStep step;
    step.entry = read.text(table, "entry", "a step", true);
    if (!read.failed() && !isName(step.entry))
    {
        read.problem(table.get("entry"), "entry must be the name of a function in the shader");
    }
    step.once = read.flag(table, "once", false);
    const toml::node* groups = table.get("groups");
    if (table.contains("over") == (groups != nullptr))
    {
        read.problem(&table, "a step needs either over (a buffer) or groups (how many thread groups)");
        return step;
    }
    if (groups == nullptr)
    {
        step.over = bufferOf(read, program, table, "over");
        return step;
    }
    const toml::array* list = groups->as_array();
    if (list == nullptr)
    {
        step.groups[0] = read.whole(*groups, "groups", c_maxComputeGroups);
        return step;
    }
    if (list->empty() || list->size() > step.groups.size())
    {
        read.problem(groups, "groups is one to three numbers");
        return step;
    }
    for (std::size_t axis = 0; axis < list->size(); ++axis)
    {
        step.groups[axis] = read.whole(*list->get(axis), "groups", c_maxComputeGroups);
    }
    return step;
}
} // namespace

Result<ComputeProgram> parseComputeProgram(std::string_view text, std::string_view path)
{
    const toml::parse_result parsed = toml::parse(text);
    if (!parsed)
    {
        return fail(ErrorCode::ParseError, std::format("{}:{}: error: {}", path, parsed.error().source().begin.line,
                                                       parsed.error().description()));
    }
    const toml::table& root = parsed.table();
    Reader read{path};
    const std::int64_t version = root["version"].value_or(std::int64_t{1});
    if (version < 1 || version > c_computeVersion)
    {
        return fail(ErrorCode::ParseError,
                    std::format("{}: error: version {} isn't supported (this engine reads up to {})", path, version,
                                c_computeVersion));
    }
    read.known(root, "the file", {"version", "shader", "buffer", "value", "step", "draw"});

    ComputeProgram program;
    program.shader = read.text(root, "shader", "the file", true);
    if (!read.failed() && !program.shader.ends_with(".hlsl"))
    {
        read.problem(root.get("shader"), "shader must be a .hlsl file, relative to this one");
    }
    // It's pasted into an #include: a quote or a line break would end it.
    if (program.shader.find_first_of("\"\n\r\\:") != std::string::npos || program.shader.starts_with('/'))
    {
        read.problem(root.get("shader"), "shader must be a path relative to this file, with / between folders");
    }
    for (const toml::table* table : read.tables(root, "buffer"))
    {
        program.buffers.push_back(readBuffer(read, *table));
    }
    for (const toml::table* table : read.tables(root, "value"))
    {
        program.values.push_back(readValue(read, *table));
    }
    for (const toml::table* table : read.tables(root, "step"))
    {
        program.steps.push_back(readStep(read, program, *table));
    }
    if (program.buffers.size() > c_maxComputeBuffers)
    {
        read.problem(root.get("buffer"), std::format("a program can have {} buffers", c_maxComputeBuffers));
    }
    if (program.steps.empty())
    {
        read.problem(nullptr, "it has no [[step]], so nothing would run");
    }
    if (program.steps.size() > c_maxComputeSteps)
    {
        read.problem(root.get("step"), std::format("a program can have {} steps", c_maxComputeSteps));
    }
    std::uint64_t numbers = 0;
    for (const ComputeValue& value : program.values)
    {
        numbers += std::uint64_t{componentsOf(value.type)} * value.count;
    }
    if (numbers > c_maxComputeNumbers)
    {
        read.problem(root.get("value"),
                     std::format("the values hold {} numbers; all together can hold {}", numbers, c_maxComputeNumbers));
    }
    if (const toml::node* node = root.get("draw"))
    {
        const toml::table* draw = node->as_table();
        if (draw == nullptr || !draw->contains("buffer"))
        {
            read.problem(node, "[draw] needs a buffer");
        }
        else
        {
            read.known(*draw, "[draw]", {"buffer"});
            program.draw = bufferOf(read, program, *draw, "buffer");
            if (program.draw && program.buffers[*program.draw].stride < c_computeInstanceBytes)
            {
                read.problem(draw->get("buffer"),
                             std::format("a drawn buffer's elements start with an Instance, so its stride is at least "
                                         "{}",
                                         c_computeInstanceBytes));
            }
        }
    }
    if (read.failed())
    {
        return Unexpected<Error>{read.error()};
    }
    return program;
}

std::uint32_t componentsOf(ComputeValueType type)
{
    switch (type)
    {
        case ComputeValueType::Float2:
            return 2;
        case ComputeValueType::Float3:
            return 3;
        case ComputeValueType::Float4:
            return 4;
        case ComputeValueType::Float:
        case ComputeValueType::Int:
            break;
    }
    return 1;
}

std::string_view computeValueTypeName(ComputeValueType type)
{
    switch (type)
    {
        case ComputeValueType::Float:
            return "float";
        case ComputeValueType::Float2:
            return "float2";
        case ComputeValueType::Float3:
            return "float3";
        case ComputeValueType::Float4:
            return "float4";
        case ComputeValueType::Int:
            return "int";
    }
    return "float";
}

Result<void> checkComputeNumbers(const ComputeValue& value, std::span<const double> numbers)
{
    const std::size_t wanted = std::size_t{componentsOf(value.type)} * value.count;
    if (numbers.size() != wanted)
    {
        return fail(ErrorCode::InvalidArgument,
                    std::format("{} needs {} numbers, not {}", value.name, wanted, numbers.size()));
    }
    for (const double number : numbers)
    {
        if (!std::isfinite(number) || std::abs(number) > static_cast<double>(std::numeric_limits<float>::max()))
        {
            return fail(ErrorCode::InvalidArgument, std::format("{} must be a number that fits a float", value.name));
        }
        if (value.type == ComputeValueType::Int &&
            (std::trunc(number) != number || std::abs(number) > double{std::numeric_limits<std::int32_t>::max()}))
        {
            return fail(ErrorCode::InvalidArgument, std::format("{} must be a whole number", value.name));
        }
    }
    return {};
}

Result<std::vector<double>> parseComputeNumbers(const ComputeValue& value, std::string_view text)
{
    std::vector<double> numbers;
    const auto skipSpaces = [&text]
    {
        text.remove_prefix(std::min(text.find_first_not_of(" \t\r\n"), text.size()));
    };
    while (true)
    {
        skipSpaces();
        double number = 0.0;
        const std::from_chars_result read = std::from_chars(text.data(), text.data() + text.size(), number);
        if (read.ec != std::errc{})
        {
            return fail(ErrorCode::InvalidArgument, std::format("{}: \"{}\" isn't a number", value.name, text));
        }
        numbers.push_back(number);
        text.remove_prefix(static_cast<std::size_t>(read.ptr - text.data()));
        skipSpaces();
        if (text.empty())
        {
            break;
        }
        if (text.front() != ',')
        {
            return fail(ErrorCode::InvalidArgument, std::format("{}: separate its numbers with commas", value.name));
        }
        text.remove_prefix(1);
    }
    if (Result<void> fine = checkComputeNumbers(value, numbers); !fine)
    {
        return Unexpected<Error>{fine.error()};
    }
    return numbers;
}

std::string computeNumbersText(std::span<const double> numbers)
{
    std::string out;
    for (const double number : numbers)
    {
        // As a float, which is what the shader gets: 0.1 rather than 0.10000000149011612.
        const auto single = static_cast<float>(number);
        const bool whole = std::trunc(number) == number && std::abs(number) < 1e15;
        out += out.empty() ? "" : ", ";
        out += whole ? std::format("{:.0f}", number) : std::format("{}", single);
    }
    return out;
}

std::uint32_t computeValueOffset(const ComputeProgram& program, std::size_t value)
{
    std::uint32_t offset = c_computeInputBytes;
    for (std::size_t i = 0; i < value; ++i)
    {
        offset += componentsOf(program.values[i].type) * program.values[i].count * 4;
    }
    return offset;
}

std::uint32_t computeInputsSize(const ComputeProgram& program)
{
    return computeValueOffset(program, program.values.size());
}

std::string computePrelude(const ComputeProgram& program)
{
    std::string values;
    for (const ComputeValue& value : program.values)
    {
        values += std::format("    {} {}{};\n", computeValueTypeName(value.type), value.name,
                              value.count > 1 ? std::format("[{}]", value.count) : std::string{});
    }
    std::string buffers;
    for (std::size_t i = 0; i < program.buffers.size(); ++i)
    {
        const ComputeBuffer& buffer = program.buffers[i];
        buffers += std::format("static Meow2Buffer<{}, {}, {}> {};\n", i, buffer.stride, buffer.count, buffer.name);
    }
    // Everything a shader reaches goes through the heap (the engine's bindless layout), so no binding needs declaring.
    // The constants start with the buffers' writable heap indices; the shader's Inputs follow them.
    return std::format(R"(// Made from a .m2compute file (ComputeProgram.cpp).
struct Meow2Push
{{
    uint unused0;
    uint unused1;
    uint unused2;
    uint constants;
}};
#ifdef __spirv__
[[vk::push_constant]] ConstantBuffer<Meow2Push> g_meow2;
#else
ConstantBuffer<Meow2Push> g_meow2 : register(b0);
#endif

struct Instance
{{
    float3 position;
    float scale;
    float4 rotation;
}};

struct Inputs
{{
    float time;
    float deltaTime;
    uint frame;
    uint seed;
    float3 origin;
    float meow2Padding;
{}}};

Inputs inputs()
{{
    ByteAddressBuffer constants = ResourceDescriptorHeap[g_meow2.constants];
    return constants.Load<Inputs>({});
}}

// 0 up to, but not including, 1: the same for the same two numbers.
float random(uint a, uint b)
{{
    uint state = (a * 1664525u + b * 1013904223u + 1u) * 747796405u + 2891336453u;
    state = ((state >> ((state >> 28u) + 4u)) ^ state) * 277803737u;
    return float(((state >> 22u) ^ state) >> 8u) / 16777216.0;
}}

RWByteAddressBuffer meow2Buffer(uint slot)
{{
    ByteAddressBuffer constants = ResourceDescriptorHeap[g_meow2.constants];
    RWByteAddressBuffer buffer = ResourceDescriptorHeap[constants.Load(slot * 4)];
    return buffer;
}}

// A buffer of the program. Elements past its end read as zero and aren't written.
template <uint Slot, uint Stride, uint Count>
struct Meow2Buffer
{{
    uint count()
    {{
        return Count;
    }}

    template <typename T>
    T read(uint element)
    {{
        typedef uint the_struct_is_not_as_large_as_the_buffers_stride[sizeof(T) == Stride ? 1 : -1];
        T value = (T)0;
        if (element < Count)
        {{
            RWByteAddressBuffer memory = meow2Buffer(Slot);
            value = memory.Load<T>(element * Stride);
        }}
        return value;
    }}

    template <typename T>
    void write(uint element, T value)
    {{
        typedef uint the_struct_is_not_as_large_as_the_buffers_stride[sizeof(T) == Stride ? 1 : -1];
        if (element < Count)
        {{
            RWByteAddressBuffer memory = meow2Buffer(Slot);
            memory.Store<T>(element * Stride, value);
        }}
    }}

    // Adds to a uint, safely from many threads at once, and returns what it was. `offset`: bytes into the element.
    uint add(uint element, uint amount, uint offset = 0)
    {{
        uint before = 0;
        if (element < Count && offset + 4 <= Stride)
        {{
            RWByteAddressBuffer memory = meow2Buffer(Slot);
            memory.InterlockedAdd(element * Stride + offset, amount, before);
        }}
        return before;
    }}

    // Replaces a uint, safely from many threads at once, and returns what it was.
    uint exchange(uint element, uint value, uint offset = 0)
    {{
        uint before = 0;
        if (element < Count && offset + 4 <= Stride)
        {{
            RWByteAddressBuffer memory = meow2Buffer(Slot);
            memory.InterlockedExchange(element * Stride + offset, value, before);
        }}
        return before;
    }}
}};

{}
#include "{}"
)",
                       values, c_computeBindingBytes, buffers, program.shader);
}

std::string computeMetaText(const ComputeProgram& program)
{
    std::string text;
    std::vector<std::string_view> entries;
    for (const ComputeStep& step : program.steps)
    {
        if (std::ranges::find(entries, step.entry) == entries.end())
        {
            entries.push_back(step.entry);
            text += std::format("[[entry]]\nname = \"{}\"\nstage = \"compute\"\n", step.entry);
        }
    }
    return text;
}

std::string computeShaderPath(const ComputeProgram& program, std::string_view programPath)
{
    const std::filesystem::path folder =
        std::filesystem::path{std::u8string{programPath.begin(), programPath.end()}}.parent_path();
    const std::u8string path =
        (folder / std::u8string{program.shader.begin(), program.shader.end()}).lexically_normal().generic_u8string();
    return {path.begin(), path.end()};
}

Result<std::array<std::uint32_t, 3>> computeGroupSize(std::span<const std::byte> spirv)
{
    constexpr std::uint32_t c_magic = 0x07230203;
    constexpr std::size_t c_headerWords = 5;
    constexpr std::uint32_t c_opExecutionMode = 16;
    constexpr std::uint32_t c_localSize = 17;
    std::vector<std::uint32_t> words(spirv.size() / 4);
    if (!words.empty()) // memcpy takes no null pointers, not even for nothing
    {
        std::memcpy(words.data(), spirv.data(), words.size() * 4);
    }
    if (words.size() < c_headerWords || words[0] != c_magic)
    {
        return fail(ErrorCode::ParseError, "not a SPIR-V module");
    }
    // After the header, each instruction's first word holds its length in words (high half) and what it is (low half).
    for (std::size_t at = c_headerWords; at < words.size();)
    {
        const std::size_t length = words[at] >> 16;
        if (length == 0 || at + length > words.size())
        {
            break;
        }
        if ((words[at] & 0xFFFF) == c_opExecutionMode && length == 6 && words[at + 2] == c_localSize)
        {
            return std::array{words[at + 3], words[at + 4], words[at + 5]};
        }
        at += length;
    }
    return fail(ErrorCode::ParseError, "the shader has no [numthreads]");
}

Result<std::array<std::uint32_t, 3>> computeGroups(const ComputeProgram& program, const ComputeStep& step,
                                                   const std::array<std::uint32_t, 3>& size)
{
    if (!step.over)
    {
        return step.groups;
    }
    if (size[0] == 0 || size[1] != 1 || size[2] != 1)
    {
        return fail(ErrorCode::InvalidArgument,
                    std::format("{} runs over a buffer, so write [numthreads(64, 1, 1)] above it", step.entry));
    }
    const std::uint32_t count = program.buffers[*step.over].count;
    const std::uint32_t groups = (count - 1) / size[0] + 1;
    if (groups > c_maxComputeGroups)
    {
        return fail(ErrorCode::InvalidArgument,
                    std::format("{}: [numthreads({}, 1, 1)] is too small for {} elements; use {} or more", step.entry,
                                size[0], count, (count - 1) / c_maxComputeGroups + 1));
    }
    return std::array{groups, 1U, 1U};
}
} // namespace Meow2::Assets
