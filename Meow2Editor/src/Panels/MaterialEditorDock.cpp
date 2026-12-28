/// @file
/// @brief MaterialEditorDock (MaterialEditorDock.h).

#include "Panels/MaterialEditorDock.h"

#include "Editing/MaterialPreview.h"
#include "Panels/NumberScrub.h"

#include <algorithm>
#include <cmath>
#include <QApplication>
#include <QCheckBox>
#include <QColorDialog>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QLabel>
#include <QPushButton>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QVBoxLayout>

namespace Meow2::Editor
{
using namespace Qt::StringLiterals;

namespace
{
/// @brief The preview's size, in pixels.
constexpr int c_previewSize = 200;

/// @brief Each value's name for people, by MaterialParam.
constexpr std::array<const char*, static_cast<std::size_t>(Assets::MaterialParam::Count)> c_labels{
    "Base colour",
    "Base colour texture",
    "Metallic",
    "Roughness",
    "Metal/rough texture",
    "Normal map",
    "Normal strength",
    "Occlusion texture",
    "Occlusion",
    "Emissive",
    "Emissive texture",
    "Alpha",
    "Alpha cutoff",
    "Double-sided",
    "Clear coat",
    "Coat texture",
    "Coat roughness",
    "Coat roughness texture",
    "Coat normal map",
    "Coat normal strength",
    "Sheen",
    "Sheen texture",
    "Sheen roughness",
    "Sheen roughness texture",
    "Specular",
    "Specular texture",
    "Specular colour",
    "Specular colour texture",
    "Index of refraction",
    "Transmission",
    "Transmission texture",
    "Thickness",
    "Thickness texture",
    "Tint inside",
    "Tint distance",
    "Edge glow",
    "Edge width",
    "Grid glow",
    "Grid spacing",
    "Grid line width"};

/// @brief What a value does, where its name doesn't say it; empty for the others.
QString tipOf(Assets::MaterialParam param)
{
    switch (param)
    {
        case Assets::MaterialParam::ClearCoat:
            return u"A thin clear layer on top, as on car paint or varnished wood"_s;
        case Assets::MaterialParam::SheenColor:
            return u"The soft glow at the edges of cloth and velvet; black for none"_s;
        case Assets::MaterialParam::Specular:
            return u"How strongly it reflects; metals ignore it"_s;
        case Assets::MaterialParam::SpecularColor:
            return u"Tints reflections seen face on; metals ignore it"_s;
        case Assets::MaterialParam::Ior:
            return u"How much it bends light, so how much it reflects: water 1.33, most things 1.5, diamond 2.4"_s;
        case Assets::MaterialParam::Transmission:
            return u"How much light passes through, as in glass and water; roughness makes it frosted"_s;
        case Assets::MaterialParam::Thickness:
            return u"How much glass there is behind the surface: bends and tints what's seen; 0 for a thin sheet"_s;
        case Assets::MaterialParam::AttenuationColor:
            return u"What white light becomes after the tint distance inside"_s;
        case Assets::MaterialParam::AttenuationDistance:
            return u"How far light goes inside before it has the tint; 0 keeps it clear"_s;
        case Assets::MaterialParam::EdgeColor:
            return u"Light at the outline, as on a force field or a highlighted object; best on round shapes; black "
                   u"for "
                   u"none"_s;
        case Assets::MaterialParam::EdgeWidth:
            return u"How far the edge glow reaches in from the outline"_s;
        case Assets::MaterialParam::GridColor:
            return u"Glowing lines all over it, as on a neon arena or a hologram; needs no textures; black for none"_s;
        case Assets::MaterialParam::GridSize:
            return u"Metres from line to line, however the object is scaled"_s;
        case Assets::MaterialParam::GridWidth:
            return u"How wide the lines are, in metres"_s;
        default:
            return {};
    }
}

/// @brief The heading a value starts a section with; null for the others.
const char* headingAt(Assets::MaterialParam param)
{
    switch (param)
    {
        case Assets::MaterialParam::ClearCoat:
            return "<b>Coatings and reflections</b>";
        case Assets::MaterialParam::Transmission:
            return "<b>Glass and liquids</b>";
        case Assets::MaterialParam::EdgeColor:
            return "<b>Glow</b>";
        default:
            return nullptr;
    }
}

/// @brief The largest number a value can be set to here.
double largest(Assets::MaterialParam param)
{
    switch (param)
    {
        case Assets::MaterialParam::NormalScale:
        case Assets::MaterialParam::ClearCoatNormalScale:
            return 10.0;
        case Assets::MaterialParam::Ior: // models can ask for full reflections with a very high one
        case Assets::MaterialParam::Thickness:
        case Assets::MaterialParam::GridSize:
            return 1000.0;
        case Assets::MaterialParam::GridWidth:
            return 100.0;
        case Assets::MaterialParam::AttenuationDistance:
            return 100000.0;
        default:
            return 1.0;
    }
}

/// @brief The smallest number a value can be set to here.
double smallest(Assets::MaterialParam param)
{
    switch (param)
    {
        case Assets::MaterialParam::Ior:
            return 1.0;
        case Assets::MaterialParam::GridSize:
            return 0.01;
        default:
            return 0.0;
    }
}

/// @brief Whether a colour is light the material gives off, which can be brighter than white.
bool isLight(Assets::MaterialParam param)
{
    return param == Assets::MaterialParam::Emissive || param == Assets::MaterialParam::EdgeColor ||
           param == Assets::MaterialParam::GridColor;
}

/// @brief Linear 0..1 to an sRGB-encoded 0..255 channel, for swatches.
int srgbByte(double linear)
{
    linear = std::clamp(linear, 0.0, 1.0);
    const double encoded = linear <= 0.0031308 ? linear * 12.92 : 1.055 * std::pow(linear, 1.0 / 2.4) - 0.055;
    return static_cast<int>(std::lround(encoded * 255.0));
}

/// @brief An sRGB-encoded 0..1 channel to linear.
double linearOf(double encoded)
{
    return encoded <= 0.04045 ? encoded / 12.92 : std::pow((encoded + 0.055) / 1.055, 2.4);
}

/// @brief A colour value's [r, g, b, a] in doubles, for the widgets (Qt's colours and spin boxes are double).
struct Rgba
{
    double r = 0.0; ///< Red, linear.
    double g = 0.0; ///< Green, linear.
    double b = 0.0; ///< Blue, linear.
    double a = 1.0; ///< Alpha.
};

Rgba rgbaOf(const QJsonValue& json)
{
    const QJsonArray array = json.toArray();
    return {array.at(0).toDouble(), array.at(1).toDouble(), array.at(2).toDouble(), array.at(3).toDouble(1.0)};
}

/// @brief A colour value's [r, g, b, a] as a Math::Color.
Math::Color colorOf(const QJsonValue& json)
{
    const QJsonArray array = json.toArray();
    return {static_cast<float>(array.at(0).toDouble()), static_cast<float>(array.at(1).toDouble()),
            static_cast<float>(array.at(2).toDouble()), static_cast<float>(array.at(3).toDouble(1.0))};
}
} // namespace

MaterialEditorDock::MaterialEditorDock(EditorCommandRegistry& commands, QString material,
                                       std::function<std::uint64_t()> revision, Log::Logger& log, QWidget* parent)
    : QDockWidget(u"Material"_s, parent)
    , m_commands(commands)
    , m_material(std::move(material))
    , m_revision(std::move(revision))
    , m_log(log)
{
    setObjectName(u"Material "_s + m_material); // unique, so QMainWindow::saveState() can tell the editors apart
    setAttribute(Qt::WA_DeleteOnClose);
    auto* scroll = new QScrollArea(this);
    scroll->setWidgetResizable(true);
    auto* content = new QWidget(scroll);
    auto* layout = new QVBoxLayout(content);
    layout->setContentsMargins(8, 8, 8, 8);

    m_previewLabel = new QLabel(content);
    m_previewLabel->setObjectName(u"MaterialPreview"_s);
    m_previewLabel->setFixedSize(c_previewSize, c_previewSize);
    m_previewLabel->setToolTip(u"A preview: one sun and a soft sky, no shadows or reflections"_s);
    layout->addWidget(m_previewLabel, 0, Qt::AlignHCenter);
    m_parentLabel = new QLabel(content);
    m_parentLabel->setWordWrap(true);
    layout->addWidget(m_parentLabel);

    auto* grid = new QGridLayout();
    grid->setColumnStretch(2, 1);
    int line = 0;
    for (std::size_t i = 0; i < m_rows.size(); ++i)
    {
        const auto param = static_cast<Assets::MaterialParam>(i);
        const Assets::MaterialParamInfo& info = Assets::materialParams()[i];
        Row& row = m_rows[i];
        row.overrideBox = new QCheckBox(content);
        row.overrideBox->setToolTip(u"Override: this instance's own value. Off: the parent's."_s);
        connect(row.overrideBox, &QCheckBox::toggled, this,
                [this, param](bool overriding)
                {
                    if (m_updating)
                    {
                        return;
                    }
                    if (overriding)
                    {
                        // Keep what it shows now (the parent's) as the instance's own.
                        setValue(param, m_shown.value(u"values").toObject().value(QString::fromUtf8(
                                            Assets::materialParams()[static_cast<std::size_t>(param)].name)));
                    }
                    else
                    {
                        inherit(param);
                    }
                });
        row.label = new QLabel(QString::fromLatin1(c_labels[i]), content);
        row.label->setToolTip(tipOf(param));
        switch (info.kind)
        {
            case Assets::MaterialValueKind::Color:
            {
                auto* swatch = new QPushButton(content);
                swatch->setMinimumWidth(80);
                swatch->setToolTip(u"Pick a colour"_s);
                connect(swatch, &QPushButton::clicked, this,
                        [this, param]
                        {
                            const Rgba now = rgbaOf(m_shown.value(u"values").toObject().value(
                                QString::fromUtf8(Assets::materialParams()[static_cast<std::size_t>(param)].name)));
                            const double brightness = std::max({1.0, now.r, now.g, now.b});
                            const QColor picked = QColorDialog::getColor(
                                QColor(srgbByte(now.r / brightness), srgbByte(now.g / brightness),
                                       srgbByte(now.b / brightness), srgbByte(now.a)),
                                this, u"Colour"_s, QColorDialog::ShowAlphaChannel);
                            if (picked.isValid())
                            {
                                // The picker works in sRGB; materials hold linear light. Glows keep their brightness.
                                setValue(param, QJsonArray{linearOf(static_cast<double>(picked.redF())) * brightness,
                                                           linearOf(static_cast<double>(picked.greenF())) * brightness,
                                                           linearOf(static_cast<double>(picked.blueF())) * brightness,
                                                           static_cast<double>(picked.alphaF())});
                            }
                        });
                row.editor = swatch;
                if (isLight(param))
                {
                    auto* brightness = new QDoubleSpinBox(content);
                    brightness->setRange(0.0, 1000.0);
                    brightness->setSingleStep(0.5);
                    brightness->setPrefix(u"× "_s);
                    brightness->setToolTip(u"Brightness: light can be brighter than white"_s);
                    // The colour with the box's brightness; white if it had none.
                    const auto scaled = [this, param, brightness]
                    {
                        const Rgba now = rgbaOf(m_shown.value(u"values").toObject().value(
                            QString::fromUtf8(Assets::materialParams()[static_cast<std::size_t>(param)].name)));
                        const double old = std::max({now.r, now.g, now.b});
                        const double scale = old > 0.0 ? brightness->value() / old : 0.0;
                        return old > 0.0
                                   ? QJsonArray{now.r * scale, now.g * scale, now.b * scale, now.a}
                                   : QJsonArray{brightness->value(), brightness->value(), brightness->value(), 1.0};
                    };
                    const auto save = [this, param, scaled]
                    {
                        setValue(param, scaled());
                    };
                    connect(brightness, &QDoubleSpinBox::editingFinished, this,
                            [this, save]
                            {
                                if (!m_updating)
                                {
                                    save();
                                }
                            });
                    scrubValue(
                        param, *brightness, c_numberScrubStep,
                        [this, param, scaled]
                        {
                            static_cast<void>(Assets::setMaterialValue(m_values, param, colorOf(QJsonValue{scaled()})));
                        },
                        save);
                    row.extra = brightness;
                }
                break;
            }
            case Assets::MaterialValueKind::Float:
            {
                auto* number = new QDoubleSpinBox(content);
                number->setRange(smallest(param), largest(param));
                number->setSingleStep(0.05);
                number->setDecimals(3);
                connect(number, &QDoubleSpinBox::editingFinished, this,
                        [this, param, number]
                        {
                            if (!m_updating)
                            {
                                setValue(param, number->value());
                            }
                        });
                scrubValue(
                    param, *number, largest(param) > 1.0 ? c_numberScrubStep : c_colorScrubStep, // 0..1: finer
                    [this, param, number]
                    {
                        static_cast<void>(
                            Assets::setMaterialValue(m_values, param, static_cast<float>(number->value())));
                    },
                    [this, param, number] { setValue(param, number->value()); });
                row.editor = number;
                break;
            }
            case Assets::MaterialValueKind::Texture:
            {
                auto* texture = new QComboBox(content);
                texture->setToolTip(u"A texture of the project, or none"_s);
                connect(texture, &QComboBox::activated, this,
                        [this, param, texture] { setValue(param, texture->currentData().toString()); });
                row.editor = texture;
                break;
            }
            case Assets::MaterialValueKind::Bool:
            {
                auto* flag = new QCheckBox(content);
                connect(flag, &QCheckBox::toggled, this,
                        [this, param](bool on)
                        {
                            if (!m_updating)
                            {
                                setValue(param, on);
                            }
                        });
                row.editor = flag;
                break;
            }
            case Assets::MaterialValueKind::Alpha:
            {
                auto* alpha = new QComboBox(content);
                alpha->addItem(u"Opaque"_s, u"opaque"_s);
                alpha->addItem(u"Mask (cut out below the cutoff)"_s, u"mask"_s);
                alpha->addItem(u"Blend (see-through)"_s, u"blend"_s);
                connect(alpha, &QComboBox::activated, this,
                        [this, param, alpha] { setValue(param, alpha->currentData().toString()); });
                row.editor = alpha;
                break;
            }
        }
        if (const char* heading = headingAt(param); heading != nullptr)
        {
            grid->addWidget(new QLabel(QString::fromLatin1(heading), content), line, 0, 1, 3);
            ++line;
        }
        grid->addWidget(row.overrideBox, line, 0);
        grid->addWidget(row.label, line, 1);
        if (row.extra != nullptr)
        {
            auto* pair = new QHBoxLayout();
            pair->addWidget(row.editor, 1);
            pair->addWidget(row.extra);
            grid->addLayout(pair, line, 2);
        }
        else
        {
            grid->addWidget(row.editor, line, 2);
        }
        ++line;
    }
    layout->addLayout(grid);
    layout->addStretch(1);
    scroll->setWidget(content);
    setWidget(scroll);
    setMinimumSize(280, 300);
    fillTextureLists();
    load();
}

void MaterialEditorDock::scrubValue(Assets::MaterialParam param, QDoubleSpinBox& box, double step,
                                    std::function<void()> show, std::function<void()> save)
{
    QDoubleSpinBox* number = &box;
    auto* scrub = new NumberScrub( // owned by the box (its Qt parent)
        box, step,
        {.value = [number] { return number->value(); },
         .set =
             [number](double value)
         {
             const QSignalBlocker quiet{number};
             number->setValue(value);
         },
         .begin = {},
         .preview =
             [this, show = std::move(show)]
         {
             show();
             renderPreview();
         },
         .commit =
             [this, save = std::move(save)]
         {
             m_scrubbing = false;
             save();
         },
         .cancel = [this] { m_scrubbing = false; },
         .press =
             [this]
         {
             m_scrubbing = true;
         }});
    scrub->addHandle(*m_rows[static_cast<std::size_t>(param)].label);
}

void MaterialEditorDock::refresh()
{
    if (m_scrubbing)
    {
        if ((QApplication::mouseButtons() & Qt::LeftButton) != 0)
        {
            return; // a number is being dragged: it isn't put back under the mouse
        }
        m_scrubbing = false; // the button is up: the drag ended, here or elsewhere
    }
    const std::uint64_t revision = m_revision ? m_revision() : 0;
    if (revision != m_shownRevision)
    {
        fillTextureLists(); // a texture may have been added
        load();
    }
}

void MaterialEditorDock::fillTextureLists()
{
    const Result<QJsonValue> listed = m_commands.execute(u"asset.list");
    const QJsonArray textures = listed ? listed->toObject().value(u"textures").toArray() : QJsonArray{};
    m_updating = true;
    for (std::size_t i = 0; i < m_rows.size(); ++i)
    {
        if (Assets::materialParams()[i].kind != Assets::MaterialValueKind::Texture)
        {
            continue;
        }
        auto* combo = static_cast<QComboBox*>(m_rows[i].editor);
        const QString current = combo->currentData().toString();
        combo->clear();
        combo->addItem(u"(none)"_s, QString{});
        for (const QJsonValue& path : textures)
        {
            combo->addItem(path.toString().section(u'/', -1), path.toString());
            combo->setItemData(combo->count() - 1, path.toString(), Qt::ToolTipRole);
        }
        combo->setCurrentIndex(std::max(0, combo->findData(current)));
    }
    m_updating = false;
}

void MaterialEditorDock::load()
{
    m_shownRevision = m_revision ? m_revision() : 0;
    const Result<QJsonValue> got = m_commands.execute(u"material.get", {{u"material"_s, m_material}});
    if (!got)
    {
        m_parentLabel->setText(u"Can't be shown: "_s + QString::fromStdString(got.error().message));
        MEOW2_LOG_WARN(m_log, "material.get: {}", got.error());
        return;
    }
    m_shown = got->toObject();
    const QString path = m_shown.value(u"path").toString();
    setWindowTitle(path.section(u'/', -1));
    setToolTip(path);
    const bool instance = !m_shown.value(u"parent").toString().isEmpty();
    m_parentLabel->setText(
        instance ? u"Instance of <b>%1</b>: ticked values are its own, the rest come from the parent."_s.arg(
                       m_shown.value(u"parentPath").toString().toHtmlEscaped())
                 : u"Material: an instance of it can change some of these values."_s);
    const QJsonObject values = m_shown.value(u"values").toObject();
    const QJsonObject paths = m_shown.value(u"texturePaths").toObject();
    const QJsonArray overridden = m_shown.value(u"overridden").toArray();

    m_updating = true;
    for (std::size_t i = 0; i < m_rows.size(); ++i)
    {
        const auto param = static_cast<Assets::MaterialParam>(i);
        const Assets::MaterialParamInfo& info = Assets::materialParams()[i];
        const QString name = QString::fromUtf8(info.name);
        const QJsonValue value = values.value(name);
        Row& row = m_rows[i];
        const bool own = !instance || overridden.contains(name);
        row.overrideBox->setVisible(instance);
        row.overrideBox->setChecked(own);
        row.editor->setEnabled(own || !instance);
        if (row.extra != nullptr)
        {
            row.extra->setEnabled(own || !instance);
        }
        row.label->setEnabled(own);
        if (info.kind == Assets::MaterialValueKind::Float || row.extra != nullptr)
        {
            row.label->setCursor(own ? Qt::SizeHorCursor : Qt::ArrowCursor); // a parent's value can't be dragged
        }
        switch (info.kind)
        {
            case Assets::MaterialValueKind::Color:
            {
                const Rgba color = rgbaOf(value);
                const double brightness = std::max({1.0, color.r, color.g, color.b});
                const QColor shown(srgbByte(color.r / brightness), srgbByte(color.g / brightness),
                                   srgbByte(color.b / brightness));
                auto* swatch = static_cast<QPushButton*>(row.editor);
                swatch->setStyleSheet(
                    u"QPushButton { background: %1; border: 1px solid #34343A; }"_s.arg(shown.name()));
                swatch->setText(
                    u"%1, %2, %3"_s.arg(color.r, 0, 'g', 3).arg(color.g, 0, 'g', 3).arg(color.b, 0, 'g', 3));
                swatch->setToolTip(
                    u"Linear RGB %1, %2, %3, alpha %4"_s.arg(color.r).arg(color.g).arg(color.b).arg(color.a));
                if (auto* brightnessBox = static_cast<QDoubleSpinBox*>(row.extra))
                {
                    brightnessBox->setValue(std::max({color.r, color.g, color.b}));
                }
                break;
            }
            case Assets::MaterialValueKind::Float:
                static_cast<QDoubleSpinBox*>(row.editor)->setValue(value.toDouble());
                break;
            case Assets::MaterialValueKind::Texture:
            {
                auto* combo = static_cast<QComboBox*>(row.editor);
                combo->setCurrentIndex(std::max(0, combo->findData(paths.value(name).toString())));
                break;
            }
            case Assets::MaterialValueKind::Bool:
                static_cast<QCheckBox*>(row.editor)->setChecked(value.toBool());
                break;
            case Assets::MaterialValueKind::Alpha:
            {
                auto* combo = static_cast<QComboBox*>(row.editor);
                combo->setCurrentIndex(std::max(0, combo->findData(value.toString())));
                break;
            }
        }

        // The values as drawn, for the preview.
        Assets::MaterialValue parsed{0.0F};
        switch (info.kind)
        {
            case Assets::MaterialValueKind::Color:
                parsed = colorOf(value);
                break;
            case Assets::MaterialValueKind::Float:
                parsed = static_cast<float>(value.toDouble());
                break;
            case Assets::MaterialValueKind::Texture:
            {
                const Result<Uuid> uuid = Uuid::parse(value.toString().toStdString());
                const Result<AssetId> id = uuid ? AssetId::fromUuid(*uuid) : Result<AssetId>{AssetId{}};
                parsed = id ? *id : AssetId{};
                break;
            }
            case Assets::MaterialValueKind::Bool:
                parsed = value.toBool();
                break;
            case Assets::MaterialValueKind::Alpha:
                parsed =
                    Assets::parseMaterialAlpha(value.toString().toStdString()).value_or(Assets::MaterialAlpha::Opaque);
                break;
        }
        static_cast<void>(Assets::setMaterialValue(m_values, param, parsed));
    }
    m_updating = false;
    drawPreview();
}

const QImage* MaterialEditorDock::textureImage(AssetId texture)
{
    if (const auto found = m_textures.find(texture); found != m_textures.end())
    {
        return &found->second;
    }
    const Result<QJsonValue> image = m_commands.execute(
        u"texture.image", {{u"texture"_s, QString::fromStdString(texture.uuid().toString())}, {u"maxSize"_s, 256}});
    QImage picture;
    if (image)
    {
        picture =
            QImage::fromData(QByteArray::fromBase64(image->toObject().value(u"png").toString().toLatin1()), "PNG");
    }
    return &m_textures.insert_or_assign(texture, std::move(picture)).first->second;
}

void MaterialEditorDock::drawPreview()
{
    m_textures.clear(); // a texture's settings may have changed (normal map, data)
    renderPreview();
}

void MaterialEditorDock::renderPreview()
{
    m_preview =
        renderMaterialPreview(m_values, [this](AssetId texture) { return textureImage(texture); }, c_previewSize);
    m_previewLabel->setPixmap(QPixmap::fromImage(m_preview));
}

void MaterialEditorDock::setValue(Assets::MaterialParam param, const QJsonValue& value)
{
    const Result<QJsonValue> set = m_commands.execute(
        u"material.set",
        {{u"material"_s, m_material},
         {u"param"_s, QString::fromUtf8(Assets::materialParams()[static_cast<std::size_t>(param)].name)},
         {u"value"_s, value}});
    if (!set)
    {
        MEOW2_LOG_WARN(m_log, "material.set: {}", set.error());
    }
    load();
}

void MaterialEditorDock::inherit(Assets::MaterialParam param)
{
    const Result<QJsonValue> done = m_commands.execute(
        u"material.inherit",
        {{u"material"_s, m_material},
         {u"param"_s, QString::fromUtf8(Assets::materialParams()[static_cast<std::size_t>(param)].name)}});
    if (!done)
    {
        MEOW2_LOG_WARN(m_log, "material.inherit: {}", done.error());
    }
    load();
}
} // namespace Meow2::Editor
