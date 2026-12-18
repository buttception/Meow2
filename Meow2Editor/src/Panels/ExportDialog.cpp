/// @file
/// @brief ExportDialog (ExportDialog.h).

#include "Panels/ExportDialog.h"

#include <QCheckBox>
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
    , m_installer(new QCheckBox(u"Also build a Windows installer (.msi)"_s, this))
    , m_version(new QLineEdit(this))
    , m_publisher(new QLineEdit(this))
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
    m_installer->setObjectName(u"installer"_s);
    m_version->setObjectName(u"version"_s);
    m_publisher->setObjectName(u"publisher"_s);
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
    m_version->setToolTip(u"Three numbers, e.g. 1.2.0. Raise it for every release: an installer replaces the game a "
                          u"player has only if that one isn't newer."_s);
    m_publisher->setToolTip(u"Who makes the game, as Windows lists it. Empty: the game's name."_s);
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
    form->addRow(u"Installer"_s, m_installer);
    form->addRow(u"Version"_s, m_version);
    form->addRow(u"Publisher"_s, m_publisher);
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
    connect(m_installer, &QCheckBox::toggled, this, [this] { updateInstallerFields(); });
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
    // From the project every time: an agent may have changed them since.
    m_version->setText(info.value(u"version").toString());
    m_publisher->setText(info.value(u"publisher").toString());
    const QString problem = info.value(u"installerProblem").toString();
    m_canInstall = problem.isEmpty();
    m_installer->setToolTip(m_canInstall ? u"One file that installs the game for the player, with shortcuts and an "
                                           u"uninstaller, beside the game's folder."_s
                                         : problem);
    if (!m_canInstall)
    {
        m_installer->setChecked(false);
    }
    updateInstallerFields();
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
    Result<QJsonValue> started;
    if (m_installer->isChecked())
    {
        started = m_commands.execute(u"project.setGameDetails", {{u"version"_s, m_version->text().trimmed()},
                                                                 {u"publisher"_s, m_publisher->text().trimmed()}});
    }
    if (started)
    {
        started = m_commands.execute(u"project.exportTo", {{u"name"_s, m_name->text().trimmed()},
                                                           {u"folder"_s, m_folder->text().trimmed()},
                                                           {u"level"_s, m_compression->currentData().toInt()},
                                                           {u"installer"_s, m_installer->isChecked()}});
    }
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
    const bool running = stage == u"packing" || stage == u"copying" || stage == u"installer";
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
    else if (stage == u"installer")
    {
        m_status->setText(u"Building the installer…"_s);
    }
    else if (stage == u"failed")
    {
        m_status->setText(state.value(u"cancelled").toBool() ? u"Cancelled: nothing was written."_s
                                                             : state.value(u"error").toString());
    }
    else if (stage == u"finished")
    {
        const QString installer = state.value(u"installer").toString();
        m_status->setText(
            u"Exported to %1 (%2). "_s.arg(state.value(u"folder").toString(),
                                           locale().formattedDataSize(state.value(u"bytes").toInteger())) +
            (installer.isEmpty() ? u"Zip the folder to give the game to someone."_s
                                 : u"The installer is %1 (%2)."_s.arg(
                                       installer, locale().formattedDataSize(QFileInfo{installer}.size()))));
    }
    else
    {
        m_status->clear();
    }
}

void ExportDialog::updateInstallerFields()
{
    m_installer->setEnabled(m_canInstall && !m_running);
    for (QLineEdit* edit : {m_version, m_publisher})
    {
        edit->setEnabled(m_installer->isChecked() && !m_running);
    }
}

void ExportDialog::showRunning(bool running)
{
    m_running = running;
    updateInstallerFields();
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
