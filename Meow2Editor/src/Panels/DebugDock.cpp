/// @file
/// @brief DebugDock (DebugDock.h).

#include "Panels/DebugDock.h"

#include "Panels/FittingScrollArea.h"

#include <algorithm>
#include <optional>
#include <QButtonGroup>
#include <QCheckBox>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QRadioButton>
#include <QToolButton>
#include <QVBoxLayout>
#include <string_view>

namespace Meow2::Editor
{
using namespace Qt::StringLiterals;

namespace
{
/// @brief A string as a QString.
QString toQString(std::string_view text)
{
    return QString::fromUtf8(text.data(), static_cast<qsizetype>(text.size()));
}

/// @brief A grey section heading, as the Renderer's separators.
QLabel* heading(const QString& text, QWidget* parent)
{
    auto* label = new QLabel(text, parent);
    label->setProperty("debugHeading", true);
    return label;
}

constexpr int c_viewColumns = 3; ///< View buttons per row: wide enough for "Geometry normal" at the dock's width.
} // namespace

DebugDock::DebugDock(EditorCommandRegistry& commands, Log::Logger& log, QWidget* parent)
    : QDockWidget(u"Debug"_s, parent)
    , m_commands(commands)
    , m_log(log)
{
    setObjectName(u"DebugDock"_s); // QMainWindow::saveState() keys docks by object name
    // The chosen view in the theme's red; a view made by a debug-only pass has a dashed outline.
    setStyleSheet(u"QToolButton[debugView=\"true\"] { padding: 3px 6px; }"
                  u"QToolButton[debugView=\"true\"]:checked { background: #E01E2D; color: #FFFFFF; }"
                  u"QToolButton[generated=\"true\"] { border-style: dashed; }"
                  u"QLabel[debugHeading=\"true\"] { color: #8A8A90; font-weight: 600; margin-top: 6px; }"_s);
    auto* scroll = new FittingScrollArea(this);
    auto* content = new QWidget();
    auto* layout = new QVBoxLayout(content);
    layout->setContentsMargins(8, 6, 8, 8);

    layout->addWidget(heading(u"VIEW"_s, content));
    QGridLayout* grid = nullptr;
    QLabel* groupLabel = nullptr;
    auto* viewGroup = new QButtonGroup(this); // one checked at a time, and clicking it again keeps it
    std::string_view group;
    for (const Renderer::DebugViewEntry& entry : Renderer::debugViewEntries())
    {
        if (entry.group != group)
        {
            group = entry.group;
            groupLabel = new QLabel(toQString(group), content);
            groupLabel->setStyleSheet(u"color: #8A8A90;"_s);
            layout->addWidget(groupLabel);
            grid = new QGridLayout();
            grid->setSpacing(4);
            layout->addLayout(grid);
        }
        const QString key = toQString(entry.key);
        auto* button = new QToolButton(content);
        button->setObjectName(u"View."_s + key);
        button->setCheckable(true);
        viewGroup->addButton(button);
        button->setProperty("debugView", true);
        button->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        if (entry.generated)
        {
            button->setProperty("generated", true);
            button->setToolTip(u"Shown from a buffer made only for this view (dashed): a debug pass rebuilds it, and "
                               u"nothing in the frame uses it."_s);
        }
        connect(button, &QToolButton::clicked, this, [this, key] { run(u"debug.setView"_s, {{u"view"_s, key}}); });
        m_views.push_back({.entry = &entry, .button = button, .grid = grid, .group = groupLabel});
    }
    m_hint = new QLabel(content);
    m_hint->setObjectName(u"ViewHint"_s);
    m_hint->setWordWrap(true);
    m_hint->setStyleSheet(u"color: #8A8A90;"_s);
    layout->addWidget(m_hint);

    layout->addWidget(heading(u"WIREFRAME"_s, content));
    auto* wireframeRow = new QHBoxLayout();
    auto* wireframeGroup = new QButtonGroup(this); // one checked at a time
    for (const auto& [mode, label] :
         {std::pair{u"off"_s, u"Off"_s}, std::pair{u"overlay"_s, u"Overlay"_s}, std::pair{u"only"_s, u"Only"_s}})
    {
        auto* radio = new QRadioButton(label, content);
        radio->setObjectName(u"Wireframe."_s + mode);
        wireframeGroup->addButton(radio);
        connect(radio, &QRadioButton::clicked, this,
                [this, mode] { run(u"debug.setWireframe"_s, {{u"mode"_s, mode}}); });
        wireframeRow->addWidget(radio);
        m_wireframe.emplace_back(mode, radio);
    }
    wireframeRow->addStretch(1);
    layout->addLayout(wireframeRow);

    layout->addWidget(heading(u"CULLING"_s, content));
    m_freeze = new QCheckBox(u"Freeze"_s, content);
    m_freeze->setObjectName(u"FreezeCulling"_s);
    m_freeze->setToolTip(u"Keep culling with the camera's view of now: fly away and see what was culled."_s);
    connect(m_freeze, &QCheckBox::clicked, this, [this](bool on) { run(u"debug.setCulling"_s, {{u"freeze"_s, on}}); });
    m_showFrustum = new QCheckBox(u"Show frustum"_s, content);
    m_showFrustum->setObjectName(u"ShowFrustum"_s);
    m_showFrustum->setToolTip(u"While frozen, draw the frozen camera's view volume (yellow), through the scene."_s);
    connect(m_showFrustum, &QCheckBox::clicked, this,
            [this](bool on) { run(u"debug.setCulling"_s, {{u"showFrustum"_s, on}}); });
    auto* cullingRow = new QHBoxLayout();
    cullingRow->addWidget(m_freeze);
    cullingRow->addWidget(m_showFrustum);
    m_occlusion = new QCheckBox(u"Occlusion"_s, content);
    m_occlusion->setObjectName(u"OcclusionCulling"_s);
    m_occlusion->setToolTip(u"Skip what's hidden behind other things. The image is the same, only faster; with Freeze, "
                            u"fly behind a wall to see what was skipped."_s);
    connect(m_occlusion, &QCheckBox::clicked, this,
            [this](bool on) { run(u"debug.setCulling"_s, {{u"occlusion"_s, on}}); });
    cullingRow->addWidget(m_occlusion);
    m_levels = new QCheckBox(u"Levels"_s, content);
    m_levels->setObjectName(u"LevelsOfDetail"_s);
    m_levels->setToolTip(u"Levels of detail: draw simpler versions of small meshes, and animate characters less often "
                         u"that are small or out of sight. Wireframe shows it best."_s);
    connect(m_levels, &QCheckBox::clicked, this, [this](bool on) { run(u"debug.setCulling"_s, {{u"levels"_s, on}}); });
    cullingRow->addWidget(m_levels);
    cullingRow->addStretch(1);
    layout->addLayout(cullingRow);

    layout->addWidget(heading(u"PERFORMANCE OVERLAY (F3)"_s, content));
    auto* overlayRow = new QHBoxLayout();
    auto* overlayGroup = new QButtonGroup(this); // one checked at a time
    for (const auto& [mode, label] :
         {std::pair{u"off"_s, u"Off"_s}, std::pair{u"counter"_s, u"Counter"_s}, std::pair{u"full"_s, u"Full"_s}})
    {
        auto* radio = new QRadioButton(label, content);
        radio->setObjectName(u"Overlay."_s + mode);
        overlayGroup->addButton(radio);
        connect(radio, &QRadioButton::clicked, this, [this, mode] { run(u"debug.setOverlay"_s, {{u"mode"_s, mode}}); });
        overlayRow->addWidget(radio);
        m_overlay.emplace_back(mode, radio);
    }
    overlayRow->addStretch(1);
    layout->addLayout(overlayRow);

    layout->addWidget(heading(u"GRID"_s, content));
    m_grid = new QCheckBox(u"Ground grid"_s, content);
    m_grid->setObjectName(u"Grid"_s);
    m_grid->setToolTip(u"An endless grid on the ground (y = 0): the X axis red, the Z axis blue. In a 2D scene, on "
                       u"the XY plane: the X axis red, the Y axis green."_s);
    connect(m_grid, &QCheckBox::clicked, this, [this](bool on) { run(u"debug.setGrid"_s, {{u"on"_s, on}}); });
    layout->addWidget(m_grid);
    offerViews(false); // places the view buttons; needs all of them and the grid's box

    m_failed = new QLabel(u"Debug pipelines failed to build; see the console."_s, content);
    m_failed->setStyleSheet(u"color: #FF5A66;"_s);
    m_failed->setWordWrap(true);
    m_failed->hide();
    layout->addWidget(m_failed);
    layout->addStretch(1);
    scroll->setWidget(content);
    scroll->contentChanged();
    setWidget(scroll);
}

void DebugDock::run(const QString& command, const QJsonObject& parameters)
{
    if (const Result<QJsonValue> ran = m_commands.execute(command, parameters); !ran)
    {
        MEOW2_LOG_WARN(m_log, "{}: {}", command.toStdString(), ran.error());
    }
    // Show the result at once, not at the next tick, even when nothing changed: the click itself moved a button.
    if (const Result<QJsonValue> state = m_commands.execute(u"debug.state"_s, {}))
    {
        show(state->toObject());
    }
}

void DebugDock::refresh()
{
    const Result<QJsonValue> state = m_commands.execute(u"debug.state"_s, {});
    if (!state || state->toObject() == m_shown)
    {
        return;
    }
    show(state->toObject());
}

void DebugDock::offerViews(bool twoD)
{
    const QGridLayout* grid = nullptr;
    int index = 0;
    for (const ViewButton& view : m_views)
    {
        if (view.grid != grid)
        {
            grid = view.grid;
            index = 0;
            view.group->hide(); // until one of its views is offered
        }
        const std::optional<Renderer::DebugViewText> text = Renderer::debugViewText(*view.entry, twoD);
        view.grid->removeWidget(view.button);
        view.button->setVisible(text.has_value());
        if (text)
        {
            view.button->setText(toQString(text->label));
            view.grid->addWidget(view.button, index / c_viewColumns, index % c_viewColumns);
            view.group->show();
            ++index;
        }
    }
    m_grid->setText(twoD ? u"Grid"_s : u"Ground grid"_s);
}

void DebugDock::show(const QJsonObject& state)
{
    const bool twoD = state.value(u"twoD").toBool();
    if (twoD != m_shown.value(u"twoD").toBool())
    {
        offerViews(twoD);
    }
    m_shown = state;
    const QString view = state.value(u"view").toString();
    for (const ViewButton& shown : m_views)
    {
        shown.button->setChecked(toQString(shown.entry->key) ==
                                 view); // setChecked doesn't emit clicked: no command runs from here
    }
    const Renderer::DebugViewEntry* entry = Renderer::findDebugView(std::string_view{view.toStdString()});
    const std::optional<Renderer::DebugViewText> text =
        entry != nullptr ? Renderer::debugViewText(*entry, twoD) : std::nullopt;
    m_hint->setText(text ? toQString(text->hint) : QString{});
    m_hint->setVisible(!m_hint->text().isEmpty());
    const QString wireframe = state.value(u"wireframe").toString();
    for (const auto& [mode, radio] : m_wireframe)
    {
        radio->setChecked(mode == wireframe);
    }
    const QString overlay = state.value(u"overlay").toString();
    for (const auto& [mode, radio] : m_overlay)
    {
        radio->setChecked(mode == overlay);
    }
    m_freeze->setChecked(state.value(u"freezeCulling").toBool());
    m_showFrustum->setChecked(state.value(u"showFrustum").toBool());
    m_occlusion->setChecked(state.value(u"occlusion").toBool());
    m_levels->setChecked(state.value(u"levels").toBool());
    m_grid->setChecked(state.value(u"grid").toBool());
    m_failed->setVisible(state.value(u"failed").toBool());
}
} // namespace Meow2::Editor
