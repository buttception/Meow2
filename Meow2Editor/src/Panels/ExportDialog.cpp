/// @file
/// @brief ExportDialog (ExportDialog.h).

#include "Panels/ExportDialog.h"

#include <QComboBox>
#include <QDesktopServices>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QProgressBar>
#include <QPushButton>
#include <QStringList>
#include <QUrl>
#include <QVBoxLayout>

namespace Meow2::Editor
{
using namespace Qt::StringLiterals;

ExportDialog::ExportDialog(EditorCommandRegistry& commands, QWidget* parent)
    : QDialog(parent)
    , m_commands(commands)
    , m_name(new QLineEdit(this)) // Qt parent–child ownership throughout
    , m_folder(new QLineEdit(this))
    , m_browse(new QPushButton(u"Browse…"_s, this))
    , m_compression(new QComboBox(this))
    , m_note(new QLabel(this))
    , m_progress(new QProgressBar(this))
    , m_status(new QLabel(this))
    , m_open(new QPushButton(u"Open folder"_s, this))
    , m_cancel(new QPushButton(u"Cancel"_s, this))
    , m_export(new QPushButton(u"Export"_s, this))
{
    setObjectName(u"ExportDialog"_s);
    setWindowTitle(u"Export game"_s);
    m_name->setObjectName(u"name"_s);
    m_folder->setObjectName(u"folder"_s);
    m_browse->setObjectName(u"browse"_s);
    m_compression->setObjectName(u"compression"_s);
    m_note->setObjectName(u"note"_s);
    m_progress->setObjectName(u"progress"_s);
    m_status->setObjectName(u"status"_s);
    m_open->setObjectName(u"open"_s);
    m_cancel->setObjectName(u"cancel"_s);
    m_export->setObjectName(u"export"_s);
    m_name->setToolTip(u"The game's executable and window title."_s);
    m_folder->setToolTip(u"The folder that becomes the game. An earlier export there is replaced, keeping its "
                         u"settings and logs."_s);
    m_folder->setMinimumWidth(360);
    m_compression->addItem(u"Fast"_s, 3);
    m_compression->addItem(u"Small"_s, 19);
    m_compression->addItem(u"Smallest (slow)"_s, 22);
    m_compression->setCurrentIndex(1);
    for (QLabel* label : {m_note, m_status})
    {
        label->setWordWrap(true);
        label->setTextFormat(Qt::PlainText); // paths and compiler errors: `<` is just a character
        label->setTextInteractionFlags(Qt::TextSelectableByMouse);
    }

    auto* layout = new QVBoxLayout(this);
    auto* form = new QFormLayout();
    form->addRow(u"Name"_s, m_name);
    auto* folderRow = new QHBoxLayout();
    folderRow->addWidget(m_folder, 1);
    folderRow->addWidget(m_browse);
    form->addRow(u"Folder"_s, folderRow);
    form->addRow(u"Compression"_s, m_compression);
    layout->addLayout(form);
    layout->addWidget(m_note);
    layout->addWidget(m_progress);
    layout->addWidget(m_status);
    layout->addStretch(1);
    auto* buttons = new QHBoxLayout();
    buttons->addWidget(m_open);
    buttons->addStretch(1);
    buttons->addWidget(m_cancel);
    buttons->addWidget(m_export);
    layout->addLayout(buttons);
    m_export->setDefault(true);
    m_open->setAutoDefault(false);
    m_browse->setAutoDefault(false);

    connect(m_name, &QLineEdit::textEdited, this,
            [this](const QString& name)
            {
                if (!m_folderTyped) // beside the default one, named after the game
                {
                    m_folder->setText(QDir::toNativeSeparators(QDir{QFileInfo{m_defaultFolder}.path()}.filePath(name)));
                }
            });
    connect(m_folder, &QLineEdit::textEdited, this, [this] { m_folderTyped = true; });
    connect(m_browse, &QPushButton::clicked, this,
            [this]
            {
                const QString chosen =
                    QFileDialog::getExistingDirectory(this, u"Export into"_s, QFileInfo{m_folder->text()}.path());
                if (!chosen.isEmpty()) // the game gets a folder of its own in the chosen one
                {
                    m_folder->setText(QDir::toNativeSeparators(QDir{chosen}.filePath(m_name->text())));
                    m_folderTyped = true;
                }
            });
    connect(m_export, &QPushButton::clicked, this, [this] { start(); });
    connect(m_cancel, &QPushButton::clicked, this,
            [this] { [[maybe_unused]] const auto ignored = m_commands.execute(u"project.cancelExport"); });
    connect(m_open, &QPushButton::clicked, this,
            [this]
            {
                const Result<QJsonValue> state = m_commands.execute(u"project.exportState");
                if (state)
                {
                    QDesktopServices::openUrl(QUrl::fromLocalFile(state->toObject().value(u"folder").toString()));
                }
            });
    showRunning(false);
    m_open->hide();
}

void ExportDialog::prepare()
{
    const Result<QJsonValue> answer = m_commands.execute(u"project.exportInfo");
    if (!answer)
    {
        m_status->setText(QString::fromStdString(answer.error().message));
        return;
    }
    const QJsonObject info = answer->toObject();
    const QString folder = info.value(u"folder").toString();
    if (folder != m_defaultFolder) // the first time, or another project
    {
        m_defaultFolder = folder;
        m_folderTyped = false;
        m_name->setText(info.value(u"name").toString());
        m_folder->setText(folder);
    }
    QStringList notes;
    if (const QString warning = info.value(u"warning").toString(); !warning.isEmpty())
    {
        notes.push_back(warning);
    }
    if (info.value(u"unsavedChanges").toBool())
    {
        notes.push_back(u"The open scene has unsaved changes: the game gets the saved files, so save it first."_s);
    }
    m_note->setText(notes.join(u"\n\n"_s));
    m_note->setVisible(!notes.isEmpty());
    m_startFailed = false;
    m_shownState.clear();
    refresh();
}

void ExportDialog::start()
{
    const Result<QJsonValue> started =
        m_commands.execute(u"project.exportTo", {{u"name"_s, m_name->text().trimmed()},
                                                 {u"folder"_s, m_folder->text().trimmed()},
                                                 {u"level"_s, m_compression->currentData().toInt()}});
    m_startFailed = !started;
    m_shownState.clear();
    if (!started)
    {
        m_open->hide();
        m_status->setText(QString::fromStdString(started.error().message));
        return;
    }
    refresh();
}

void ExportDialog::refresh()
{
    const Result<QJsonValue> answer = m_commands.execute(u"project.exportState");
    if (!answer)
    {
        return;
    }
    const QJsonObject state = answer->toObject();
    const QString stage = state.value(u"state").toString();
    const bool running = stage == u"packing" || stage == u"copying";
    if (running)
    {
        m_startFailed = false; // another export is under way (an agent's): show that
        const int files = state.value(u"files").toInt();
        m_progress->setMaximum(stage == u"packing" ? files : 0); // 0 to 0: busy, while files are copied
        m_progress->setValue(state.value(u"filesDone").toInt());
    }
    if (stage == m_shownState || m_startFailed)
    {
        return;
    }
    m_shownState = stage;
    showRunning(running);
    m_open->setVisible(stage == u"finished");
    if (stage == u"packing")
    {
        m_status->setText(u"Packing the project's files…"_s);
    }
    else if (stage == u"copying")
    {
        m_status->setText(u"Copying the player…"_s);
    }
    else if (stage == u"failed")
    {
        m_status->setText(state.value(u"cancelled").toBool() ? u"Cancelled: nothing was written."_s
                                                             : state.value(u"error").toString());
    }
    else if (stage == u"finished")
    {
        m_status->setText(u"Exported to %1 (%2). Zip the folder to give the game to someone."_s.arg(
            state.value(u"folder").toString(), locale().formattedDataSize(state.value(u"bytes").toInteger())));
    }
    else
    {
        m_status->clear();
    }
}

void ExportDialog::showRunning(bool running)
{
    for (QWidget* widget : {static_cast<QWidget*>(m_name), static_cast<QWidget*>(m_folder),
                            static_cast<QWidget*>(m_browse), static_cast<QWidget*>(m_compression)})
    {
        widget->setEnabled(!running);
    }
    m_export->setEnabled(!running);
    m_cancel->setVisible(running);
    m_progress->setVisible(running);
}
} // namespace Meow2::Editor
