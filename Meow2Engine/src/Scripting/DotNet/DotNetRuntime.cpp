/// @file
/// @brief DotNetRuntime (DotNetRuntime.h): calls into the managed host's session, and the API calls back out of it.

#include "Scripting/DotNet/DotNetRuntime.h"

#include "Scripting/DotNet/DotNetHost.h"
#include "Scripting/DotNet/DotNetValues.h"

#include <Meow2/Core/Assert.h>

#include <algorithm>
#include <exception>
#include <format>
#include <string>
#include <utility>

namespace Meow2::Scripting
{
/// @brief A DotNetRuntime's state: the session and the buffer API results are returned in.
struct DotNetRuntime::Impl
{
    ApiContext& context;              ///< What API calls work on.
    DotNetLibrary::Impl& library;     ///< The host's entry points.
    std::intptr_t session = 0;        ///< The managed Session.
    std::string scratch{};            ///< The last API call's result or error (callApiFromDotNet).
    std::vector<ScriptValue> input{}; ///< The last API call's arguments (reused).
};

namespace
{
/// @brief The error a managed entry point wrote, or a fallback when it wrote none.
Error managedError(std::string text, std::string_view fallback)
{
    return Error{ErrorCode::Unknown, text.empty() ? std::string{fallback} : std::move(text)};
}
} // namespace

DotNetRuntime::DotNetRuntime(ApiContext& context, DotNetLibrary& library)
    : m_impl(std::make_unique<Impl>(Impl{.context = context, .library = *library.m_impl}))
{
    MEOW2_ASSERT(m_impl->library.host != 0, "DotNetRuntime needs a started DotNetLibrary");
    // The session hands this Impl back with every API call (callApiFromDotNet); it never moves (unique_ptr).
    m_impl->session = m_impl->library.exports.createSession(m_impl->library.host, m_impl.get());
    MEOW2_ASSERT(m_impl->session != 0, "the C# host couldn't make a session");
}

DotNetRuntime::~DotNetRuntime()
{
    if (m_impl->session != 0)
    {
        m_impl->library.exports.destroySession(m_impl->session);
    }
}

Result<void> DotNetRuntime::load(AssetId script, std::string_view path, std::string_view text)
{
    std::string error;
    const Uuid& id = script.uuid();
    if (m_impl->library.exports.load(m_impl->session, id.high(), id.low(), DotNet::bytes(path),
                                     DotNet::length(path.size()), DotNet::bytes(text), DotNet::length(text.size()),
                                     &error) == 0)
    {
        return Unexpected<Error>{managedError(std::move(error), std::format("{}: doesn't load", path))};
    }
    return {};
}

Result<void> DotNetRuntime::loadImage(AssetId script, std::string_view path, std::span<const std::byte> image)
{
    std::string error;
    const Uuid& id = script.uuid();
    if (m_impl->library.exports.loadImage(
            m_impl->session, id.high(), id.low(), DotNet::bytes(path), DotNet::length(path.size()),
            reinterpret_cast<const std::uint8_t*>(image.data()), DotNet::length(image.size()), &error) == 0)
    {
        return Unexpected<Error>{managedError(std::move(error), std::format("{}: doesn't load", path))};
    }
    return {};
}

Result<std::uint32_t> DotNetRuntime::instantiate(AssetId script, entt::entity entity)
{
    std::string error;
    const Uuid& id = script.uuid();
    const std::uint32_t handle = m_impl->library.exports.instantiate(
        m_impl->session, id.high(), id.low(), static_cast<std::uint32_t>(entt::to_integral(entity)), &error);
    if (handle == 0)
    {
        return Unexpected<Error>{managedError(std::move(error), "the instance couldn't be made")};
    }
    return handle;
}

Result<void> DotNetRuntime::call(std::uint32_t instance, ScriptPhase phase)
{
    if (phase == ScriptPhase::FixedUpdate || phase == ScriptPhase::Update)
    {
        const ScriptValue delta{static_cast<double>(m_impl->context.delta)};
        return call(instance, scriptPhaseFunction(phase), std::span{&delta, 1});
    }
    return call(instance, scriptPhaseFunction(phase), {});
}

Result<void> DotNetRuntime::call(std::uint32_t instance, std::string_view function,
                                 std::span<const ScriptValue> arguments)
{
    std::string encoded;
    for (const ScriptValue& argument : arguments)
    {
        DotNet::encode(encoded, argument);
    }
    std::string error;
    if (m_impl->library.exports.call(m_impl->session, instance, DotNet::bytes(function),
                                     DotNet::length(function.size()), DotNet::bytes(encoded),
                                     DotNet::length(encoded.size()), 0, &error) == 0)
    {
        return Unexpected<Error>{managedError(std::move(error), std::format("{} failed", function))};
    }
    return {};
}

Result<std::optional<ScriptValue>> DotNetRuntime::callForValue(std::uint32_t instance, std::string_view function,
                                                               std::span<const ScriptValue> arguments)
{
    std::string encoded;
    for (const ScriptValue& argument : arguments)
    {
        DotNet::encode(encoded, argument);
    }
    std::string out;
    const std::int32_t called = m_impl->library.exports.call(m_impl->session, instance, DotNet::bytes(function),
                                                             DotNet::length(function.size()), DotNet::bytes(encoded),
                                                             DotNet::length(encoded.size()), 1, &out);
    if (called == 0)
    {
        return Unexpected<Error>{managedError(std::move(out), std::format("{} failed", function))};
    }
    if (called == 2)
    {
        return std::optional<ScriptValue>{};
    }
    std::size_t at = 0;
    Result<ScriptValue> value = DotNet::decode(out, at);
    if (!value)
    {
        return Unexpected<Error>{value.error()};
    }
    return std::optional<ScriptValue>{std::move(*value)};
}

std::optional<ScriptValue> DotNetRuntime::moduleValue(AssetId script, std::string_view name) const
{
    std::string encoded;
    const Uuid& id = script.uuid();
    if (m_impl->library.exports.moduleValue(m_impl->session, id.high(), id.low(), DotNet::bytes(name),
                                            DotNet::length(name.size()), &encoded) == 0)
    {
        return std::nullopt;
    }
    std::size_t at = 0;
    Result<ScriptValue> value = DotNet::decode(encoded, at);
    if (!value)
    {
        return std::nullopt;
    }
    return std::move(*value);
}

void DotNetRuntime::setField(std::uint32_t instance, std::string_view name, const ScriptValue& value)
{
    std::string encoded;
    DotNet::encode(encoded, value);
    m_impl->library.exports.setField(m_impl->session, instance, DotNet::bytes(name), DotNet::length(name.size()),
                                     DotNet::bytes(encoded), DotNet::length(encoded.size()));
}

Result<std::vector<ScriptProperty>> DotNetRuntime::describe(DotNetLibrary& library, std::string_view path,
                                                            std::string_view text)
{
    if (Result<void> started = library.start(); !started)
    {
        return Unexpected<Error>{started.error()};
    }
    DotNetLibrary::Impl& impl = *library.m_impl;
    std::string out;
    if (impl.exports.describe(impl.host, DotNet::bytes(path), DotNet::length(path.size()), DotNet::bytes(text),
                              DotNet::length(text.size()), &out) == 0)
    {
        return Unexpected<Error>{managedError(std::move(out), std::format("{}: doesn't load", path))};
    }
    // A count, then (name, value) pairs: the encoding of a Record without its tag.
    const std::string record = static_cast<char>(DotNet::Tag::Record) + out;
    std::size_t at = 0;
    Result<ScriptValue> decoded = DotNet::decode(record, at);
    if (!decoded || !std::holds_alternative<ScriptRecord>(*decoded))
    {
        return fail(ErrorCode::InvalidArgument, std::format("{}: the C# host's property list is broken", path));
    }
    std::vector<ScriptProperty> properties;
    for (ScriptField& field : std::get<ScriptRecord>(*decoded).fields)
    {
        properties.push_back(ScriptProperty{.name = std::move(field.name), .value = std::move(field.value)});
    }
    std::ranges::sort(properties, {}, &ScriptProperty::name);
    return properties;
}

void DotNetRuntime::release(std::uint32_t instance)
{
    m_impl->library.exports.release(m_impl->session, instance);
}

std::size_t DotNetRuntime::usedBytes() const
{
    return static_cast<std::size_t>(std::max<std::int64_t>(m_impl->library.exports.usedBytes(), 0));
}

std::int32_t DotNetRuntime::callApiFromDotNet(void* runtime, std::int32_t function, const std::uint8_t* arguments,
                                              std::int32_t length, const std::uint8_t** result,
                                              std::int32_t* resultLength)
{
    auto& impl = *static_cast<Impl*>(runtime);
    const auto answer = [&](bool ok)
    {
        *result = DotNet::bytes(impl.scratch);
        *resultLength = DotNet::length(impl.scratch.size());
        return ok ? 1 : 0;
    };
    // Nothing may unwind into the managed caller: every failure becomes the error text.
    try
    {
        impl.scratch.clear();
        const std::span<const ApiFunction> api = scriptApi();
        if (function < 0 || static_cast<std::size_t>(function) >= api.size() || length < 0)
        {
            impl.scratch = std::format("no API function {}", function);
            return answer(false);
        }
        const std::string_view data{reinterpret_cast<const char*>(arguments), static_cast<std::size_t>(length)};
        Result<std::vector<ScriptValue>> decoded = DotNet::decodeAll(data);
        if (!decoded)
        {
            impl.scratch = decoded.error().message;
            return answer(false);
        }
        impl.input = std::move(*decoded);
        Result<ScriptValue> value = callApi(api[static_cast<std::size_t>(function)], impl.context, impl.input);
        if (!value)
        {
            impl.scratch = value.error().message;
            return answer(false);
        }
        DotNet::encode(impl.scratch, *value);
        return answer(true);
    }
    catch (const std::exception& exception)
    {
        impl.scratch = exception.what();
    }
    catch (...)
    {
        impl.scratch = "an unknown native error";
    }
    return answer(false);
}
} // namespace Meow2::Scripting
