/// @file
/// @brief AudioDock (AudioDock.h).

#include "Panels/AudioDock.h"

#include "EditorTheme.h"
#include "Panels/FittingScrollArea.h"

#include <QHeaderView>
#include <QJsonArray>
#include <QLabel>
#include <QStringList>
#include <QTableWidget>
#include <QVBoxLayout>

namespace Meow2::Editor
{
using namespace Qt::StringLiterals;

namespace
{
/// @brief A read-only table with the given columns, the first stretched.
QTableWidget* makeTable(const QStringList& columns, const QString& name, const QFont& font, QWidget* parent)
{
    auto* table = new QTableWidget(0, static_cast<int>(columns.size()), parent);
    table->setObjectName(name);
    table->setHorizontalHeaderLabels(columns);
    table->verticalHeader()->hide();
    table->horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
    table->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table->setSelectionMode(QAbstractItemView::NoSelection);
    table->setFont(font);
    return table;
}

/// @brief Sets a cell's text, making the item on first use.
void setCell(QTableWidget& table, int row, int column, const QString& text)
{
    QTableWidgetItem* item = table.item(row, column);
    if (item == nullptr)
    {
        item = new QTableWidgetItem();
        table.setItem(row, column, item);
    }
    item->setText(text);
}

/// @brief "0.80".
QString number(const QJsonValue& value)
{
    return QString::number(value.toDouble(), 'f', 2);
}

/// @brief "1:05".
QString clockText(double seconds)
{
    const auto whole = static_cast<qint64>(seconds);
    return u"%1:%2"_s.arg(whole / 60).arg(whole % 60, 2, 10, QChar{u'0'});
}
} // namespace

AudioDock::AudioDock(EditorCommandRegistry& commands, QWidget* parent)
    : QDockWidget(u"Audio"_s, parent)
    , m_commands(commands)
{
    setObjectName(u"AudioDock"_s); // QMainWindow::saveState() keys docks by object name
    auto* scroll = new FittingScrollArea(this);
    auto* content = new QWidget();
    auto* layout = new QVBoxLayout(content);
    layout->setContentsMargins(8, 6, 8, 8);
    const QFont mono = editorMonospaceFont(); // figures line up in a fixed-width font
    m_status = new QLabel(content);
    m_status->setObjectName(u"AudioStatus"_s);
    m_status->setWordWrap(true);
    layout->addWidget(m_status);
    m_buses = makeTable({u"Bus"_s, u"Volume"_s, u"Level"_s, u"Ducked"_s, u"Effects"_s}, u"BusTable"_s, mono, content);
    m_buses->setMinimumHeight(120);
    layout->addWidget(m_buses);
    m_voices = makeTable({u"Sound"_s, u"Bus"_s, u"Volume"_s, u"Pitch"_s, u"Place"_s, u"Time"_s}, u"VoiceTable"_s, mono,
                         content);
    m_voices->setMinimumHeight(120);
    layout->addWidget(m_voices, 1);
    scroll->setWidget(content);
    scroll->contentChanged();
    setWidget(scroll);
}

void AudioDock::refresh(bool force)
{
    constexpr qint64 c_refreshMilliseconds = 100; // levels move with fades and ducking, so faster than Stats
    if (!force && (!isVisible() || (m_sinceRefresh.isValid() && m_sinceRefresh.elapsed() < c_refreshMilliseconds)))
    {
        return;
    }
    m_sinceRefresh.start();
    if (const Result<QJsonValue> state = m_commands.execute(u"audio.state"_s, {}); state)
    {
        show(state->toObject());
    }
    else
    {
        m_status->setText(QString::fromStdString(state.error().message));
    }
}

void AudioDock::show(const QJsonObject& state)
{
    if (!state.value(u"available").toBool())
    {
        m_status->setText(u"No sound in this editor (%1)."_s.arg(state.value(u"library").toString()));
        m_buses->setRowCount(0);
        m_voices->setRowCount(0);
        return;
    }
    m_status->setText(u"%1, %2 output, %3 Hz · %4 sounds, %5 voices%6"_s.arg(state.value(u"library").toString())
                          .arg(state.value(u"output").toString())
                          .arg(state.value(u"sampleRate").toInteger())
                          .arg(state.value(u"sounds").toInteger())
                          .arg(state.value(u"voices").toInteger())
                          .arg(state.value(u"paused").toBool() ? u" · paused"_s : QString{}));

    const QJsonArray buses = state.value(u"mix").toArray();
    m_buses->setRowCount(static_cast<int>(buses.size()));
    for (int row = 0; row < m_buses->rowCount(); ++row)
    {
        const QJsonObject bus = buses.at(row).toObject();
        QStringList effects;
        for (const QJsonValue& effect : bus.value(u"effects").toArray())
        {
            effects.append(effect.toString());
        }
        const QString duckedBy = bus.value(u"duckedBy").toString();
        setCell(*m_buses, row, 0, bus.value(u"name").toString());
        setCell(*m_buses, row, 1, number(bus.value(u"volume")));
        setCell(*m_buses, row, 2, number(bus.value(u"level")));
        setCell(*m_buses, row, 3,
                duckedBy == u"none"_s ? u"-"_s
                                      : (bus.value(u"ducked").toBool() ? u"yes (%1)"_s : u"no (%1)"_s).arg(duckedBy));
        setCell(*m_buses, row, 4, effects.isEmpty() ? u"-"_s : effects.join(u", "_s));
    }

    const QJsonArray voices = state.value(u"playing").toArray();
    m_voices->setRowCount(static_cast<int>(voices.size()));
    for (int row = 0; row < m_voices->rowCount(); ++row)
    {
        const QJsonObject voice = voices.at(row).toObject();
        QString place = u"-"_s;
        if (voice.contains(u"position"))
        {
            place = u"%1 %2 m"_s.arg(voice.value(u"planar").toBool() ? u"2D"_s : u"3D"_s)
                        .arg(voice.value(u"distance").toDouble(), 0, 'f', 1);
        }
        QString sound = voice.value(u"sound").toString();
        if (voice.value(u"loop").toBool())
        {
            sound += u" (loop)"_s;
        }
        if (voice.value(u"stopping").toBool())
        {
            sound += u" (stopping)"_s;
        }
        setCell(*m_voices, row, 0, sound);
        setCell(*m_voices, row, 1, voice.value(u"bus").toString());
        setCell(*m_voices, row, 2, number(voice.value(u"volume")));
        setCell(*m_voices, row, 3, number(voice.value(u"pitch")));
        setCell(*m_voices, row, 4, place);
        setCell(*m_voices, row, 5,
                u"%1 / %2"_s.arg(clockText(voice.value(u"seconds").toDouble()))
                    .arg(clockText(voice.value(u"length").toDouble())));
    }
}
} // namespace Meow2::Editor
