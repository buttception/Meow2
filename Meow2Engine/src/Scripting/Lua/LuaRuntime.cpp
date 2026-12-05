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
#include <string>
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

/// @brief A Lua table as a list: numbers or texts (an array), or a vector or colour by field names.
Result<ScriptValue> tableValue(lua_State* state, int index)
{
    const auto length = static_cast<std::size_t>(lua_rawlen(state, index));
    if (length == 0)
    {
        if (std::vector<double> xyzw = namedNumbers(state, index, {"x", "y", "z", "w"}); !xyzw.empty())
        {
            return xyzw;
        }
        if (std::vector<double> rgba = namedNumbers(state, index, {"r", "g", "b", "a"}); !rgba.empty())
        {
            return rgba;
        }
        return std::vector<double>{}; // empty: callApi() takes it for an empty list of either kind
    }
    lua_rawgeti(state, index, 1);
    const bool texts = lua_type(state, -1) == LUA_TSTRING;
    lua_pop(state, 1);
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
Result<ScriptValue> toValue(lua_State* state, int index)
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
            return tableValue(state, lua_absindex(state, index));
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
    /// @brief The state, sandboxed, with the API bound.
    explicit Impl(ApiContext& apiContext);

    /// @brief Calls an API function from Lua (a C closure: the Impl and the function are its upvalues).
    static int dispatch(lua_State* state);
    /// @brief `print(...)`: the arguments as text, tab-separated, to the log.
    static int print(lua_State* state);

    ApiContext& context;
    sol::state lua;
    std::unordered_map<AssetId, LuaModule> modules;
    std::unordered_map<std::uint32_t, LuaInstance> instances;
    std::uint32_t nextInstance = 1;
};

LuaRuntime::Impl::Impl(ApiContext& apiContext)
    : context(apiContext)
    , lua(sol::default_at_panic, &luaAllocate, nullptr)
{
    lua.open_libraries(sol::lib::base, sol::lib::coroutine, sol::lib::string, sol::lib::table, sol::lib::math,
                       sol::lib::utf8);
    // The sandbox: no code from files or strings (and no bytecode, which can crash the VM on purpose).
    for (const char* unsafe : {"dofile", "loadfile", "load"})
    {
        lua[unsafe] = sol::lua_nil;
    }
    lua_State* state = lua.lua_state();
    lua_pushlightuserdata(state, this);
    lua_pushcclosure(state, &Impl::print, 1);
    lua_setglobal(state, "print");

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
            Result<ScriptValue> value = toValue(state, i);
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
            Result<ScriptValue> result = callApi(*function, impl->context, arguments);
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
    MEOW2_LOG_INFO(impl->context.log, "{}: {}", impl->context.script, line);
    return 0;
}

LuaRuntime::LuaRuntime(ApiContext& context)
    : m_impl(std::make_unique<Impl>(context))
{
}

LuaRuntime::~LuaRuntime() = default;

Result<void> LuaRuntime::load(AssetId script, std::string_view path, std::string_view text)
{
    lua_State* state = m_impl->lua.lua_state();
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
    const auto found = m_impl->instances.find(instance);
    if (found == m_impl->instances.end())
    {
        return fail(ErrorCode::NotFound, "no such instance");
    }
    lua_State* state = m_impl->lua.lua_state();
    const std::string name{scriptPhaseFunction(phase)};
    found->second.self.push();                              // [self]
    const int type = lua_getfield(state, -1, name.c_str()); // [self, fn] (through the module)
    if (type == LUA_TNIL)
    {
        lua_pop(state, 2);
        return {};
    }
    if (type != LUA_TFUNCTION)
    {
        lua_pop(state, 2);
        const auto module = m_impl->modules.find(found->second.script);
        return fail(ErrorCode::InvalidArgument,
                    std::format("{}: {} is a {}, not a function",
                                module != m_impl->modules.end() ? module->second.path : std::string{}, name,
                                lua_typename(state, type)));
    }
    lua_pushvalue(state, -2); // self
    int arguments = 1;
    if (phase == ScriptPhase::FixedUpdate || phase == ScriptPhase::Update)
    {
        lua_pushnumber(state, static_cast<lua_Number>(m_impl->context.delta));
        ++arguments;
    }
    if (lua_pcall(state, arguments, 0, 0) != LUA_OK)
    {
        std::string message = errorText(state, -1);
        lua_pop(state, 2); // the error, self
        return fail(ErrorCode::Unknown, std::move(message));
    }
    lua_pop(state, 1); // self
    return {};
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
