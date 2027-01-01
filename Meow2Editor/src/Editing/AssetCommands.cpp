/// @file
/// @brief AssetCommands (AssetCommands.h).

#include "Editing/AssetCommands.h"

#include "Commands/CommandSchema.h"
#include "Editing/MaterialPreview.h"
#include "Editing/TextureChannels.h"
#include "Project/SceneDocument.h"
#include "Viewports/GameTypes.h"

#include <Meow2/Assets/AssetManager.h>
#include <Meow2/Assets/Texture/Image.h>
#include <Meow2/Graphics/Renderer/MaterialLibrary.h>
#include <Meow2/Platform/FileSystem/FileSystem.h>
#include <Meow2/Scene/ComponentRegistry.h>
#include <Meow2/Scripting/ScriptComponents.h>
#include <Meow2/Scripting/ScriptScene.h>

#include <algorithm>
#include <format>
#include <memory>
#include <QBuffer>
#include <QFileInfo>
#include <QImage>
#include <QJsonArray>
#include <QJsonObject>
#include <string_view>

namespace Meow2::Editor
{
using namespace Qt::StringLiterals;

namespace
{
/// @brief The extensions texture assets have.
constexpr std::initializer_list<const char*> c_textureExtensions{".png", ".jpg", ".jpeg"};

/// @brief What script.create writes: a module with every lifecycle function, each saying what it's for.
constexpr std::string_view c_luaTemplate =
    R"(-- A script: the table this file returns. Each entity whose Script component lists it gets an instance,
-- `self`, with `self.entity`; values set on `self` are that instance's own. See docs/wiki/Scripting.md.
local Script = {
    speed = 1, -- a default every instance starts with
}

-- Once, when Play starts.
function Script:onStart()
end

-- Every fixed step (1/60 s by default), before the physics: gameplay and forces.
function Script:onFixedUpdate(dt)
end

-- Every frame: what follows the frame rate (cameras, effects).
function Script:onUpdate(dt)
end

-- When Play stops, or the entity is destroyed.
function Script:onDestroy()
end

return Script
)";

/// @brief What script.create writes for a `.cs` path: a class named after the file, with every lifecycle method. `{0}`
///        is the class name.
constexpr std::string_view c_csTemplate =
    R"(using Meow2;

// A script: the class deriving from Script, named after its file. Each entity whose Script component lists it gets an
// instance, with `Entity`; its public fields are properties, overridable per entity. See docs/wiki/Scripting.md.
public class {0} : Script
{{
    public float Speed = 1; // a default every instance starts with

    // Once, when Play starts.
    public void OnStart()
    {{
    }}

    // Every fixed step (1/60 s by default), before the physics: gameplay and forces.
    public void OnFixedUpdate(float dt)
    {{
    }}

    // Every frame: what follows the frame rate (cameras, effects).
    public void OnUpdate(float dt)
    {{
    }}

    // When Play stops, or the entity is destroyed.
    public void OnDestroy()
    {{
    }}
}}
)";

/// @brief A file name's stem as a C# class name: letters, digits and `_` kept, anything else `_`, and `_` in front of
///        a leading digit (the managed host looks for the class named after the file first).
std::string csClassName(const QString& path)
{
    std::string name;
    for (const QChar c : QFileInfo(path).completeBaseName())
    {
        name += (c.isLetterOrNumber() && c.unicode() < 128) || c == u'_' ? static_cast<char>(c.unicode()) : '_';
    }
    if (name.empty() || (name[0] >= '0' && name[0] <= '9'))
    {
        name.insert(name.begin(), '_');
    }
    return name;
}

/// @brief An asset ID as text, "" for none.
QString idText(AssetId id)
{
    return id.isValid() ? QString::fromStdString(id.uuid().toString()) : QString{};
}

/// @brief A material value as JSON: colours as four numbers, textures as IDs ("" for none), alpha by name.
QJsonValue valueJson(const Assets::MaterialValue& value)
{
    if (const auto* color = std::get_if<Math::Color>(&value))
    {
        // Floats in their shortest form (0.1, not 0.10000000149), as the scene commands give them.
        return QJsonArray{Scene::Detail::floatToDouble(color->r), Scene::Detail::floatToDouble(color->g),
                          Scene::Detail::floatToDouble(color->b), Scene::Detail::floatToDouble(color->a)};
    }
    if (const auto* number = std::get_if<float>(&value))
    {
        return Scene::Detail::floatToDouble(*number);
    }
    if (const auto* id = std::get_if<AssetId>(&value))
    {
        return idText(*id);
    }
    if (const auto* flag = std::get_if<bool>(&value))
    {
        return *flag;
    }
    return QString::fromUtf8(Assets::materialAlphaName(std::get<Assets::MaterialAlpha>(value)));
}

/// @brief Every value of a material by name.
QJsonObject valuesJson(const Assets::MaterialParameters& values, const Assets::MaterialFile* only = nullptr)
{
    QJsonObject out;
    for (std::size_t i = 0; i < Assets::materialParams().size(); ++i)
    {
        const auto param = static_cast<Assets::MaterialParam>(i);
        if (only == nullptr || Assets::isOverridden(*only, param))
        {
            out.insert(QString::fromUtf8(Assets::materialParams()[i].name),
                       valueJson(Assets::materialValue(values, param)));
        }
    }
    return out;
}

/// @brief A cooked format's name for people.
QString formatName(Assets::CookedFormat format)
{
    switch (format)
    {
        case Assets::CookedFormat::Rgba8Unorm:
            return u"RGBA8"_s;
        case Assets::CookedFormat::Rgba8Srgb:
            return u"RGBA8 sRGB"_s;
        case Assets::CookedFormat::Bc7Unorm:
            return u"BC7"_s;
        case Assets::CookedFormat::Bc7Srgb:
            return u"BC7 sRGB"_s;
        case Assets::CookedFormat::Bc5Unorm:
            return u"BC5"_s;
    }
    return u"?"_s;
}

/// @brief The format a texture is uploaded in with its settings (what the GPU holds, not the preview's RGBA8).
Assets::CookedFormat gpuFormat(const Assets::TextureSettings& settings, std::uint32_t width, std::uint32_t height)
{
    // Block compression needs sides that are multiples of 4; the cooker falls back to RGBA8 otherwise.
    const bool blocks = settings.compress && width % 4 == 0 && height % 4 == 0;
    switch (settings.kind)
    {
        case Assets::TextureKind::Color:
            return blocks ? Assets::CookedFormat::Bc7Srgb : Assets::CookedFormat::Rgba8Srgb;
        case Assets::TextureKind::Data:
            return blocks ? Assets::CookedFormat::Bc7Unorm : Assets::CookedFormat::Rgba8Unorm;
        case Assets::TextureKind::NormalMap:
            return blocks ? Assets::CookedFormat::Bc5Unorm : Assets::CookedFormat::Rgba8Unorm;
    }
    return Assets::CookedFormat::Rgba8Unorm;
}

/// @brief The bytes one mip level takes in a format.
std::uint64_t mipBytes(Assets::CookedFormat format, std::uint32_t width, std::uint32_t height)
{
    if (Assets::isBlockCompressed(format))
    {
        return std::uint64_t{(width + 3) / 4} * ((height + 3) / 4) * 16;
    }
    return std::uint64_t{width} * height * 4;
}

/// @brief The settings as JSON.
QJsonObject settingsJson(const Assets::TextureSettings& settings)
{
    return {{u"kind"_s, QString::fromUtf8(Assets::textureKindName(settings.kind))},
            {u"compress"_s, settings.compress},
            {u"mipmaps"_s, settings.mipmaps}};
}

/// @brief A mip level as a picture, every channel as stored: one copy of its bytes (they are RGBA8 rows already).
QImage mipPicture(const Assets::CookedMip& mip)
{
    const QImage view(reinterpret_cast<const uchar*>(mip.bytes.data()), static_cast<int>(mip.width),
                      static_cast<int>(mip.height), static_cast<qsizetype>(mip.width) * 4, QImage::Format_RGBA8888);
    return view.copy(); // the view points into the preview cache, which a settings change replaces
}

/// @brief A picture as a base64 PNG, the form MCP shows as an image (the `png` key of a result).
QString pngBase64(const QImage& image)
{
    QByteArray png;
    QBuffer buffer(&png);
    buffer.open(QIODevice::WriteOnly);
    image.save(&buffer, "PNG");
    return QString::fromLatin1(png.toBase64());
}

/// @brief A material or texture parameter: an ID or a project path.
QJsonObject assetParameter(const QString& description)
{
    return propertySchema(u"string"_s, description + u" Its asset ID, or its path in the project."_s);
}
} // namespace

AssetCommands::AssetCommands(const AssetCommandsDeps& deps)
    : m_deps(deps)
{
    registerCommands();
    registerSoundCommands();
    registerAnimationCommands();
    registerFontCommands();
    registerBehaviorCommands();
    registerComputeCommands();
}

AssetCommands::~AssetCommands()
{
    for (const QString& name : m_names)
    {
        m_deps.commands.remove(name);
    }
}

Result<AssetId> AssetCommands::assetOf(const QString& reference, std::initializer_list<const char*> extensions)
{
    if (const Result<Uuid> uuid = Uuid::parse(reference.toStdString()); uuid)
    {
        Result<AssetId> id = AssetId::fromUuid(*uuid);
        if (id && !m_deps.assets.find(*id))
        {
            return fail(ErrorCode::NotFound, std::format("no asset {} in the project", reference.toStdString()));
        }
        return id;
    }
    Result<std::string> path = m_deps.document.virtualPath(reference, extensions);
    if (!path)
    {
        return Unexpected<Error>{path.error()};
    }
    if (!m_deps.assets.files().exists(*path))
    {
        return fail(ErrorCode::NotFound, std::format("'{}' doesn't exist", reference.toStdString()));
    }
    return m_deps.assets.importSource(*path); // the existing ID, or a new .meta for a file that had none
}

QString AssetCommands::projectPathOf(AssetId asset) const
{
    const std::optional<Assets::AssetRecord> record = m_deps.assets.find(asset);
    if (!record)
    {
        return {};
    }
    const std::string& source = record->sourcePath;
    return QString::fromStdString(source.substr(source.find('/') + 1)); // the project's mount name goes
}

void AssetCommands::writeMaterialFile(AssetId material, const std::string& text)
{
    const std::optional<Assets::AssetRecord> record = m_deps.assets.find(material);
    if (!record)
    {
        return;
    }
    if (Result<void> written = m_deps.assets.files().writeText(record->sourcePath, text); !written)
    {
        MEOW2_LOG_ERROR(m_deps.log, "{} not written: {}", record->sourcePath, written.error());
        return;
    }
    if (Renderer::MaterialLibrary* library = m_deps.world.materials())
    {
        library->materialChanged(material);
    }
    ++m_revision;
}

Result<const Assets::CookedTexture*> AssetCommands::previewTexture(AssetId texture)
{
    if (const auto found = m_previews.find(texture); found != m_previews.end())
    {
        return &found->second;
    }
    Result<Assets::TextureSettings> settings = Assets::readTextureSettings(m_deps.assets, texture);
    const std::optional<Assets::AssetRecord> record = m_deps.assets.find(texture);
    if (!settings || !record)
    {
        return settings ? fail(ErrorCode::NotFound, "no such texture") : Unexpected<Error>{settings.error()};
    }
    Result<std::vector<std::byte>> bytes = m_deps.assets.files().readFile(record->sourcePath);
    Result<Assets::Image> image =
        bytes ? Assets::decodeImage(*bytes) : Result<Assets::Image>{Unexpected<Error>{bytes.error()}};
    if (!image)
    {
        return Unexpected<Error>{image.error()};
    }
    // Uncompressed for looking at: the same mip chain the GPU gets (compression changes the pixels only slightly).
    Result<Assets::CookedTexture> cooked = Assets::cookTexture(*image, settings->kind, false, &m_deps.jobs);
    if (!cooked)
    {
        return Unexpected<Error>{cooked.error()};
    }
    if (!settings->mipmaps)
    {
        cooked->mips.resize(1);
    }
    return &m_previews.insert_or_assign(texture, std::move(*cooked)).first->second;
}

Result<QImage> AssetCommands::textureMip(const QString& texture, int mip)
{
    Result<AssetId> id = assetOf(texture, c_textureExtensions);
    Result<const Assets::CookedTexture*> preview =
        id ? previewTexture(*id) : Result<const Assets::CookedTexture*>{Unexpected<Error>{id.error()}};
    if (!preview)
    {
        return Unexpected<Error>{preview.error()};
    }
    const auto& mips = (*preview)->mips;
    return mipPicture(mips[static_cast<std::size_t>(std::clamp(mip, 0, static_cast<int>(mips.size()) - 1))]);
}

void AssetCommands::registerCommands()
{
    const auto add = [this](CommandInfo info, CommandHandler handler)
    {
        m_names.push_back(info.name);
        [[maybe_unused]] const Result<void> added = m_deps.commands.add(std::move(info), std::move(handler));
    };

    // Creating: a new file in the project with a .meta (an ID), refused if the file exists.
    const auto create = [this](const QString& path, const Assets::MaterialFile& file) -> Result<CommandOutcome>
    {
        Result<std::string> source = m_deps.document.virtualPath(path, {Assets::c_materialExtension.data()});
        if (!source)
        {
            return Unexpected<Error>{source.error()};
        }
        if (m_deps.assets.files().exists(*source))
        {
            return fail(ErrorCode::AlreadyExists, std::format("'{}' exists already", path.toStdString()));
        }
        if (Result<void> written = m_deps.assets.files().writeText(*source, Assets::writeMaterial(file)); !written)
        {
            return Unexpected<Error>{written.error()};
        }
        Result<AssetId> id = m_deps.assets.importSource(*source);
        if (!id)
        {
            return Unexpected<Error>{id.error()};
        }
        ++m_revision;
        MEOW2_LOG_INFO(m_deps.log, "Created {}", *source);
        return CommandOutcome{.result = QJsonObject{{u"id"_s, idText(*id)}, {u"path"_s, path}}};
    };

    add({.name = u"material.create"_s,
         .description = u"Creates a material file (.m2material) with the default values: white, not metallic, half "
                        u"rough. Returns its asset ID."_s,
         .parameters = objectSchema({{.name = u"path"_s,
                                      .schema = propertySchema(u"string"_s, u"Relative to the project folder, ending "
                                                                            u"in .m2material."_s),
                                      .required = true}})},
        [create](const QJsonObject& parameters) -> Result<CommandOutcome>
        { return create(parameters.value(u"path").toString(), Assets::newMaterial()); });

    add({.name = u"material.createInstance"_s,
         .description = u"Creates a material instance: a new .m2material that takes every value from a parent material "
                        u"until it overrides one (material.set). Returns its asset ID."_s,
         .parameters = objectSchema(
             {{.name = u"parent"_s, .schema = assetParameter(u"The parent material."_s), .required = true},
              {.name = u"path"_s,
               .schema = propertySchema(u"string"_s, u"Relative to the project folder, ending in .m2material."_s),
               .required = true}})},
        [this, create](const QJsonObject& parameters) -> Result<CommandOutcome>
        {
            Result<AssetId> parent =
                assetOf(parameters.value(u"parent").toString(), {Assets::c_materialExtension.data()});
            if (!parent)
            {
                return Unexpected<Error>{parent.error()};
            }
            if (Result<Assets::MaterialFile> file = Assets::loadMaterial(m_deps.assets, *parent); !file)
            {
                return Unexpected<Error>{file.error()};
            }
            return create(parameters.value(u"path").toString(), Assets::newMaterialInstance(*parent));
        });

    add({.name = u"script.create"_s,
         .description =
             u"Creates a script from a template with every lifecycle function and a .meta: Lua for a .lua "
             u"path (onStart, onFixedUpdate, onUpdate, onDestroy), C# for a .cs path (a class named after "
             u"the file, with OnStart, OnFixedUpdate, OnUpdate, OnDestroy). Put its ID in an entity's Script component "
             u"(component.set Script scripts) to run it on Play. Returns its asset ID. Only in the project's script "
             u"language (project.setScriptLanguage chooses it first)."_s,
         .parameters = objectSchema({{.name = u"path"_s,
                                      .schema = propertySchema(u"string"_s, u"Relative to the project folder, ending "
                                                                            u"in .lua or .cs."_s),
                                      .required = true}})},
        [this](const QJsonObject& parameters) -> Result<CommandOutcome>
        {
            const QString path = parameters.value(u"path").toString();
            Result<std::string> source =
                m_deps.document.virtualPath(path, {Scripting::c_luaExtension.data(), Scripting::c_csExtension.data()});
            if (!source)
            {
                return Unexpected<Error>{source.error()};
            }
            // One language per project (owner decision 2026-12-13): it must be chosen before the first script.
            const std::optional<Scripting::ScriptLanguage> projectLanguage = m_deps.document.projectLanguage();
            const std::optional<Scripting::ScriptLanguage> language = Scripting::scriptLanguageOf(*source);
            if (!projectLanguage)
            {
                return fail(ErrorCode::InvalidArgument,
                            "the project has no script language yet: choose it with project.setScriptLanguage");
            }
            if (language != projectLanguage)
            {
                return fail(ErrorCode::InvalidArgument,
                            std::format("this project's scripts are {}: '{}' is in another language",
                                        Scripting::scriptLanguageName(*projectLanguage), path.toStdString()));
            }
            if (m_deps.assets.files().exists(*source))
            {
                return fail(ErrorCode::AlreadyExists, std::format("'{}' exists already", path.toStdString()));
            }
            std::string text{c_luaTemplate};
            if (Scripting::scriptLanguageOf(*source) == Scripting::ScriptLanguage::CSharp)
            {
                const std::string className = csClassName(path);
                text = std::vformat(c_csTemplate, std::make_format_args(className));
            }
            if (Result<void> written = m_deps.assets.files().writeText(*source, text); !written)
            {
                return Unexpected<Error>{written.error()};
            }
            Result<AssetId> id = m_deps.assets.importSource(*source);
            if (!id)
            {
                return Unexpected<Error>{id.error()};
            }
            ++m_revision;
            MEOW2_LOG_INFO(m_deps.log, "Created {}", *source);
            return CommandOutcome{.result = QJsonObject{{u"id"_s, idText(*id)}, {u"path"_s, path}}};
        });

    add({.name = u"script.describe"_s,
         .description =
             u"A script's properties: the flags, numbers, texts and lists of numbers its table holds (Lua) or "
             u"its public fields of those kinds and vectors (C#); names starting with _ are private, with their kinds "
             u"and defaults as text. An entity's Script "
             u"component overrides them with \"name=value\" entries in its properties list (component.set "
             u"Script properties). When the script doesn't load, `error` says why (with file and line)."_s,
         .kind = CommandKind::Query,
         .parameters =
             objectSchema({{.name = u"script"_s, .schema = assetParameter(u"The script."_s), .required = true}})},
        [this](const QJsonObject& parameters) -> Result<CommandOutcome>
        {
            Result<AssetId> id = assetOf(parameters.value(u"script").toString(),
                                         {Scripting::c_luaExtension.data(), Scripting::c_csExtension.data()});
            if (!id)
            {
                return Unexpected<Error>{id.error()};
            }
            const std::optional<Assets::AssetRecord> record = m_deps.assets.find(*id);
            Result<std::string> text = record ? m_deps.assets.files().readText(record->sourcePath)
                                              : Result<std::string>{fail(ErrorCode::NotFound, "no such script")};
            if (!text)
            {
                return Unexpected<Error>{text.error()};
            }
            Result<std::vector<Scripting::ScriptProperty>> properties = Scripting::describeScript(
                {.path = record->sourcePath, .text = std::move(*text)},
                // A required path never leaves the requiring file's mount (the project's).
                [this](std::string_view path) -> Result<std::string> { return m_deps.assets.files().readText(path); },
                m_deps.dotnet);
            QJsonArray list;
            if (properties)
            {
                for (const Scripting::ScriptProperty& property : *properties)
                {
                    const Scripting::ValueKind kind = Scripting::kindOf(property.value);
                    list.append(QJsonObject{
                        {u"name"_s, QString::fromStdString(property.name)},
                        {u"kind"_s, QString::fromUtf8(Scripting::valueKindName(kind))},
                        {u"default"_s, QString::fromStdString(Scripting::formatPropertyValue(property.value))}});
                }
            }
            QJsonObject result{{u"id"_s, idText(*id)}, {u"path"_s, projectPathOf(*id)}, {u"properties"_s, list}};
            if (!properties)
            {
                result.insert(u"error", QString::fromStdString(properties.error().message));
            }
            return CommandOutcome{.result = result};
        });

    add({.name = u"material.get"_s,
         .description = u"A material's values as it draws (its parent's where it doesn't override them), which ones it "
                        u"overrides, and its parent."_s,
         .kind = CommandKind::Query,
         .parameters =
             objectSchema({{.name = u"material"_s, .schema = assetParameter(u"The material."_s), .required = true}})},
        [this](const QJsonObject& parameters) -> Result<CommandOutcome>
        {
            Result<AssetId> id =
                assetOf(parameters.value(u"material").toString(), {Assets::c_materialExtension.data()});
            Result<Assets::MaterialFile> file = id ? Assets::loadMaterial(m_deps.assets, *id)
                                                   : Result<Assets::MaterialFile>{Unexpected<Error>{id.error()}};
            if (!file)
            {
                return Unexpected<Error>{file.error()};
            }
            Result<Assets::MaterialParameters> resolved = Assets::resolveMaterial(
                *id, [this](AssetId material) { return Assets::loadMaterial(m_deps.assets, material); });
            if (!resolved)
            {
                return Unexpected<Error>{resolved.error()};
            }
            QJsonArray overridden;
            QJsonObject texturePaths; // each texture value's path in the project, for people
            for (std::size_t i = 0; i < Assets::materialParams().size(); ++i)
            {
                const auto param = static_cast<Assets::MaterialParam>(i);
                if (Assets::isOverridden(*file, param))
                {
                    overridden.append(QString::fromUtf8(Assets::materialParams()[i].name));
                }
                const Assets::MaterialValue value = Assets::materialValue(*resolved, param);
                if (const auto* texture = std::get_if<AssetId>(&value); texture != nullptr && texture->isValid())
                {
                    texturePaths.insert(QString::fromUtf8(Assets::materialParams()[i].name), projectPathOf(*texture));
                }
            }
            return CommandOutcome{.result = QJsonObject{{u"id"_s, idText(*id)},
                                                        {u"path"_s, projectPathOf(*id)},
                                                        {u"parent"_s, idText(file->parent)},
                                                        {u"parentPath"_s, projectPathOf(file->parent)},
                                                        {u"values"_s, valuesJson(*resolved)},
                                                        {u"texturePaths"_s, texturePaths},
                                                        {u"overridden"_s, overridden}}};
        });

    // Editing: the file's text before and after, so undo and redo write it back exactly.
    const auto edit = [this](const QJsonObject& parameters, bool inherit) -> Result<CommandOutcome>
    {
        Result<AssetId> id = assetOf(parameters.value(u"material").toString(), {Assets::c_materialExtension.data()});
        Result<Assets::MaterialFile> file =
            id ? Assets::loadMaterial(m_deps.assets, *id) : Result<Assets::MaterialFile>{Unexpected<Error>{id.error()}};
        if (!file)
        {
            return Unexpected<Error>{file.error()};
        }
        const std::string name = parameters.value(u"param").toString().toStdString();
        const std::optional<Assets::MaterialParam> param = Assets::findMaterialParam(name);
        if (!param)
        {
            return fail(ErrorCode::InvalidArgument, std::format("materials have no value '{}'", name));
        }
        const std::string before = Assets::writeMaterial(*file);
        if (inherit)
        {
            if (!file->parent.isValid())
            {
                return fail(ErrorCode::InvalidArgument,
                            "a material without a parent sets every value itself; only instances inherit");
            }
            Assets::setOverridden(*file, *param, false);
        }
        else
        {
            const QJsonValue json = parameters.value(u"value");
            Assets::MaterialValue value{0.0F};
            switch (Assets::materialParams()[static_cast<std::size_t>(*param)].kind)
            {
                case Assets::MaterialValueKind::Color:
                {
                    const QJsonArray array = json.toArray();
                    if (array.size() != 3 && array.size() != 4)
                    {
                        return fail(ErrorCode::InvalidArgument,
                                    std::format("{}: expected [r, g, b] or [r, g, b, a]", name));
                    }
                    value =
                        Math::Color{static_cast<float>(array[0].toDouble()), static_cast<float>(array[1].toDouble()),
                                    static_cast<float>(array[2].toDouble()),
                                    array.size() == 4 ? static_cast<float>(array[3].toDouble()) : 1.0F};
                    break;
                }
                case Assets::MaterialValueKind::Float:
                    if (!json.isDouble())
                    {
                        return fail(ErrorCode::InvalidArgument, std::format("{}: expected a number", name));
                    }
                    value = static_cast<float>(json.toDouble());
                    break;
                case Assets::MaterialValueKind::Texture:
                {
                    if (!json.isString())
                    {
                        return fail(ErrorCode::InvalidArgument,
                                    std::format("{}: expected a texture's ID or path, or \"\" for none", name));
                    }
                    if (json.toString().isEmpty())
                    {
                        value = AssetId{};
                        break;
                    }
                    Result<AssetId> texture = assetOf(json.toString(), c_textureExtensions);
                    if (!texture)
                    {
                        return Unexpected<Error>{texture.error()};
                    }
                    value = *texture;
                    break;
                }
                case Assets::MaterialValueKind::Bool:
                    if (!json.isBool())
                    {
                        return fail(ErrorCode::InvalidArgument, std::format("{}: expected true or false", name));
                    }
                    value = json.toBool();
                    break;
                case Assets::MaterialValueKind::Alpha:
                {
                    const std::optional<Assets::MaterialAlpha> alpha =
                        Assets::parseMaterialAlpha(json.toString().toStdString());
                    if (!alpha)
                    {
                        return fail(ErrorCode::InvalidArgument,
                                    std::format("{}: expected \"opaque\", \"mask\" or \"blend\"", name));
                    }
                    value = *alpha;
                    break;
                }
            }
            if (Result<void> set = Assets::setMaterialValue(file->values, *param, value); !set)
            {
                return Unexpected<Error>{set.error()};
            }
            Assets::setOverridden(*file, *param, true);
        }
        const std::string after = Assets::writeMaterial(*file);
        if (after == before)
        {
            return CommandOutcome{}; // nothing changed: nothing to undo
        }
        writeMaterialFile(*id, after);
        const AssetId material = *id;
        const QString label =
            (inherit ? u"Inherit "_s : u"Set "_s) + QString::fromStdString(name) + u" of "_s + projectPathOf(material);
        return CommandOutcome{.undoStep =
                                  UndoStep{.label = label,
                                           .undo = [this, material, before] { writeMaterialFile(material, before); },
                                           .redo =
                                               [this, material, after]
                                           {
                                               writeMaterialFile(material, after);
                                           }}};
    };

    add({.name = u"material.set"_s,
         .description =
             u"Sets one value of a material (and makes an instance override it). Values: colours as [r, g, b, "
             u"a] in linear light, numbers, textures by ID or path (\"\" for none), alpha as \"opaque\", "
             u"\"mask\" or \"blend\". Beyond the basic values there are a clear coat (clearCoat, as on car paint), "
             u"a sheen (sheenColor, as on cloth), the strength of non-metals' reflections (specular, ior), and glass "
             u"and liquids (transmission: how much light passes through; roughness frosts it, thickness and ior bend "
             u"what's behind it, attenuationColor and attenuationDistance tint the inside). "
             u"Glow without textures: edgeColor and edgeWidth light the outline (shields, highlights), gridColor, "
             u"gridSize and gridWidth draw glowing lines over it (metres); like emissive, brighter than 1 with bloom. "
             u"Undoable."_s,
         .parameters = objectSchema(
             {{.name = u"material"_s, .schema = assetParameter(u"The material."_s), .required = true},
              {.name = u"param"_s,
               .schema = propertySchema(u"string"_s, u"The value's name, e.g. roughness (material.get lists them)."_s),
               .required = true},
              {.name = u"value"_s, .schema = propertySchema(QString{}, u"The new value."_s), .required = true}})},
        [edit](const QJsonObject& parameters) { return edit(parameters, false); });

    add({.name = u"material.inherit"_s,
         .description = u"Makes a material instance take one value from its parent again. Undoable."_s,
         .parameters = objectSchema(
             {{.name = u"material"_s, .schema = assetParameter(u"The instance."_s), .required = true},
              {.name = u"param"_s, .schema = propertySchema(u"string"_s, u"The value's name."_s), .required = true}})},
        [edit](const QJsonObject& parameters) { return edit(parameters, true); });

    add({.name = u"texture.info"_s,
         .description = u"A texture's size, mip levels, GPU format and memory, and its import settings."_s,
         .kind = CommandKind::Query,
         .parameters =
             objectSchema({{.name = u"texture"_s, .schema = assetParameter(u"The texture."_s), .required = true}})},
        [this](const QJsonObject& parameters) -> Result<CommandOutcome>
        {
            Result<AssetId> id = assetOf(parameters.value(u"texture").toString(), c_textureExtensions);
            Result<Assets::TextureSettings> settings =
                id ? Assets::readTextureSettings(m_deps.assets, *id)
                   : Result<Assets::TextureSettings>{Unexpected<Error>{id.error()}};
            Result<const Assets::CookedTexture*> preview =
                settings ? previewTexture(*id)
                         : Result<const Assets::CookedTexture*>{Unexpected<Error>{settings.error()}};
            if (!preview)
            {
                return Unexpected<Error>{preview.error()};
            }
            const Assets::CookedMip& top = (*preview)->mips.front();
            const Assets::CookedFormat format = gpuFormat(*settings, top.width, top.height);
            QJsonArray mips;
            std::uint64_t bytes = 0;
            for (const Assets::CookedMip& mip : (*preview)->mips)
            {
                mips.append(QJsonArray{static_cast<qint64>(mip.width), static_cast<qint64>(mip.height)});
                bytes += mipBytes(format, mip.width, mip.height);
            }
            return CommandOutcome{.result = QJsonObject{{u"id"_s, idText(*id)},
                                                        {u"path"_s, projectPathOf(*id)},
                                                        {u"width"_s, static_cast<qint64>(top.width)},
                                                        {u"height"_s, static_cast<qint64>(top.height)},
                                                        {u"mips"_s, mips},
                                                        {u"format"_s, formatName(format)},
                                                        {u"bytes"_s, static_cast<qint64>(bytes)},
                                                        {u"settings"_s, settingsJson(*settings)}}};
        });

    QJsonObject kind = propertySchema(u"string"_s, u"color (sRGB), data (linear) or normalMap."_s);
    kind.insert(u"enum", QJsonArray{u"color"_s, u"data"_s, u"normalMap"_s});
    add({.name = u"texture.setSettings"_s,
         .description = u"Changes a texture's import settings (saved in its .meta); the texture is cooked again and "
                        u"every material using it updates. Only the settings given change. Undoable."_s,
         .parameters = objectSchema(
             {{.name = u"texture"_s, .schema = assetParameter(u"The texture."_s), .required = true},
              {.name = u"kind"_s, .schema = kind, .required = false},
              {.name = u"compress"_s,
               .schema = propertySchema(u"boolean"_s, u"BC7 (BC5 for normal maps); off keeps RGBA8."_s),
               .required = false},
              {.name = u"mipmaps"_s,
               .schema = propertySchema(u"boolean"_s, u"The whole mip chain; off keeps the full size only."_s),
               .required = false}})},
        [this](const QJsonObject& parameters) -> Result<CommandOutcome>
        {
            Result<AssetId> id = assetOf(parameters.value(u"texture").toString(), c_textureExtensions);
            Result<Assets::TextureSettings> before =
                id ? Assets::readTextureSettings(m_deps.assets, *id)
                   : Result<Assets::TextureSettings>{Unexpected<Error>{id.error()}};
            if (!before)
            {
                return Unexpected<Error>{before.error()};
            }
            Assets::TextureSettings after = *before;
            if (parameters.contains(u"kind"))
            {
                const QString name = parameters.value(u"kind").toString();
                after.kind = name == u"data"_s        ? Assets::TextureKind::Data
                             : name == u"normalMap"_s ? Assets::TextureKind::NormalMap
                                                      : Assets::TextureKind::Color;
            }
            after.compress = parameters.value(u"compress").toBool(after.compress);
            after.mipmaps = parameters.value(u"mipmaps").toBool(after.mipmaps);
            if (after == *before)
            {
                return CommandOutcome{};
            }
            const AssetId texture = *id;
            const auto apply = [this, texture](const Assets::TextureSettings& settings)
            {
                if (Result<void> written = Assets::writeTextureSettings(m_deps.assets, texture, settings); !written)
                {
                    MEOW2_LOG_ERROR(m_deps.log, "Texture settings not written: {}", written.error());
                    return;
                }
                m_previews.erase(texture);
                if (Renderer::MaterialLibrary* library = m_deps.world.materials())
                {
                    library->textureChanged(texture);
                }
                ++m_revision;
            };
            apply(after);
            return CommandOutcome{.undoStep = UndoStep{.label = u"Change settings of "_s + projectPathOf(texture),
                                                       .undo = [apply, old = *before] { apply(old); },
                                                       .redo =
                                                           [apply, after]
                                                       {
                                                           apply(after);
                                                       }}};
        });

    add({.name = u"texture.image"_s,
         .description =
             u"One mip level of a texture as a PNG picture, with only the chosen channels (one channel shows "
             u"as grey), scaled down to fit maxSize. What the texture viewer shows."_s,
         .kind = CommandKind::Query,
         .parameters =
             objectSchema({{.name = u"texture"_s, .schema = assetParameter(u"The texture."_s), .required = true},
                           {.name = u"mip"_s,
                            .schema = propertySchema(u"integer"_s, u"The mip level; 0, the full size, by default."_s),
                            .required = false},
                           {.name = u"channels"_s,
                            .schema = propertySchema(u"string"_s, u"Some of r, g, b, a; \"rgba\" by default."_s),
                            .required = false},
                           {.name = u"maxSize"_s,
                            .schema = propertySchema(
                                u"integer"_s, u"The picture's longest side at most, in pixels; 2048 by default."_s),
                            .required = false}})},
        [this](const QJsonObject& parameters) -> Result<CommandOutcome>
        {
            Result<AssetId> id = assetOf(parameters.value(u"texture").toString(), c_textureExtensions);
            Result<const Assets::CookedTexture*> preview =
                id ? previewTexture(*id) : Result<const Assets::CookedTexture*>{Unexpected<Error>{id.error()}};
            if (!preview)
            {
                return Unexpected<Error>{preview.error()};
            }
            const auto& mips = (*preview)->mips;
            const int level = std::clamp(parameters.value(u"mip").toInt(0), 0, static_cast<int>(mips.size()) - 1);
            const Assets::CookedMip& mip = mips[static_cast<std::size_t>(level)];
            const QString channels = parameters.value(u"channels").toString(u"rgba"_s).toLower();
            QImage image = showChannels(mipPicture(mip), {channels.contains(u'r'), channels.contains(u'g'),
                                                          channels.contains(u'b'), channels.contains(u'a')});
            if (image.isNull())
            {
                return fail(ErrorCode::InvalidArgument, "channels: none of r, g, b, a");
            }
            const int maxSize = std::max(1, parameters.value(u"maxSize").toInt(2048));
            if (image.width() > maxSize || image.height() > maxSize)
            {
                image = image.scaled(maxSize, maxSize, Qt::KeepAspectRatio, Qt::SmoothTransformation);
            }
            return CommandOutcome{.result = QJsonObject{{u"png"_s, pngBase64(image)},
                                                        {u"width"_s, static_cast<qint64>(mip.width)},
                                                        {u"height"_s, static_cast<qint64>(mip.height)},
                                                        {u"mip"_s, level},
                                                        {u"mips"_s, static_cast<qint64>(mips.size())}}};
        });

    add({.name = u"material.preview"_s,
         .description = u"A picture of a material on a sphere (the material editor's preview, drawn on the CPU: one "
                        u"sun and a soft sky, no shadows or reflections), as a PNG."_s,
         .kind = CommandKind::Query,
         .parameters = objectSchema(
             {{.name = u"material"_s, .schema = assetParameter(u"The material."_s), .required = true},
              {.name = u"size"_s,
               .schema = propertySchema(u"integer"_s, u"The picture's side in pixels, 16 to 1024; 256 by default."_s),
               .required = false}})},
        [this](const QJsonObject& parameters) -> Result<CommandOutcome>
        {
            Result<AssetId> id =
                assetOf(parameters.value(u"material").toString(), {Assets::c_materialExtension.data()});
            Result<Assets::MaterialParameters> values =
                id ? Assets::resolveMaterial(*id, [this](AssetId material)
                                             { return Assets::loadMaterial(m_deps.assets, material); })
                   : Result<Assets::MaterialParameters>{Unexpected<Error>{id.error()}};
            if (!values)
            {
                return Unexpected<Error>{values.error()};
            }
            // The textures as the preview reads them: full size, every channel, as stored (sRGB for colour).
            std::unordered_map<AssetId, QImage> pictures;
            const auto pictureOf = [this, &pictures](AssetId texture) -> const QImage*
            {
                if (const auto found = pictures.find(texture); found != pictures.end())
                {
                    return &found->second;
                }
                Result<const Assets::CookedTexture*> cooked = previewTexture(texture);
                QImage picture = cooked ? mipPicture((*cooked)->mips.front()) : QImage{};
                return &pictures.insert_or_assign(texture, std::move(picture)).first->second;
            };
            const int size = std::clamp(parameters.value(u"size").toInt(256), 16, 1024);
            const QImage preview = renderMaterialPreview(*values, pictureOf, size);
            return CommandOutcome{.result = QJsonObject{{u"png"_s, pngBase64(preview)}, {u"size"_s, size}}};
        });

    add({.name = u"material.list"_s,
         .description = u"The project's materials (with a .meta), by path, with their asset IDs: what "
                        u"MeshRenderer.materials can name."_s,
         .kind = CommandKind::Query},
        [this](const QJsonObject&) -> Result<CommandOutcome>
        {
            std::vector<std::pair<QString, QString>> found; // path, ID
            for (const Assets::AssetRecord& record : m_deps.assets.records())
            {
                if (record.sourcePath.ends_with(Assets::c_materialExtension))
                {
                    found.emplace_back(
                        QString::fromStdString(record.sourcePath.substr(record.sourcePath.find('/') + 1)),
                        idText(record.id));
                }
            }
            std::ranges::sort(found);
            QJsonArray materials;
            for (const auto& [path, id] : found)
            {
                materials.append(QJsonObject{{u"path"_s, path}, {u"id"_s, id}});
            }
            return CommandOutcome{.result = QJsonObject{{u"materials"_s, materials}}};
        });

    add({.name = u"animation.list"_s,
         .description = u"The animations in the project's models, by name, with their asset IDs: what "
                        u"Animator.animation can name. 'seconds' is given for models the scene has loaded."_s,
         .kind = CommandKind::Query},
        [this](const QJsonObject&) -> Result<CommandOutcome>
        {
            QJsonArray animations;
            for (const auto& [id, name] : m_deps.world.animationNames())
            {
                QJsonObject entry{{u"name"_s, QString::fromStdString(name)}, {u"id"_s, idText(id)}};
                if (const auto clip = m_deps.world.animationLibrary().clip(id))
                {
                    entry.insert(u"seconds"_s, static_cast<double>(clip->duration));
                }
                animations.append(entry);
            }
            return CommandOutcome{.result = QJsonObject{{u"animations"_s, animations}}};
        });

    add({.name = u"mesh.slots"_s,
         .description =
             u"A mesh's material slots (the model's materials it was made with), for MeshRenderer.materials: "
             u"materials[slot] overrides that slot."_s,
         .kind = CommandKind::Query,
         .parameters = objectSchema({{.name = u"mesh"_s,
                                      .schema = propertySchema(u"string"_s, u"The mesh's asset ID."_s),
                                      .required = true}})},
        [this](const QJsonObject& parameters) -> Result<CommandOutcome>
        {
            const Result<Uuid> uuid = Uuid::parse(parameters.value(u"mesh").toString().toStdString());
            Result<AssetId> mesh = uuid ? AssetId::fromUuid(*uuid) : Result<AssetId>{Unexpected<Error>{uuid.error()}};
            if (!mesh)
            {
                return Unexpected<Error>{mesh.error()};
            }
            QJsonArray slotList;
            for (const GameWorld::MaterialSlot& slot : m_deps.world.materialSlots(*mesh))
            {
                slotList.append(QJsonObject{{u"slot"_s, static_cast<qint64>(slot.slot)},
                                            {u"name"_s, QString::fromStdString(slot.name)}});
            }
            return CommandOutcome{.result = QJsonObject{{u"slots"_s, slotList}}};
        });
}
} // namespace Meow2::Editor
