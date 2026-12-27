/// @file
/// @brief LuaRuntime over Lua 5.4 and sol2 (LuaRuntime.h). The only file that includes them.

#include "Scripting/Lua/LuaRuntime.h"

#include <Meow2/Core/Assert.h>
#include <Meow2/Core/Memory/GlobalTracking.h>
#include <Meow2/Core/Memory/MemTag.h>

#include <sol/sol.hpp>

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <format>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace Meow2::Scripting
{
namespace
{
/// @brief The registry name of entities' metatable.
constexpr const char* c_entityType = "Meow2.Entity";

/// @brief Lua's allocator: everything under MemTag::Scripting (techstack §6), or the C heap without tracking.
///
/// Lua grows and shrinks blocks with one function: 0 bytes frees; `block` null makes a new one (then `oldSize` is a
/// type code, not a size). Lua assumes a shrink never fails, so a failed one keeps the old block.
void* luaAllocate(void* /*userData*/, void* block, std::size_t oldSize, std::size_t newSize)
{
    if constexpr (Memory::c_memoryTrackingAvailable)
    {
        if (newSize == 0)
        {
            if (block != nullptr)
            {
                Memory::globalTracker().deallocateUnsized(block);
            }
            return nullptr;
        }
        void* fresh = nullptr;
        try
        {
            fresh =
                Memory::globalTracker().allocateTagged(newSize, alignof(std::max_align_t), Memory::MemTag::Scripting);
        }
        catch (const std::bad_alloc&)
        {
            return block != nullptr && newSize <= oldSize ? block : nullptr; // Lua then raises "not enough memory"
        }
        if (block != nullptr)
        {
            std::memcpy(fresh, block, std::min(oldSize, newSize));
            Memory::globalTracker().deallocateUnsized(block);
        }
        return fresh;
    }
    else
    {
        if (newSize == 0)
        {
            std::free(block);
            return nullptr;
        }
        return std::realloc(block, newSize);
    }
}

/// @brief A Lua error object as text (it's usually a string already).
std::string errorText(lua_State* state, int index)
{
    std::size_t length = 0;
    const char* text = luaL_tolstring(state, index, &length);
    std::string result{text, length};
    lua_pop(state, 1); // luaL_tolstring pushed its result
    return result;
}

/// @brief Pushes an entity: a userdata with the entities' metatable, or nil for none.
void pushEntity(lua_State* state, ScriptEntity entity)
{
    if (entity.entity == entt::null)
    {
        lua_pushnil(state);
        return;
    }
    auto* slot = static_cast<ScriptEntity*>(lua_newuserdatauv(state, sizeof(ScriptEntity), 0));
    *slot = entity;
    luaL_setmetatable(state, c_entityType);
}

/// @brief Pushes a value from the engine.
void pushValue(lua_State* state, const ScriptValue& value)
{
    luaL_checkstack(state, 8, "a value is nested too deeply"); // records in records recurse
    std::visit(
        [state](const auto& held)
        {
            using T = std::decay_t<decltype(held)>;
            if constexpr (std::is_same_v<T, std::monostate>)
            {
                lua_pushnil(state);
            }
            else if constexpr (std::is_same_v<T, bool>)
            {
                lua_pushboolean(state, held ? 1 : 0);
            }
            else if constexpr (std::is_same_v<T, std::int64_t>)
            {
                lua_pushinteger(state, static_cast<lua_Integer>(held));
            }
            else if constexpr (std::is_same_v<T, double>)
            {
                lua_pushnumber(state, held);
            }
            else if constexpr (std::is_same_v<T, std::string>)
            {
                lua_pushlstring(state, held.data(), held.size());
            }
            else if constexpr (std::is_same_v<T, ScriptEntity>)
            {
                pushEntity(state, held);
            }
            else if constexpr (std::is_same_v<T, ScriptRecord>) // a table by field names
            {
                lua_createtable(state, 0, static_cast<int>(held.fields.size()));
                for (const ScriptField& field : held.fields)
                {
                    lua_pushlstring(state, field.name.data(), field.name.size());
                    pushValue(state, field.value);
                    lua_rawset(state, -3);
                }
            }
            else // lists: 1-based arrays
            {
                lua_createtable(state, static_cast<int>(held.size()), 0);
                for (std::size_t i = 0; i < held.size(); ++i)
                {
                    pushValue(state, ScriptValue{held[i]});
                    lua_rawseti(state, -2, static_cast<lua_Integer>(i + 1));
                }
            }
        },
        value);
}

/// @brief A list of numbers from named fields (`{x = 1, y = 2}`), in order, until the first missing one.
std::vector<double> namedNumbers(lua_State* state, int index, std::initializer_list<const char*> names)
{
    std::vector<double> numbers;
    for (const char* name : names)
    {
        const int type = lua_getfield(state, index, name);
        if (type != LUA_TNUMBER)
        {
            lua_pop(state, 1);
            break;
        }
        numbers.push_back(lua_tonumber(state, -1));
        lua_pop(state, 1);
    }
    return numbers;
}

/// @brief How deep tables in tables may go: past any real use, and an end for a table that holds itself.
constexpr int c_deepestTable = 32;

Result<ScriptValue> toValue(lua_State* state, int index, int depth = 0);

/// @brief How many keys a table has, of any kind.
std::size_t keyCount(lua_State* state, int index)
{
    std::size_t count = 0;
    lua_pushnil(state);
    while (lua_next(state, index) != 0)
    {
        lua_pop(state, 1); // the value; the key stays for lua_next
        ++count;
    }
    return count;
}

/// @brief A record table's fields, sorted by name (Lua's table order isn't defined, the engine's is).
Result<ScriptValue> recordValue(lua_State* state, int index, int depth)
{
    if (depth > c_deepestTable || lua_checkstack(state, 8) == 0)
    {
        return fail(ErrorCode::InvalidArgument,
                    std::format("tables are more than {} deep (does one hold itself?)", c_deepestTable));
    }
    ScriptRecord record;
    lua_pushnil(state);
    while (lua_next(state, index) != 0)
    {
        if (lua_type(state, -2) != LUA_TSTRING)
        {
            lua_pop(state, 2);
            return fail(ErrorCode::InvalidArgument, "a record's fields must be named");
        }
        Result<ScriptValue> value = toValue(state, -1, depth + 1);
        if (!value)
        {
            lua_pop(state, 2);
            return value;
        }
        // lua_tolstring on a key that's a string doesn't change it, so lua_next can go on.
        std::size_t size = 0;
        const char* name = lua_tolstring(state, -2, &size);
        record.fields.push_back(ScriptField{.name = std::string{name, size}, .value = std::move(*value)});
        lua_pop(state, 1);
    }
    std::ranges::sort(record.fields, {}, &ScriptField::name);
    return record;
}

/// @brief A Lua list of tables as records.
Result<ScriptValue> recordsValue(lua_State* state, int index, std::size_t length, int depth)
{
    std::vector<ScriptRecord> records;
    records.reserve(length);
    for (std::size_t i = 1; i <= length; ++i)
    {
        const int type = lua_rawgeti(state, index, static_cast<lua_Integer>(i));
        Result<ScriptValue> record =
            type == LUA_TTABLE
                ? recordValue(state, lua_absindex(state, -1), depth + 1)
                : fail(ErrorCode::InvalidArgument, std::format("a list must hold only records (item {} isn't)", i));
        lua_pop(state, 1);
        if (!record)
        {
            return record;
        }
        records.push_back(std::get<ScriptRecord>(std::move(*record)));
    }
    return records;
}

/// @brief A Lua table as a list: numbers, texts or records (an array), a vector or colour by field names (exactly x, y,
///        z, w or r, g, b, a from the first on), or a record (any other names, options such as
///        `{bus = "ui", volume = 0.5}`).
Result<ScriptValue> tableValue(lua_State* state, int index, int depth)
{
    const auto length = static_cast<std::size_t>(lua_rawlen(state, index));
    const std::size_t keys = keyCount(state, index);
    if (length == 0)
    {
        if (keys == 0)
        {
            return std::vector<double>{}; // empty: callApi() takes it for an empty list of any kind, or a record
        }
        // Every field must be one of the vector's: {x = 1, name = "a"} is a record.
        if (std::vector<double> xyzw = namedNumbers(state, index, {"x", "y", "z", "w"}); xyzw.size() == keys)
        {
            return xyzw;
        }
        if (std::vector<double> rgba = namedNumbers(state, index, {"r", "g", "b", "a"}); rgba.size() == keys)
        {
            return rgba;
        }
        return recordValue(state, index, depth);
    }
    if (keys != length)
    {
        // Passing only the list would lose the rest without a word (from a saved game, too).
        return fail(ErrorCode::InvalidArgument, "a table must be a list or have named fields, not both");
    }
    lua_rawgeti(state, index, 1);
    const int first = lua_type(state, -1);
    lua_pop(state, 1);
    if (first == LUA_TTABLE)
    {
        return recordsValue(state, index, length, depth);
    }
    const bool texts = first == LUA_TSTRING;
    std::vector<double> numbers;
    std::vector<std::string> strings;
    for (std::size_t i = 1; i <= length; ++i)
    {
        const int type = lua_rawgeti(state, index, static_cast<lua_Integer>(i));
        if (texts ? type != LUA_TSTRING : type != LUA_TNUMBER)
        {
            lua_pop(state, 1);
            return fail(ErrorCode::InvalidArgument,
                        std::format("a list must hold only {} (item {} doesn't)", texts ? "texts" : "numbers", i));
        }
        if (texts)
        {
            std::size_t size = 0;
            const char* text = lua_tolstring(state, -1, &size);
            strings.emplace_back(text, size);
        }
        else
        {
            numbers.push_back(lua_tonumber(state, -1));
        }
        lua_pop(state, 1);
    }
    return texts ? ScriptValue{std::move(strings)} : ScriptValue{std::move(numbers)};
}

/// @brief A Lua value as a value for the engine.
Result<ScriptValue> toValue(lua_State* state, int index, int depth)
{
    switch (lua_type(state, index))
    {
        case LUA_TNIL:
        case LUA_TNONE:
            return ScriptValue{};
        case LUA_TBOOLEAN:
            return lua_toboolean(state, index) != 0;
        case LUA_TNUMBER:
            if (lua_isinteger(state, index) != 0)
            {
                return static_cast<std::int64_t>(lua_tointeger(state, index));
            }
            return static_cast<double>(lua_tonumber(state, index));
        case LUA_TSTRING:
        {
            std::size_t size = 0;
            const char* text = lua_tolstring(state, index, &size);
            return std::string{text, size};
        }
        case LUA_TUSERDATA:
            if (const auto* entity = static_cast<const ScriptEntity*>(luaL_testudata(state, index, c_entityType)))
            {
                return *entity;
            }
            break;
        case LUA_TTABLE:
            return tableValue(state, lua_absindex(state, index), depth);
        default:
            break;
    }
    return fail(ErrorCode::InvalidArgument,
                std::format("a {} can't be passed to the engine", luaL_typename(state, index)));
}
} // namespace

/// @brief A loaded script: the metatable its instances share (its `__index` is the script's module). Plain data.
struct LuaModule
{
    sol::table meta;  ///< `{__index = module}`; load() replaces `__index`.
    std::string path; ///< For messages.
};

/// @brief One instance: its table and its script. Plain data.
struct LuaInstance
{
    sol::table self; ///< `{entity = ...}`, with its script's metatable.
    AssetId script;  ///< Its script.
};

/// @brief The state and what lives in it. Declared in this order so the references go before the state.
struct LuaRuntime::Impl
{
    /// @brief The state, sandboxed, with the API bound (none without a context: describe()).
    Impl(ApiContext* apiContext, ReadScriptFile reader);

    /// @brief Calls an API function from Lua (a C closure: the Impl and the function are its upvalues).
    static int dispatch(lua_State* state);
    /// @brief `print(...)`: the arguments as text, tab-separated, to the log.
    static int print(lua_State* state);
    /// @brief `require(path)` (a C closure: the Impl is its upvalue).
    static int require(lua_State* state);
    /// @brief describe()'s instruction count hook: raises an error once the budget is spent.
    static void countHook(lua_State* state, lua_Debug* debug);

    /// @brief Runs a chunk and leaves what it returned on the stack.
    /// @return Nothing, or the syntax or runtime error (nothing pushed then).
    Result<void> run(std::string_view path, std::string_view text);

    /// @brief Calls a function of an instance and leaves `results` values on the stack.
    /// @return Whether it has the function (false: nothing is pushed), or the error it raised (nothing pushed).
    Result<bool> invoke(std::uint32_t instance, std::string_view function, std::span<const ScriptValue> arguments,
                        int results);

    ApiContext* context; ///< Null in describe(): no API, `print` says nothing.
    ReadScriptFile readFile;
    sol::state lua;
    std::unordered_map<AssetId, LuaModule> modules;
    std::unordered_map<std::uint32_t, LuaInstance> instances;
    std::uint32_t nextInstance = 1;
    sol::table required;                                             ///< What each required path returned.
    std::vector<std::string> loading;                                ///< Required files running now (finds cycles).
    std::map<std::string, std::optional<std::string>> requiredTexts; ///< Their texts as read; nothing: unreadable.
    long long budget = 0; ///< describe(): instructions left before the top level counts as an endless loop.
};

namespace
{
/// @brief How many instructions describe() lets a script's top level (and what it requires) run.
constexpr long long c_describeBudget = 10'000'000;
/// @brief How often the count hook runs, in instructions.
constexpr int c_hookInterval = 1000;

/// @brief The path `require(name)` means from a file: relative to that file's folder, inside its mount (the first
///        segment), `.lua` added when the last segment has no extension.
Result<std::string> resolvePath(std::string_view from, std::string_view name)
{
    if (name.empty() || name.front() == '/' || name.front() == '\\' || name.find(':') != std::string_view::npos)
    {
        return fail(ErrorCode::InvalidArgument,
                    std::format("require \"{}\": give a path relative to the requiring file", name));
    }
    std::vector<std::string> segments;
    const auto split = [&segments](std::string_view text, bool folderOnly)
    {
        std::string segment;
        for (const char c : text)
        {
            if (c == '/' || c == '\\')
            {
                segments.push_back(std::move(segment));
                segment.clear();
            }
            else
            {
                segment += c;
            }
        }
        if (!folderOnly)
        {
            segments.push_back(std::move(segment));
        }
    };
    split(from, true); // the requiring file's folders
    std::vector<std::string> folders = std::move(segments);
    segments.clear();
    split(name, false);
    for (std::string& segment : segments)
    {
        if (segment.empty() || segment == ".")
        {
            continue;
        }
        if (segment == "..")
        {
            if (folders.size() <= 1) // the mount itself stays
            {
                return fail(ErrorCode::InvalidArgument, std::format("require \"{}\": goes above its mount", name));
            }
            folders.pop_back();
            continue;
        }
        folders.push_back(std::move(segment));
    }
    if (folders.empty())
    {
        return fail(ErrorCode::InvalidArgument, std::format("require \"{}\": names no file", name));
    }
    if (folders.back().find('.') == std::string::npos)
    {
        folders.back() += ".lua";
    }
    std::string path;
    for (const std::string& folder : folders)
    {
        if (!path.empty())
        {
            path += '/';
        }
        path += folder;
    }
    return path;
}

/// @brief The path of the Lua function `level` steps up the stack (its chunk is named `@path`), or "".
std::string callerPath(lua_State* state, int level)
{
    lua_Debug debug{};
    if (lua_getstack(state, level, &debug) == 0 || lua_getinfo(state, "S", &debug) == 0 || debug.source == nullptr ||
        debug.source[0] != '@')
    {
        return {};
    }
    return std::string{debug.source + 1};
}

/// @brief A property's value: a flag, number, text or non-empty list of numbers at `index`; nothing otherwise.
std::optional<ScriptValue> propertyValue(lua_State* state, int index)
{
    switch (lua_type(state, index))
    {
        case LUA_TBOOLEAN:
        case LUA_TNUMBER:
        case LUA_TSTRING:
        {
            Result<ScriptValue> value = toValue(state, index);
            return value ? std::optional<ScriptValue>{std::move(*value)} : std::nullopt;
        }
        case LUA_TTABLE:
        {
            if (lua_rawlen(state, index) == 0)
            {
                return std::nullopt;
            }
            Result<ScriptValue> value = tableValue(state, lua_absindex(state, index), 0);
            if (value && std::holds_alternative<std::vector<double>>(*value))
            {
                return std::move(*value);
            }
            return std::nullopt;
        }
        default:
            return std::nullopt;
    }
}
} // namespace

LuaRuntime::Impl::Impl(ApiContext* apiContext, ReadScriptFile reader)
    : context(apiContext)
    , readFile(std::move(reader))
    , lua(sol::default_at_panic, &luaAllocate, nullptr)
{
    lua.open_libraries(sol::lib::base, sol::lib::coroutine, sol::lib::string, sol::lib::table, sol::lib::math,
                       sol::lib::utf8);
    // The sandbox: no code from files or strings (and no bytecode, which can crash the VM on purpose).
    for (const char* unsafe : {"dofile", "loadfile", "load"})
    {
        lua[unsafe] = sol::lua_nil;
    }
    required = lua.create_table();
    lua_State* state = lua.lua_state();
    // The hook has no upvalues: it finds the Impl in the state's extra space (LUA_EXTRASPACE, a pointer's size).
    *static_cast<Impl**>(lua_getextraspace(state)) = this;
    lua_pushlightuserdata(state, this);
    lua_pushcclosure(state, &Impl::print, 1);
    lua_setglobal(state, "print");
    lua_pushlightuserdata(state, this);
    lua_pushcclosure(state, &Impl::require, 1);
    lua_setglobal(state, "require");
    if (context == nullptr)
    {
        return; // describe(): the script's top level only, which shouldn't call the API
    }

    // Entities: a userdata holding the handle, compared by handle; its methods are the `entity` module's functions.
    luaL_newmetatable(state, c_entityType);
    lua_newtable(state); // the methods, as __index
    for (const ApiFunction& function : scriptApi())
    {
        if (function.module != "entity")
        {
            continue;
        }
        lua_pushlightuserdata(state, this);
        lua_pushlightuserdata(state, const_cast<ApiFunction*>(&function)); // read-only: dispatch takes it as const
        lua_pushcclosure(state, &Impl::dispatch, 2);
        lua_setfield(state, -2, std::string{function.name}.c_str());
    }
    lua_setfield(state, -2, "__index");
    lua_pushcfunction(state,
                      [](lua_State* s) -> int
                      {
                          const auto* a = static_cast<const ScriptEntity*>(luaL_checkudata(s, 1, c_entityType));
                          const auto* b = static_cast<const ScriptEntity*>(luaL_checkudata(s, 2, c_entityType));
                          lua_pushboolean(s, *a == *b ? 1 : 0);
                          return 1;
                      });
    lua_setfield(state, -2, "__eq");
    lua_pushcfunction(state,
                      [](lua_State* s) -> int
                      {
                          const auto* entity = static_cast<const ScriptEntity*>(luaL_checkudata(s, 1, c_entityType));
                          const std::string text =
                              std::format("Entity({})", static_cast<std::uint32_t>(entt::to_integral(entity->entity)));
                          lua_pushlstring(s, text.data(), text.size());
                          return 1;
                      });
    lua_setfield(state, -2, "__tostring");
    lua_pop(state, 1); // the metatable stays in the registry

    // The other modules: global tables of functions.
    for (const ApiFunction& function : scriptApi())
    {
        if (function.module == "entity")
        {
            continue;
        }
        const std::string module{function.module};
        if (lua_getglobal(state, module.c_str()) != LUA_TTABLE)
        {
            lua_pop(state, 1);
            lua_newtable(state);
            lua_pushvalue(state, -1);
            lua_setglobal(state, module.c_str());
        }
        lua_pushlightuserdata(state, this);
        lua_pushlightuserdata(state, const_cast<ApiFunction*>(&function));
        lua_pushcclosure(state, &Impl::dispatch, 2);
        lua_setfield(state, -2, std::string{function.name}.c_str());
        lua_pop(state, 1);
    }
}

int LuaRuntime::Impl::dispatch(lua_State* state)
{
    auto* impl = static_cast<Impl*>(lua_touserdata(state, lua_upvalueindex(1)));
    const auto* function = static_cast<const ApiFunction*>(lua_touserdata(state, lua_upvalueindex(2)));
    std::string error;
    {
        const int count = lua_gettop(state);
        std::vector<ScriptValue> arguments;
        arguments.reserve(static_cast<std::size_t>(count));
        for (int i = 1; i <= count && error.empty(); ++i)
        {
            // Where a record is wanted a table with names is one, also {x = 1}, which is a vector elsewhere.
            const auto param = static_cast<std::size_t>(i - 1);
            const bool record = param < function->params.size() && function->params[param].kind == ValueKind::Record &&
                                lua_istable(state, i) && lua_rawlen(state, i) == 0;
            Result<ScriptValue> value = record ? recordValue(state, i, 0) : toValue(state, i);
            if (value)
            {
                arguments.push_back(std::move(*value));
            }
            else
            {
                error =
                    std::format("{}.{}: argument {}: {}", function->module, function->name, i, value.error().message);
            }
        }
        if (error.empty())
        {
            Result<ScriptValue> result = callApi(*function, *impl->context, arguments);
            if (result)
            {
                pushValue(state, *result);
                return 1;
            }
            error = result.error().message;
        }
    }
    // Raised with the script's position (luaL_error adds the calling line). Lua is built as C++, so this throws and
    // `error` is destroyed on the way out.
    return luaL_error(state, "%s", error.c_str());
}

int LuaRuntime::Impl::print(lua_State* state)
{
    auto* impl = static_cast<Impl*>(lua_touserdata(state, lua_upvalueindex(1)));
    if (impl->context == nullptr)
    {
        return 0; // describe(): nowhere to print
    }
    std::string line;
    const int count = lua_gettop(state);
    for (int i = 1; i <= count; ++i)
    {
        if (i > 1)
        {
            line += '\t';
        }
        std::size_t length = 0;
        const char* text = luaL_tolstring(state, i, &length);
        line.append(text, length);
        lua_pop(state, 1);
    }
    MEOW2_LOG_INFO(impl->context->log, "{}: {}", impl->context->script, line);
    return 0;
}

int LuaRuntime::Impl::require(lua_State* state)
{
    auto* impl = static_cast<Impl*>(lua_touserdata(state, lua_upvalueindex(1)));
    std::size_t length = 0;
    const char* name = luaL_checklstring(state, 1, &length);
    std::string error;
    {
        // Relative to the file of the function calling require (level 1).
        Result<std::string> path = resolvePath(callerPath(state, 1), std::string_view{name, length});
        if (!path)
        {
            error = path.error().message;
        }
        else
        {
            impl->required.push(); // [name, required]
            if (lua_getfield(state, -1, path->c_str()) != LUA_TNIL)
            {
                return 1; // run before: the same value
            }
            lua_pop(state, 2);
            if (std::ranges::find(impl->loading, *path) != impl->loading.end())
            {
                error = std::format("require \"{}\": {} requires itself (through the files it requires)",
                                    std::string_view{name, length}, *path);
            }
            else
            {
                Result<std::string> text =
                    impl->readFile ? impl->readFile(*path)
                                   : Result<std::string>{fail(ErrorCode::Unsupported, "this app reads no files")};
                if (!text)
                {
                    impl->requiredTexts[*path] = std::nullopt; // its appearing later counts as a change
                    error = std::format("require \"{}\": {}", std::string_view{name, length}, text.error().message);
                }
                else
                {
                    impl->requiredTexts[*path] = *text;
                    impl->loading.push_back(*path);
                    Result<void> ran = impl->run(*path, *text);
                    impl->loading.pop_back();
                    if (!ran)
                    {
                        // Its own error, with its own path and line.
                        lua_pushlstring(state, ran.error().message.data(), ran.error().message.size());
                        return lua_error(state);
                    }
                    if (lua_isnil(state, -1))
                    {
                        lua_pop(state, 1);
                        lua_pushboolean(state, 1); // as Lua's require: "ran" is remembered too
                    }
                    impl->required.push();
                    lua_pushvalue(state, -2);
                    lua_setfield(state, -2, path->c_str());
                    lua_pop(state, 1); // required
                    return 1;
                }
            }
        }
    }
    // luaL_error adds the requiring line. Lua is built as C++, so this throws and `error` is destroyed on the way out.
    return luaL_error(state, "%s", error.c_str());
}

void LuaRuntime::Impl::countHook(lua_State* state, lua_Debug* /*debug*/)
{
    Impl* impl = *static_cast<Impl**>(lua_getextraspace(state));
    impl->budget -= c_hookInterval;
    if (impl->budget <= 0)
    {
        luaL_error(state, "ran too long without returning (an endless loop?)");
    }
}

Result<void> LuaRuntime::Impl::run(std::string_view path, std::string_view text)
{
    lua_State* state = lua.lua_state();
    // "@path": Lua names the chunk after the file, so every error says `path:line:`.
    const std::string chunk = std::format("@{}", path);
    if (luaL_loadbufferx(state, text.data(), text.size(), chunk.c_str(), "t") != LUA_OK)
    {
        std::string message = errorText(state, -1);
        lua_pop(state, 1);
        return fail(ErrorCode::ParseError, std::move(message));
    }
    if (lua_pcall(state, 0, 1, 0) != LUA_OK)
    {
        std::string message = errorText(state, -1);
        lua_pop(state, 1);
        return fail(ErrorCode::InvalidArgument, std::move(message));
    }
    return {};
}

LuaRuntime::LuaRuntime(ApiContext& context, ReadScriptFile readFile)
    : m_impl(std::make_unique<Impl>(&context, std::move(readFile)))
{
}

LuaRuntime::~LuaRuntime() = default;

Result<void> LuaRuntime::load(AssetId script, std::string_view path, std::string_view text)
{
    lua_State* state = m_impl->lua.lua_state();
    if (Result<void> ran = m_impl->run(path, text); !ran)
    {
        return ran;
    }
    if (!lua_istable(state, -1))
    {
        const std::string type = luaL_typename(state, -1);
        lua_pop(state, 1);
        return fail(ErrorCode::InvalidArgument,
                    std::format("{}: a script must return a table of functions (this one returns {})", path, type));
    }
    sol::table module{state, -1};
    lua_pop(state, 1);
    auto [found, added] = m_impl->modules.try_emplace(script);
    if (added)
    {
        found->second.meta = m_impl->lua.create_table();
    }
    found->second.meta["__index"] = module;
    found->second.path = path;
    return {};
}

Result<std::uint32_t> LuaRuntime::instantiate(AssetId script, entt::entity entity)
{
    const auto module = m_impl->modules.find(script);
    if (module == m_impl->modules.end())
    {
        return fail(ErrorCode::NotFound, "the script isn't loaded");
    }
    lua_State* state = m_impl->lua.lua_state();
    sol::table self = m_impl->lua.create_table();
    self.push();
    pushEntity(state, ScriptEntity{entity});
    lua_setfield(state, -2, "entity");
    lua_pop(state, 1);
    self[sol::metatable_key] = module->second.meta;
    const std::uint32_t handle = m_impl->nextInstance++;
    m_impl->instances.emplace(handle, LuaInstance{.self = std::move(self), .script = script});
    return handle;
}

Result<void> LuaRuntime::call(std::uint32_t instance, ScriptPhase phase)
{
    if (phase == ScriptPhase::FixedUpdate || phase == ScriptPhase::Update)
    {
        const ScriptValue delta{static_cast<double>(m_impl->context->delta)};
        return call(instance, scriptPhaseFunction(phase), std::span{&delta, 1});
    }
    return call(instance, scriptPhaseFunction(phase), {});
}

Result<void> LuaRuntime::call(std::uint32_t instance, std::string_view function, std::span<const ScriptValue> arguments)
{
    const Result<bool> called = m_impl->invoke(instance, function, arguments, 0);
    return called ? Result<void>{} : Result<void>{Unexpected<Error>{called.error()}};
}

Result<std::optional<ScriptValue>> LuaRuntime::callForValue(std::uint32_t instance, std::string_view function,
                                                            std::span<const ScriptValue> arguments)
{
    const Result<bool> called = m_impl->invoke(instance, function, arguments, 1);
    if (!called)
    {
        return Unexpected<Error>{called.error()};
    }
    if (!*called)
    {
        return std::optional<ScriptValue>{};
    }
    lua_State* state = m_impl->lua.lua_state();
    Result<ScriptValue> value = toValue(state, -1);
    lua_pop(state, 1);
    if (!value)
    {
        const auto module = m_impl->modules.find(m_impl->instances.at(instance).script);
        return fail(value.error().code,
                    std::format("{}: what {} returned: {}",
                                module != m_impl->modules.end() ? module->second.path : std::string{}, function,
                                value.error().message));
    }
    return std::optional<ScriptValue>{std::move(*value)};
}

Result<bool> LuaRuntime::Impl::invoke(std::uint32_t instance, std::string_view function,
                                      std::span<const ScriptValue> arguments, int results)
{
    const auto found = instances.find(instance);
    if (found == instances.end())
    {
        return fail(ErrorCode::NotFound, "no such instance");
    }
    lua_State* state = lua.lua_state();
    const std::string name{function};
    found->second.self.push();                              // [self]
    const int type = lua_getfield(state, -1, name.c_str()); // [self, fn] (through the module)
    if (type == LUA_TNIL)
    {
        lua_pop(state, 2);
        return false;
    }
    if (type != LUA_TFUNCTION)
    {
        lua_pop(state, 2);
        const auto module = modules.find(found->second.script);
        return fail(ErrorCode::InvalidArgument,
                    std::format("{}: {} is a {}, not a function",
                                module != modules.end() ? module->second.path : std::string{}, name,
                                lua_typename(state, type)));
    }
    lua_pushvalue(state, -2); // self
    for (const ScriptValue& argument : arguments)
    {
        pushValue(state, argument);
    }
    if (lua_pcall(state, static_cast<int>(arguments.size()) + 1, results, 0) != LUA_OK)
    {
        std::string message = errorText(state, -1);
        lua_pop(state, 2); // the error, self
        return fail(ErrorCode::Unknown, std::move(message));
    }
    lua_remove(state, -1 - results); // self, under the results
    return true;
}

std::optional<ScriptValue> LuaRuntime::moduleValue(AssetId script, std::string_view name) const
{
    const auto module = m_impl->modules.find(script);
    if (module == m_impl->modules.end())
    {
        return std::nullopt;
    }
    lua_State* state = m_impl->lua.lua_state();
    module->second.meta.push();         // [meta]
    lua_getfield(state, -1, "__index"); // [meta, module]
    lua_pushlstring(state, name.data(), name.size());
    lua_rawget(state, -2); // [meta, module, value]
    std::optional<ScriptValue> value = propertyValue(state, -1);
    lua_pop(state, 3);
    return value;
}

void LuaRuntime::setField(std::uint32_t instance, std::string_view name, const ScriptValue& value)
{
    const auto found = m_impl->instances.find(instance);
    if (found == m_impl->instances.end())
    {
        return;
    }
    lua_State* state = m_impl->lua.lua_state();
    found->second.self.push();
    lua_pushlstring(state, name.data(), name.size());
    pushValue(state, value);
    lua_rawset(state, -3);
    lua_pop(state, 1);
}

bool LuaRuntime::dropChangedRequires()
{
    bool changed = false;
    for (const auto& [path, text] : m_impl->requiredTexts)
    {
        Result<std::string> now =
            m_impl->readFile ? m_impl->readFile(path) : Result<std::string>{fail(ErrorCode::Unsupported)};
        const std::optional<std::string> current = now ? std::optional<std::string>{std::move(*now)} : std::nullopt;
        if (current != text)
        {
            changed = true;
            break;
        }
    }
    if (changed)
    {
        m_impl->required = m_impl->lua.create_table();
        m_impl->requiredTexts.clear();
    }
    return changed;
}

Result<std::vector<ScriptProperty>> LuaRuntime::describe(std::string_view path, std::string_view text,
                                                         const ReadScriptFile& readFile)
{
    Impl impl{nullptr, readFile};
    lua_State* state = impl.lua.lua_state();
    impl.budget = c_describeBudget;
    lua_sethook(state, &Impl::countHook, LUA_MASKCOUNT, c_hookInterval);
    if (Result<void> ran = impl.run(path, text); !ran)
    {
        return fail(ran.error().code, ran.error().message);
    }
    lua_sethook(state, nullptr, 0, 0);
    if (!lua_istable(state, -1))
    {
        const std::string type = luaL_typename(state, -1);
        lua_pop(state, 1);
        return fail(ErrorCode::InvalidArgument,
                    std::format("{}: a script must return a table of functions (this one returns {})", path, type));
    }
    std::vector<ScriptProperty> properties;
    lua_pushnil(state);              // [module, nil]: lua_next starts from nil
    while (lua_next(state, -2) != 0) // [module, key, value]
    {
        if (lua_type(state, -2) == LUA_TSTRING)
        {
            std::size_t size = 0;
            const char* key = lua_tolstring(state, -2, &size);
            const std::string_view name{key, size};
            if (!name.empty() && name.front() != '_')
            {
                if (std::optional<ScriptValue> value = propertyValue(state, -1))
                {
                    properties.push_back(ScriptProperty{.name = std::string{name}, .value = std::move(*value)});
                }
            }
        }
        lua_pop(state, 1); // the value; the key stays for lua_next
    }
    lua_pop(state, 1);
    std::ranges::sort(properties, {}, &ScriptProperty::name);
    return properties;
}

void LuaRuntime::release(std::uint32_t instance)
{
    m_impl->instances.erase(instance);
}

std::size_t LuaRuntime::usedBytes() const
{
    lua_State* state = m_impl->lua.lua_state();
    return static_cast<std::size_t>(lua_gc(state, LUA_GCCOUNT, 0)) * 1024U +
           static_cast<std::size_t>(lua_gc(state, LUA_GCCOUNTB, 0));
}
} // namespace Meow2::Scripting
