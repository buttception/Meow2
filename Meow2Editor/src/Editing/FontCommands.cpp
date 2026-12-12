/// @file
/// @brief AssetCommands' font command (`font.info`; AssetCommands.h).

#include "Commands/CommandSchema.h"
#include "Editing/AssetCommands.h"

#include <Meow2/Assets/AssetManager.h>
#include <Meow2/Assets/Font/Font.h>

#include <QJsonObject>

namespace Meow2::Editor
{
using namespace Qt::StringLiterals;

void AssetCommands::registerFontCommands()
{
    const auto add = [this](CommandInfo info, CommandHandler handler)
    {
        m_names.push_back(info.name);
        [[maybe_unused]] const Result<void> added = m_deps.commands.add(std::move(info), std::move(handler));
    };

    add({.name = u"font.info"_s,
         .description = u"A font asset (.ttf, .otf) as the game UI uses it: its family, the size and spread of its "
                        u"distance-field atlas, the atlas's size, how many characters and kerning pairs it has, and "
                        u"its line height. A font file is given an asset ID (a .meta) the first time."_s,
         .kind = CommandKind::Query,
         .parameters = objectSchema(
             {{.name = u"font"_s,
               .schema = propertySchema(u"string"_s, u"The font. Its asset ID, or its path in the project."_s),
               .required = true}})},
        [this](const QJsonObject& parameters) -> Result<CommandOutcome>
        {
            Result<AssetId> id = assetOf(parameters.value(u"font").toString(), {".ttf", ".otf"});
            if (!id)
            {
                return Unexpected<Error>{id.error()};
            }
            // Cooked here rather than through the asset cache: a query shouldn't keep the font loaded.
            Result<Assets::FontAsset> font = Assets::FontAsset::loadAsset(m_deps.assets, *id);
            if (!font)
            {
                return Unexpected<Error>{font.error()};
            }
            const Assets::FontData& data = font->data;
            return CommandOutcome{.result =
                                      QJsonObject{{u"id"_s, QString::fromStdString(id->uuid().toString())},
                                                  {u"family"_s, QString::fromStdString(data.family)},
                                                  {u"sdfSize"_s, static_cast<double>(data.sdfSize)},
                                                  {u"spread"_s, static_cast<double>(data.spread)},
                                                  {u"atlasWidth"_s, static_cast<qint64>(data.atlasWidth)},
                                                  {u"atlasHeight"_s, static_cast<qint64>(data.atlasHeight)},
                                                  {u"glyphs"_s, static_cast<qint64>(data.glyphs.size())},
                                                  {u"kerningPairs"_s, static_cast<qint64>(data.kerning.size())},
                                                  {u"lineHeight"_s, static_cast<double>(Assets::lineHeightOf(data))}},
                                  .undoStep = std::nullopt};
        });
}
} // namespace Meow2::Editor
