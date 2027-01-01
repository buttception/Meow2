/// @file
/// @brief AssetCommands' compute shader commands (`compute.create`, `.info`, `.compile`; AssetCommands.h).

#include "Commands/CommandSchema.h"
#include "Editing/AssetCommands.h"
#include "Project/ProjectShaders.h"
#include "Project/SceneDocument.h"

#include <Meow2/Assets/AssetManager.h>
#include <Meow2/Assets/Shader/ComputeProgram.h>
#include <Meow2/Platform/FileSystem/FileSystem.h>

#include <array>
#include <filesystem>
#include <format>
#include <optional>
#include <QJsonArray>
#include <QJsonObject>
#include <string>
#include <string_view>

namespace Meow2::Editor
{
using namespace Qt::StringLiterals;

namespace
{
/// @brief What `compute.create` writes: a ring of turning instances, small enough to read and change.
constexpr std::string_view c_programTemplate = R"(version = 1
shader = "{0}"

# Kept on the GPU between frames. `stride` is the size in bytes of the struct in the shader.
[[buffer]]
name = "items"
stride = 32
count = 256

# Shown in the Inspector, and set by scripts with entity.setComputeValue.
[[value]]
name = "radius"
type = "float"
default = 10.0

[[value]]
name = "speed"
type = "float"
default = 0.5

# What runs every frame, in this order. `over`: one thread per element. `once = true`: only when it starts.
[[step]]
entry = "csMove"
over = "items"

# Draws the entity's mesh once per element, which must start with an Instance.
[draw]
buffer = "items"
)";

constexpr std::string_view c_shaderTemplate = R"(// The buffers and values of {0} are ready to use here:
//   items.read<Instance>(i), items.write(i, item), items.count(), inputs().time, inputs().radius, random(a, b)
// Instance is where a mesh is drawn: position, scale and rotation (a quaternion).

[numthreads(64, 1, 1)]
void csMove(uint3 thread : SV_DispatchThreadID)
{{
    const uint i = thread.x;
    if (i >= items.count())
    {{
        return;
    }}
    const Inputs input = inputs();
    const float angle = (float(i) / items.count() + input.time * input.speed / 6.2832) * 6.2832;
    const float height = (random(i, 0) - 0.5) * 2.0;

    Instance item;
    item.position = input.origin + float3(cos(angle) * input.radius, height, sin(angle) * input.radius);
    item.scale = 0.25;
    item.rotation = float4(0.0, 0.0, 0.0, 1.0);
    items.write(i, item);
}}
)";

/// @brief What a buffer's numbers are for scripts, as the file says it; "" when they can't read it.
constexpr std::array<std::string_view, 4> c_readNames{"", "float", "int", "uint"};

/// @brief A text as Qt's.
QString textOf(std::string_view text)
{
    return QString::fromUtf8(text.data(), static_cast<qsizetype>(text.size()));
}
} // namespace

Result<AssetId> AssetCommands::computeProgramOf(const QJsonObject& parameters)
{
    Result<AssetId> id = assetOf(parameters.value(u"program").toString(), {Assets::c_computeExtension.data()});
    const std::optional<Assets::AssetRecord> record = id ? m_deps.assets.find(*id) : std::nullopt;
    if (record && !record->sourcePath.ends_with(Assets::c_computeExtension))
    {
        return fail(ErrorCode::InvalidArgument, std::format("{} isn't a compute shader", record->sourcePath));
    }
    return id;
}

QJsonObject AssetCommands::computeStateJson(AssetId program) const
{
    if (m_deps.shaders == nullptr || !m_deps.shaders->unavailable().empty())
    {
        return {{u"compiled"_s, false},
                {u"error"_s, m_deps.shaders == nullptr ? u"no shader compiler"_s
                                                       : QString::fromStdString(m_deps.shaders->unavailable())}};
    }
    const ComputeCompileState state = m_deps.shaders->state(program);
    QJsonObject json{{u"compiled"_s, state.done && state.error.empty()}};
    if (!state.error.empty())
    {
        json.insert(u"error", QString::fromStdString(state.error));
    }
    return json;
}

void AssetCommands::registerComputeCommands()
{
    const auto add = [this](CommandInfo info, CommandHandler handler)
    {
        m_names.push_back(info.name);
        [[maybe_unused]] const Result<void> added = m_deps.commands.add(std::move(info), std::move(handler));
    };
    const QJsonObject which =
        propertySchema(u"string"_s, u"The compute shader (.m2compute). Its asset ID, or its path in the project."_s);

    add({.name = u"compute.create"_s,
         .description =
             u"Creates a compute shader of the project's own: a .m2compute file naming its buffers, values and steps, "
             u"and a .hlsl file beside it with the code, both with a small working example to change. Give it to an "
             u"entity's ComputeEffect component; with a MeshRenderer on the same entity, its mesh is drawn once per "
             u"element. Edit the files as text: they're compiled again when saved (compute.compile says how that "
             u"went). Returns the .m2compute's asset ID."_s,
         .parameters = objectSchema(
             {{.name = u"path"_s,
               .schema = propertySchema(u"string"_s, u"Relative to the project folder, ending in .m2compute."_s),
               .required = true}})},
        [this](const QJsonObject& parameters) -> Result<CommandOutcome>
        {
            const QString path = parameters.value(u"path").toString();
            Result<std::string> source = m_deps.document.virtualPath(path, {Assets::c_computeExtension.data()});
            if (!source)
            {
                return Unexpected<Error>{source.error()};
            }
            FileSystem::FileSystem& files = m_deps.assets.files();
            const std::string shader = source->substr(0, source->size() - Assets::c_computeExtension.size()) + ".hlsl";
            for (const std::string& file : {*source, shader})
            {
                if (files.exists(file))
                {
                    return fail(ErrorCode::AlreadyExists,
                                std::format("'{}' exists already", file.substr(file.find('/') + 1)));
                }
            }
            const std::string shaderName = shader.substr(shader.rfind('/') + 1);
            const std::string programName = source->substr(source->rfind('/') + 1);
            // The code first: the compiler looks for the .m2compute, and must find both.
            Result<void> written =
                files.writeText(shader, std::vformat(c_shaderTemplate, std::make_format_args(programName)));
            if (written)
            {
                written = files.writeText(*source, std::vformat(c_programTemplate, std::make_format_args(shaderName)));
            }
            if (!written)
            {
                return Unexpected<Error>{written.error()};
            }
            Result<AssetId> id = m_deps.assets.importSource(*source);
            if (!id)
            {
                return Unexpected<Error>{id.error()};
            }
            ++m_revision;
            MEOW2_LOG_INFO(m_deps.log, "Created {} and {}", *source, shaderName);
            return CommandOutcome{
                .result = QJsonObject{{u"id"_s, QString::fromStdString(id->uuid().toString())},
                                      {u"path"_s, path},
                                      {u"shader"_s, QString::fromStdString(shader.substr(shader.find('/') + 1))}}};
        });

    add({.name = u"compute.info"_s,
         .description =
             u"A compute shader's values (name, type, count, default), buffers (name, stride in bytes, count, read: "
             u"how scripts read it), steps and which buffer it draws; `compiled`: whether the last compile worked, and "
             u"`error`: what's wrong, with file and line. An entity's ComputeEffect sets values with \"name=1, 2, 3\" "
             u"entries in its values list (component.set)."_s,
         .kind = CommandKind::Query,
         .parameters = objectSchema({{.name = u"program"_s, .schema = which, .required = true}})},
        [this](const QJsonObject& parameters) -> Result<CommandOutcome>
        {
            const Result<AssetId> id = computeProgramOf(parameters);
            if (!id)
            {
                return Unexpected<Error>{id.error()};
            }
            QJsonObject result = computeStateJson(*id);
            result.insert(u"id", QString::fromStdString(id->uuid().toString()));
            result.insert(u"path", projectPathOf(*id));
            const std::optional<Assets::AssetRecord> record = m_deps.assets.find(*id);
            const Result<std::string> text = record ? m_deps.assets.files().readText(record->sourcePath)
                                                    : Result<std::string>{fail(ErrorCode::NotFound, "no such asset")};
            const Result<Assets::ComputeProgram> program =
                text ? Assets::parseComputeProgram(*text, record->sourcePath)
                     : Result<Assets::ComputeProgram>{Unexpected<Error>{text.error()}};
            if (!program)
            {
                // The file as it is now, not as it was when last compiled.
                result.insert(u"compiled", false);
                result.insert(u"error", QString::fromStdString(program.error().message));
                return CommandOutcome{.result = result};
            }
            QJsonArray values;
            for (const Assets::ComputeValue& value : program->values)
            {
                values.append(
                    QJsonObject{{u"name"_s, QString::fromStdString(value.name)},
                                {u"type"_s, textOf(Assets::computeValueTypeName(value.type))},
                                {u"count"_s, static_cast<qint64>(value.count)},
                                {u"default"_s, QString::fromStdString(Assets::computeNumbersText(value.defaults))}});
            }
            QJsonArray buffers;
            for (const Assets::ComputeBuffer& buffer : program->buffers)
            {
                QJsonObject json{{u"name"_s, QString::fromStdString(buffer.name)},
                                 {u"stride"_s, static_cast<qint64>(buffer.stride)},
                                 {u"count"_s, static_cast<qint64>(buffer.count)}};
                if (buffer.read != Assets::ComputeRead::None)
                {
                    json.insert(u"read", textOf(c_readNames[static_cast<std::size_t>(buffer.read)]));
                }
                buffers.append(json);
            }
            QJsonArray steps;
            for (const Assets::ComputeStep& step : program->steps)
            {
                steps.append(QString::fromStdString(step.entry));
            }
            result.insert(u"values", values);
            result.insert(u"buffers", buffers);
            result.insert(u"steps", steps);
            if (program->draw)
            {
                result.insert(u"draw", QString::fromStdString(program->buffers[*program->draw].name));
            }
            return CommandOutcome{.result = result};
        });

    add({.name = u"compute.compile"_s,
         .description = u"Compiles the project's compute shaders that changed, waits for it, and says how one went: "
                        u"`compiled`, and `error` with file, line and column. Saving a file compiles it too; this is "
                        u"for knowing at once whether an edit works."_s,
         .kind = CommandKind::Query,
         .parameters = objectSchema({{.name = u"program"_s, .schema = which, .required = true}})},
        [this](const QJsonObject& parameters) -> Result<CommandOutcome>
        {
            const Result<AssetId> id = computeProgramOf(parameters);
            if (!id)
            {
                return Unexpected<Error>{id.error()};
            }
            if (m_deps.shaders != nullptr)
            {
                m_deps.shaders->compileNow();
            }
            return CommandOutcome{.result = computeStateJson(*id)};
        });
}
} // namespace Meow2::Editor
