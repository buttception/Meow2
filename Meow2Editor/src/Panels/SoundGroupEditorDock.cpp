/// @file
/// @brief SoundGroupEditorDock (SoundGroupEditorDock.h).

#include "Panels/SoundGroupEditorDock.h"

#include <Meow2/Assets/Sound/SoundGroup.h>

#include <QComboBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QLabel>
#include <QListWidget>
#include <QPushButton>
#include <QVBoxLayout>

namespace Meow2::Editor
{
using namespace Qt::StringLiterals;

namespace
{
/// @brief A 0..1 spin box in steps of 0.05.
QDoubleSpinBox* variationBox(const QString& name, QWidget* parent)
{
    auto* box = new QDoubleSpinBox(parent);
    box->setObjectName(name);
    box->setRange(0.0, 1.0);
    box->setSingleStep(0.05);
    box->setDecimals(2);
    return box;
}
} // namespace

SoundGroupEditorDock::SoundGroupEditorDock(EditorCommandRegistry& commands, QString soundGroup,
                                           std::function<std::uint64_t()> revision,
                                           std::function<QStringList()> chooseSounds, Log::Logger& log, QWidget* parent)
    : QDockWidget(soundGroup.section(u'/', -1), parent)
    , m_commands(commands)
    , m_soundGroup(std::move(soundGroup))
    , m_revision(std::move(revision))
    , m_chooseSounds(std::move(chooseSounds))
    , m_log(log)
{
    setObjectName(u"SoundGroupEditor:"_s + m_soundGroup);
    setAttribute(Qt::WA_DeleteOnClose);
    auto* content = new QWidget(this);
    auto* layout = new QVBoxLayout(content);
    layout->setContentsMargins(8, 6, 8, 8);
    layout->addWidget(new QLabel(u"Sounds (one plays each time)"_s, content));
    m_list = new QListWidget(content);
    m_list->setObjectName(u"SoundList"_s);
    m_list->setSelectionMode(QAbstractItemView::ExtendedSelection);
    layout->addWidget(m_list, 1);

    auto* buttons = new QHBoxLayout();
    auto* add = new QPushButton(u"Add…"_s, content);
    add->setObjectName(u"AddSounds"_s);
    add->setEnabled(static_cast<bool>(m_chooseSounds));
    auto* remove = new QPushButton(u"Remove"_s, content);
    remove->setObjectName(u"RemoveSounds"_s);
    auto* play = new QPushButton(u"Play"_s, content);
    play->setObjectName(u"PlayGroup"_s);
    buttons->addWidget(add);
    buttons->addWidget(remove);
    buttons->addStretch(1);
    buttons->addWidget(play);
    layout->addLayout(buttons);

    auto* form = new QFormLayout();
    m_pick = new QComboBox(content);
    m_pick->setObjectName(u"Pick"_s);
    for (const std::string_view name : Assets::c_soundPickNames)
    {
        m_pick->addItem(QString::fromUtf8(name.data(), static_cast<qsizetype>(name.size())));
    }
    form->addRow(u"Pick"_s, m_pick);
    m_volumeVariation = variationBox(u"VolumeVariation"_s, content);
    form->addRow(u"Volume variation"_s, m_volumeVariation);
    m_pitchVariation = variationBox(u"PitchVariation"_s, content);
    form->addRow(u"Pitch variation"_s, m_pitchVariation);
    layout->addLayout(form);
    setWidget(content);

    connect(add, &QPushButton::clicked, this,
            [this]
            {
                const QStringList chosen = m_chooseSounds();
                if (!chosen.isEmpty())
                {
                    set({{u"sounds"_s, QJsonArray::fromStringList(sounds() + chosen)}});
                }
            });
    connect(remove, &QPushButton::clicked, this,
            [this]
            {
                QStringList kept;
                for (int row = 0; row < m_list->count(); ++row)
                {
                    if (!m_list->item(row)->isSelected())
                    {
                        kept.append(m_list->item(row)->text());
                    }
                }
                if (kept.size() != m_list->count())
                {
                    set({{u"sounds"_s, QJsonArray::fromStringList(kept)}});
                }
            });
    connect(play, &QPushButton::clicked, this,
            [this]
            {
                if (const Result<QJsonValue> ran = m_commands.execute(u"sound.preview"_s, {{u"sound"_s, m_soundGroup}});
                    !ran)
                {
                    MEOW2_LOG_WARN(m_log, "sound.preview: {}", ran.error());
                }
            });
    connect(m_pick, &QComboBox::textActivated, this,
            [this](const QString& text)
            {
                if (!m_loading)
                {
                    set({{u"pick"_s, text}});
                }
            });
    for (const auto& [box, key] :
         {std::pair{m_volumeVariation, u"volumeVariation"_s}, std::pair{m_pitchVariation, u"pitchVariation"_s}})
    {
        connect(box, &QDoubleSpinBox::editingFinished, this,
                [this, box, key]
                {
                    if (!m_loading)
                    {
                        set({{key, box->value()}}); // soundGroup.set ignores a value that didn't change
                    }
                });
    }
    refresh();
}

void SoundGroupEditorDock::refresh()
{
    const std::uint64_t now = m_revision ? m_revision() : 0;
    if (now == m_shownRevision)
    {
        return;
    }
    m_shownRevision = now;
    load();
}

void SoundGroupEditorDock::load()
{
    const Result<QJsonValue> info = m_commands.execute(u"soundGroup.info"_s, {{u"soundGroup"_s, m_soundGroup}});
    if (!info)
    {
        MEOW2_LOG_WARN(m_log, "soundGroup.info: {}", info.error());
        return;
    }
    const QJsonObject group = info->toObject();
    m_loading = true;
    m_list->clear();
    for (const QJsonValue& sound : group.value(u"sounds").toArray())
    {
        const QJsonObject entry = sound.toObject();
        const QString path = entry.value(u"path").toString();
        m_list->addItem(path.isEmpty() ? u"(missing sound)"_s : path);
        m_list->item(m_list->count() - 1)->setToolTip(u"ID: "_s + entry.value(u"id").toString());
    }
    m_pick->setCurrentText(group.value(u"pick").toString());
    m_volumeVariation->setValue(group.value(u"volumeVariation").toDouble());
    m_pitchVariation->setValue(group.value(u"pitchVariation").toDouble());
    m_loading = false;
}

void SoundGroupEditorDock::set(QJsonObject fields)
{
    fields.insert(u"soundGroup"_s, m_soundGroup);
    if (const Result<QJsonValue> ran = m_commands.execute(u"soundGroup.set"_s, fields); !ran)
    {
        MEOW2_LOG_WARN(m_log, "soundGroup.set: {}", ran.error());
    }
    refresh(); // its own edit bumps the revision
}

QStringList SoundGroupEditorDock::sounds() const
{
    QStringList list;
    for (int row = 0; row < m_list->count(); ++row)
    {
        list.append(m_list->item(row)->text());
    }
    return list;
}
} // namespace Meow2::Editor
