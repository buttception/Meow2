/// @file
/// @brief SceneSettingsDock (SceneSettingsDock.h).

#include "Panels/SceneSettingsDock.h"

#include "Panels/FieldWidgets.h"
#include "Panels/FittingScrollArea.h"
#include "Panels/NumberScrub.h"

#include <Meow2/Math/Color.h>
#include <Meow2/Scene/Environment.h>

#include <algorithm>
#include <limits>
#include <memory>
#include <QApplication>
#include <QCheckBox>
#include <QColorDialog>
#include <QComboBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QLabel>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QSpinBox>
#include <QVBoxLayout>
#include <string_view>
#include <vector>

namespace Meow2::Editor
{
using namespace Qt::StringLiterals;

namespace
{
/// @brief A field name for people: "sunElevation" → "Sun elevation".
QString labelFor(const QString& name)
{
    QString out;
    for (const QChar c : name)
    {
        if (c.isUpper() && !out.isEmpty())
        {
            out += u' ';
            out += c.toLower();
        }
        else
        {
            out += out.isEmpty() ? c.toUpper() : c;
        }
    }
    return out;
}

/// @brief How many times brighter than a screen's white a linear colour is; 1 if it isn't.
double brightnessOf(const QJsonArray& linear)
{
    return std::max({1.0, linear.at(0).toDouble(), linear.at(1).toDouble(), linear.at(2).toDouble()});
}

/// @brief A linear colour as a screen shows it, without the brightness above white.
QColor shownColor(const QJsonArray& linear)
{
    const double brightness = brightnessOf(linear);
    const auto encoded = [&](qsizetype i)
    {
        const double channel = std::clamp(linear.at(i).toDouble() / brightness, 0.0, 1.0);
        return Math::linearToSrgb(static_cast<float>(channel));
    };
    return QColor::fromRgbF(encoded(0), encoded(1), encoded(2));
}

/// @brief What the picker returned as a linear colour, as bright as before and with the alpha of before.
QJsonArray pickedColor(const QColor& picked, const QJsonArray& before)
{
    const double brightness = brightnessOf(before);
    const auto linear = [&](float channel)
    {
        return static_cast<double>(Math::srgbToLinear(channel)) * brightness;
    };
    return {linear(picked.redF()), linear(picked.greenF()), linear(picked.blueF()), before.at(3).toDouble(1.0)};
}
} // namespace

SceneSettingsDock::SceneSettingsDock(EditorCommandRegistry& commands, const GameWorld& world, Log::Logger& log,
                                     QWidget* parent)
    : QDockWidget(u"Scene settings"_s, parent)
    , m_commands(commands)
    , m_world(world)
    , m_log(log)
{
    setObjectName(u"SceneSettingsDock"_s);      // QMainWindow::saveState() keys docks by object name
    auto* scroll = new FittingScrollArea(this); // never narrower than its fields
    setWidget(scroll);
}

void SceneSettingsDock::run(const QString& command, const QJsonObject& parameters)
{
    m_shownSettings = QJsonValue{QJsonValue::Undefined}; // shown again even if the value ends up the same
    if (const Result<QJsonValue> ran = m_commands.execute(command, parameters); !ran)
    {
        MEOW2_LOG_WARN(m_log, "{}: {}", command.toStdString(), ran.error());
    }
}

void SceneSettingsDock::refresh()
{
    if (m_scrubbing)
    {
        if ((QApplication::mouseButtons() & Qt::LeftButton) != 0)
        {
            return; // a number is being dragged: the fields stay until the release
        }
        m_scrubbing = false; // the button is up: the drag ended, here or elsewhere
    }
    if (m_world.revision() == m_shownRevision)
    {
        return;
    }
    m_shownRevision = m_world.revision();
    // Most edits are to entities: the fields stay unless a setting changed.
    const Result<QJsonValue> settings = m_commands.execute(u"scene.settings");
    if (settings && *settings == m_shownSettings)
    {
        return;
    }
    build();
    m_shownSettings = settings ? *settings : QJsonValue{QJsonValue::Undefined};
}

void SceneSettingsDock::build()
{
    auto* scroll = static_cast<FittingScrollArea*>(widget());
    auto* content = new QWidget();
    auto* layout = new QVBoxLayout(content);
    layout->setContentsMargins(6, 6, 6, 6);
    // On screen only once it's complete: filled there, it showed half laid out for a frame.
    const auto show = [scroll, content]
    {
        const int scrolled = scroll->verticalScrollBar()->value();
        scroll->setWidget(content); // deletes the previous fields
        scroll->contentChanged();   // the dock's minimum width follows the new fields
        scroll->verticalScrollBar()->setValue(scrolled);
    };
    const Result<QJsonValue> list = m_commands.execute(u"component.list");
    const Result<QJsonValue> values = m_commands.execute(u"scene.settings");
    if (!list || !values)
    {
        layout->addWidget(new QLabel(u"The scene's settings can't be read."_s, content));
        show();
        return;
    }
    for (const QJsonValue& entry : list->toObject().value(u"settings").toArray())
    {
        const QJsonObject setting = entry.toObject();
        const QString name = setting.value(u"name").toString();
        const QJsonObject current = values->toObject().value(name).toObject();
        auto* title = new QLabel(name, content);
        title->setStyleSheet(u"font-weight: 600; padding: 2px 0;"_s);
        layout->addWidget(title);
        auto* form = new QFormLayout();
        form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
        if (name == u"Environment"_s)
        {
            auto* row = new QWidget(content);
            auto* rowLayout = new QHBoxLayout(row);
            rowLayout->setContentsMargins(0, 0, 0, 0);
            for (const std::string_view preset : Scene::c_skyPresetNames)
            {
                const QString presetName = QString::fromUtf8(preset.data(), static_cast<qsizetype>(preset.size()));
                auto* button = new QPushButton(labelFor(presetName), row);
                button->setObjectName(u"Sky."_s + presetName);
                button->setToolTip(u"Sets the sun, stars, moon and exposure; fog and the rest stay."_s);
                connect(button, &QPushButton::clicked, this,
                        [this, presetName] { run(u"scene.setSky"_s, {{u"preset"_s, presetName}}); });
                rowLayout->addWidget(button);
            }
            form->addRow(u"Ready-made skies"_s, row);
            auto* random = new QWidget(content);
            auto* randomLayout = new QHBoxLayout(random);
            randomLayout->setContentsMargins(0, 0, 0, 0);
            const auto addRandom = [&](const QString& id, const QString& text, const QString& tip, bool keepColors)
            {
                auto* button = new QPushButton(text, random);
                button->setObjectName(id);
                button->setToolTip(tip);
                connect(button, &QPushButton::clicked, this,
                        [this, keepColors] { run(u"scene.randomizeSky"_s, {{u"keepColors"_s, keepColors}}); });
                randomLayout->addWidget(button);
            };
            addRandom(u"Sky.random"_s, u"Everything"_s, u"New stars and nebulas in new colours that go together."_s,
                      false);
            addRandom(u"Sky.randomPlaces"_s, u"Keep my colours"_s,
                      u"Moves the stars and nebulas; your colours and amounts stay."_s, true);
            form->addRow(u"Randomize stars"_s, random);
        }
        for (const QJsonValue& fieldValue : setting.value(u"fields").toArray())
        {
            const QJsonObject field = fieldValue.toObject();
            const QString fieldName = field.value(u"name").toString();
            const QString type = field.value(u"type").toString();
            const QJsonValue value = current.value(fieldName);
            const QString objectName = name + u'.' + fieldName;
            // Dragging a number: previews without an undo step, then one step back to where the drag began.
            const auto send = [this, name, fieldName](const QJsonValue& now, const QJsonValue& from, bool preview)
            {
                QJsonObject parameters{{u"setting"_s, name}, {u"field"_s, fieldName}, {u"value"_s, now}};
                if (preview)
                {
                    parameters.insert(u"preview", true);
                }
                else
                {
                    parameters.insert(u"from", from);
                }
                run(u"scene.setSetting"_s, parameters);
            };
            if (type == u"float"_s)
            {
                QDoubleSpinBox* box = numberBox(value.toDouble(), content);
                box->setObjectName(objectName);
                auto last = std::make_shared<double>(box->value()); // what was last sent, shared with the drag
                connect(box, &QDoubleSpinBox::editingFinished, this,
                        [this, box, name, fieldName, last]
                        {
                            if (box->value() != *last)
                            {
                                *last = box->value(); // Enter then focus leaving records one step
                                run(u"scene.setSetting"_s,
                                    {{u"setting"_s, name}, {u"field"_s, fieldName}, {u"value"_s, box->value()}});
                            }
                        });
                auto* label = new QLabel(labelFor(fieldName), content);
                scrubBox(*box, c_numberScrubStep,
                         {.value = [box] { return QJsonValue{box->value()}; },
                          .send =
                              [send, box, last](const QJsonValue& now, const QJsonValue& from, bool preview)
                          {
                              *last = preview ? *last : box->value();
                              send(now, from, preview);
                          },
                          .busy = &m_scrubbing})
                    .addHandle(*label);
                form->addRow(label, box);
            }
            else if (type == u"color"_s)
            {
                auto* row = new QWidget(content);
                auto* rowLayout = new QHBoxLayout(row);
                rowLayout->setContentsMargins(0, 0, 0, 0);
                const QJsonArray numbers = value.toArray();
                std::vector<QDoubleSpinBox*> boxes;
                std::vector<QLabel*> axes;
                const QStringList letters{u"R"_s, u"G"_s, u"B"_s, u"A"_s};
                auto* swatch = new QPushButton(row);
                swatch->setObjectName(objectName + u".pick"_s);
                swatch->setFixedWidth(28);
                swatch->setToolTip(u"Pick a colour"_s);
                swatch->setStyleSheet(u"background-color: %1;"_s.arg(shownColor(numbers).name()));
                connect(swatch, &QPushButton::clicked, this,
                        [this, numbers, name, fieldName]
                        {
                            const QColor picked = QColorDialog::getColor(shownColor(numbers), this, u"Colour"_s);
                            if (picked.isValid())
                            {
                                run(u"scene.setSetting"_s, {{u"setting"_s, name},
                                                            {u"field"_s, fieldName},
                                                            {u"value"_s, pickedColor(picked, numbers)}});
                            }
                        });
                rowLayout->addWidget(swatch);
                for (qsizetype i = 0; i < 4; ++i)
                {
                    axes.push_back(axisLabel(letters.at(i), row));
                    rowLayout->addWidget(axes.back());
                    QDoubleSpinBox* box = numberBox(numbers.at(i).toDouble(1.0), row);
                    box->setObjectName(objectName + u'.' + QString::number(i));
                    box->setRange(0.0, 1e6); // linear colour: 0 up, HDR above 1
                    rowLayout->addWidget(box);
                    boxes.push_back(box);
                }
                auto last = std::make_shared<QJsonArray>(numbers);
                const auto rowValue = [boxes]
                {
                    QJsonArray now;
                    for (const QDoubleSpinBox* box : boxes)
                    {
                        now.append(box->value());
                    }
                    return now;
                };
                const auto commit = [this, rowValue, name, fieldName, last]
                {
                    const QJsonArray now = rowValue();
                    if (now != *last)
                    {
                        *last = now;
                        run(u"scene.setSetting"_s, {{u"setting"_s, name}, {u"field"_s, fieldName}, {u"value"_s, now}});
                    }
                };
                const ScrubField dragged{
                    .value = [rowValue] { return QJsonValue{rowValue()}; },
                    .send =
                        [send, rowValue, last](const QJsonValue& now, const QJsonValue& from, bool preview)
                    {
                        *last = preview ? *last : rowValue();
                        send(now, from, preview);
                    },
                    .busy = &m_scrubbing};
                for (std::size_t i = 0; i < boxes.size(); ++i)
                {
                    connect(boxes[i], &QDoubleSpinBox::editingFinished, this, commit);
                    scrubBox(*boxes[i], c_colorScrubStep, dragged).addHandle(*axes[i]);
                }
                auto* label = new QLabel(labelFor(fieldName), content);
                scrubRow(*row, boxes, *label, c_colorScrubStep, dragged);
                form->addRow(label, row);
            }
            else if (type == u"int"_s)
            {
                auto* box = new CompactBox<QSpinBox>(content);
                box->setButtonSymbols(QAbstractSpinBox::NoButtons);
                box->setProperty("compact", true); // see numberBox()
                box->setObjectName(objectName);
                box->setRange(0, std::numeric_limits<int>::max()); // every whole-number setting counts from 0
                box->setKeyboardTracking(false);
                box->setValue(value.toInt());
                auto last = std::make_shared<int>(box->value());
                connect(box, &QSpinBox::editingFinished, this,
                        [this, box, name, fieldName, last]
                        {
                            if (box->value() != *last)
                            {
                                *last = box->value(); // Enter then focus leaving records one step
                                run(u"scene.setSetting"_s,
                                    {{u"setting"_s, name}, {u"field"_s, fieldName}, {u"value"_s, box->value()}});
                            }
                        });
                form->addRow(labelFor(fieldName), box);
            }
            else if (type == u"bool"_s)
            {
                auto* box = new QCheckBox(content);
                box->setObjectName(objectName);
                box->setChecked(value.toBool());
                connect(box, &QCheckBox::toggled, this,
                        [this, name, fieldName](bool checked)
                        {
                            run(u"scene.setSetting"_s,
                                {{u"setting"_s, name}, {u"field"_s, fieldName}, {u"value"_s, checked}});
                        });
                form->addRow(labelFor(fieldName), box);
            }
            else if (type == u"enum"_s)
            {
                auto* combo = new QComboBox(content);
                combo->setObjectName(objectName);
                for (const QJsonValue& option : field.value(u"values").toArray())
                {
                    combo->addItem(option.toString());
                }
                combo->setCurrentText(value.toString());
                connect(combo, &QComboBox::textActivated, this,
                        [this, name, fieldName](const QString& text)
                        {
                            run(u"scene.setSetting"_s,
                                {{u"setting"_s, name}, {u"field"_s, fieldName}, {u"value"_s, text}});
                        });
                form->addRow(labelFor(fieldName), combo);
            }
            else
            {
                form->addRow(labelFor(fieldName), new QLabel(value.toVariant().toString(), content));
            }
        }
        layout->addLayout(form);
    }
    layout->addStretch(1);
    show();
}
} // namespace Meow2::Editor
