/// @file
/// @brief AnimationDock (AnimationDock.h).

#include "Panels/AnimationDock.h"

#include "Editing/SceneEditor.h"
#include "Panels/AnimationTimeline.h"

#include <Meow2/Animation/AnimationSystem.h>
#include <Meow2/Scene/TransformHierarchy.h>

#include <algorithm>
#include <cmath>
#include <QCheckBox>
#include <QComboBox>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSignalBlocker>
#include <QVBoxLayout>
#include <utility>

namespace Meow2::Editor
{
using namespace Qt::StringLiterals;

namespace
{
/// @brief An ID as commands take it.
template <typename Id>
QString idText(Id id)
{
    return QString::fromStdString(id.uuid().toString());
}

/// @brief Events as `animation.setEvents` takes them.
QJsonArray eventsJson(const std::vector<Assets::AnimationEventMark>& events)
{
    QJsonArray list;
    for (const Assets::AnimationEventMark& event : events)
    {
        list.append(
            QJsonObject{{u"time"_s, static_cast<double>(event.time)}, {u"name"_s, QString::fromStdString(event.name)}});
    }
    return list;
}
} // namespace

AnimationDock::AnimationDock(EditorCommandRegistry& commands, SceneEditor& editor, GameWorld& world, Log::Logger& log,
                             QWidget* parent)
    : QDockWidget(u"Animation"_s, parent)
    , m_commands(commands)
    , m_editor(editor)
    , m_world(world)
    , m_log(log)
{
    setObjectName(u"AnimationDock"_s);
    auto* content = new QWidget(this);
    auto* layout = new QVBoxLayout(content);

    m_title = new QLabel(content);
    m_title->setObjectName(u"AnimationTarget"_s);
    m_title->setWordWrap(true);
    layout->addWidget(m_title);

    auto* controls = new QHBoxLayout();
    m_animations = new QComboBox(content);
    m_animations->setObjectName(u"AnimationChoice"_s);
    m_animations->setToolTip(u"The animations of the model."_s);
    controls->addWidget(m_animations, 1);
    m_playButton = new QPushButton(u"Preview"_s, content);
    m_playButton->setObjectName(u"AnimationPlay"_s);
    m_playButton->setToolTip(u"Plays the animation in the scene view. The scene isn't changed."_s);
    controls->addWidget(m_playButton);
    m_stopButton = new QPushButton(u"Stop"_s, content);
    m_stopButton->setObjectName(u"AnimationStop"_s);
    m_stopButton->setToolTip(u"Ends the preview: the model is shown as the scene has it."_s);
    controls->addWidget(m_stopButton);
    m_loop = new QCheckBox(u"Loop"_s, content);
    m_loop->setObjectName(u"AnimationLoop"_s);
    m_loop->setChecked(true);
    controls->addWidget(m_loop);
    m_clock = new QLabel(content);
    m_clock->setObjectName(u"AnimationClock"_s);
    controls->addWidget(m_clock);
    layout->addLayout(controls);

    m_timeline = new AnimationTimeline({.scrub = [this](float time) { scrub(time); },
                                        .add = [this](float time) { addEvent(time); },
                                        .move =
                                            [this](int event, float time)
                                        {
                                            std::vector<Assets::AnimationEventMark> events = m_timeline->events();
                                            Assets::AnimationEventMark& moved =
                                                events.at(static_cast<std::size_t>(event));
                                            moved.time = time;
                                            const Assets::AnimationEventMark chosen = moved;
                                            setEvents(std::move(events), &chosen);
                                        },
                                        .remove =
                                            [this](int event)
                                        {
                                            std::vector<Assets::AnimationEventMark> events = m_timeline->events();
                                            events.erase(events.begin() + event);
                                            setEvents(std::move(events), nullptr);
                                        },
                                        .select =
                                            [this](int)
                                        {
                                            showSelected();
                                        }},
                                       content);
    m_timeline->setObjectName(u"AnimationTimeline"_s);
    m_timeline->setToolTip(u"Drag the ruler to look at a moment. Double-click under it to add an event."_s);
    layout->addWidget(m_timeline);

    auto* eventRow = new QHBoxLayout();
    m_addButton = new QPushButton(u"Add event"_s, content);
    m_addButton->setObjectName(u"AnimationAddEvent"_s);
    m_addButton->setToolTip(u"Adds an event at the playhead: scripts get onAnimationEvent(name) there."_s);
    eventRow->addWidget(m_addButton);
    m_name = new QLineEdit(content);
    m_name->setObjectName(u"AnimationEventName"_s);
    m_name->setPlaceholderText(u"Event name"_s);
    eventRow->addWidget(m_name, 1);
    m_removeButton = new QPushButton(u"Remove"_s, content);
    m_removeButton->setObjectName(u"AnimationRemoveEvent"_s);
    eventRow->addWidget(m_removeButton);
    layout->addLayout(eventRow);
    layout->addStretch(1);
    setWidget(content);

    connect(m_animations, &QComboBox::activated, this,
            [this](int index)
            {
                const Result<Uuid> uuid = Uuid::parse(m_animations->itemData(index).toString().toStdString());
                if (const Result<AssetId> id =
                        uuid ? AssetId::fromUuid(*uuid) : Result<AssetId>{Unexpected<Error>{uuid.error()}})
                {
                    showAnimation(*id);
                }
            });
    connect(m_playButton, &QPushButton::clicked, this, [this] { setPreviewPlaying(!m_playing); });
    connect(m_stopButton, &QPushButton::clicked, this, [this] { stopPreview(); });
    connect(m_addButton, &QPushButton::clicked, this, [this] { addEvent(m_time); });
    connect(m_removeButton, &QPushButton::clicked, this,
            [this]
            {
                if (const int event = m_timeline->selected(); event >= 0)
                {
                    std::vector<Assets::AnimationEventMark> events = m_timeline->events();
                    events.erase(events.begin() + event);
                    setEvents(std::move(events), nullptr);
                }
            });
    connect(m_name, &QLineEdit::editingFinished, this,
            [this]
            {
                const int event = m_timeline->selected();
                const std::string name = m_name->text().trimmed().toStdString();
                if (event < 0 || name.empty() || m_timeline->events()[static_cast<std::size_t>(event)].name == name)
                {
                    showSelected();
                    return;
                }
                std::vector<Assets::AnimationEventMark> events = m_timeline->events();
                Assets::AnimationEventMark& renamed = events[static_cast<std::size_t>(event)];
                renamed.name = name;
                const Assets::AnimationEventMark chosen = renamed;
                setEvents(std::move(events), &chosen);
            });
    refresh(0.0F);
    showSelected();
}

entt::entity AnimationDock::target() const
{
    const std::vector<EntityId> selection = m_editor.selection();
    if (selection.empty())
    {
        return entt::null;
    }
    const Scene::Scene::Registry& registry = m_world.scene().registry();
    entt::entity entity = m_world.scene().find(selection.back()).value_or(entt::entity{entt::null});
    while (entity != entt::null && !registry.all_of<Animation::Animator>(entity))
    {
        const auto* parent = registry.try_get<Scene::Parent>(entity);
        entity = parent != nullptr ? parent->entity : entt::entity{entt::null};
    }
    return entity;
}

void AnimationDock::fillAnimations(entt::entity target)
{
    const Animation::AnimationLibrary& library = m_world.animationLibrary();
    std::shared_ptr<const Animation::Rig> rig = target != entt::null ? m_world.animations().rigOf(target) : nullptr;
    if (rig == m_listed && m_world.revision() == m_listedRevision)
    {
        return;
    }
    m_listed = std::move(rig);
    m_listedRevision = m_world.revision();
    const QSignalBlocker quiet{m_animations};
    m_animations->clear();
    if (m_listed != nullptr)
    {
        for (const auto& [id, name] : m_world.animationNames())
        {
            if (const auto clip = library.clip(id); clip != nullptr && clip->rig == m_listed)
            {
                m_animations->addItem(QString::fromStdString(clip->name.empty() ? name : clip->name), idText(id));
            }
        }
    }
    m_animations->setCurrentIndex(m_animations->findData(idText(m_animation)));
}

void AnimationDock::refresh(float seconds)
{
    if (!isVisible())
    {
        if (m_previewing)
        {
            stopPreview();
        }
        return;
    }
    const bool game = m_world.playing();
    if (game && m_previewing)
    {
        m_previewing = false; // Play ended it already
        m_playing = false;
    }
    const entt::entity entity = target();
    const Scene::Scene::Registry& registry = m_world.scene().registry();
    const EntityId id = entity != entt::null ? registry.get<Scene::IdComponent>(entity).id : EntityId{};
    if (id != m_entity)
    {
        stopPreview();
        m_entity = id;
        m_time = 0.0F;
        m_animation = entity != entt::null ? registry.get<Animation::Animator>(entity).animation : AssetId{};
        m_timeline->select(-1);
    }
    fillAnimations(entity);
    if (game && entity != entt::null)
    {
        const auto& animator = registry.get<Animation::Animator>(entity);
        m_animation = animator.animation.isValid() ? animator.animation : m_animation;
        m_time = animator.animation.isValid() ? animator.time : 0.0F;
        m_animations->setCurrentIndex(m_animations->findData(idText(m_animation)));
    }
    else if (entity != entt::null && m_animations->currentIndex() < 0 && m_animations->count() > 0)
    {
        // An Animator that plays a blend, or nothing: the model's first.
        m_animations->setCurrentIndex(0);
        const Result<Uuid> uuid = Uuid::parse(m_animations->itemData(0).toString().toStdString());
        m_animation = AssetId::fromUuid(*uuid).value_or(AssetId{});
        m_time = 0.0F;
    }

    const auto clip = m_world.animationLibrary().clip(m_animation);
    const float length = entity != entt::null && clip != nullptr ? clip->duration : 0.0F;
    if (m_playing)
    {
        m_time += seconds;
        if (m_time >= length)
        {
            m_playing = m_loop->isChecked() && length > 0.0F;
            m_time = m_playing ? std::fmod(m_time, length) : length;
        }
        showPreview();
    }
    m_timeline->setAnimation(length, length > 0.0F ? m_world.assets().animationEvents(m_animation)
                                                   : std::vector<Assets::AnimationEventMark>{});
    m_timeline->setTime(m_time);
    m_timeline->setEditable(!game);

    QString title = u"Select an entity with an Animator (the root of an animated model)."_s;
    if (entity != entt::null)
    {
        title = QString::fromStdString(registry.get<Scene::NameComponent>(entity).name);
        title += game ? u" (playing)"_s : m_previewing ? u" (preview)"_s : QString{};
        title += m_animations->count() == 0 ? u": its model has no animations"_s : QString{};
    }
    if (m_title->text() != title)
    {
        m_title->setText(title);
    }
    const bool usable = length > 0.0F && !game;
    m_animations->setEnabled(m_animations->count() > 0 && !game);
    m_playButton->setEnabled(usable);
    m_playButton->setText(m_playing ? u"Pause"_s : u"Preview"_s);
    m_stopButton->setEnabled(m_previewing);
    m_addButton->setEnabled(usable);
    m_name->setEnabled(usable && m_timeline->selected() >= 0);
    m_removeButton->setEnabled(m_name->isEnabled());
    const QString clock =
        u"%1 / %2 s"_s.arg(static_cast<double>(m_time), 0, 'f', 2).arg(static_cast<double>(length), 0, 'f', 2);
    if (m_clock->text() != clock)
    {
        m_clock->setText(clock);
    }
}

void AnimationDock::showAnimation(AssetId animation)
{
    m_animation = animation;
    m_time = 0.0F;
    m_timeline->select(-1);
    m_animations->setCurrentIndex(m_animations->findData(idText(animation)));
    if (m_previewing)
    {
        showPreview();
    }
}

void AnimationDock::scrub(float time)
{
    m_playing = false;
    m_time = time;
    m_previewing = true;
    showPreview();
}

void AnimationDock::setPreviewPlaying(bool play)
{
    m_playing = play;
    if (play)
    {
        const auto clip = m_world.animationLibrary().clip(m_animation);
        if (clip != nullptr && m_time >= clip->duration)
        {
            m_time = 0.0F; // at the end: from the start again
        }
        m_previewing = true;
        showPreview();
    }
}

void AnimationDock::stopPreview()
{
    m_playing = false;
    if (std::exchange(m_previewing, false))
    {
        run(u"animation.stopPreview"_s, {});
    }
}

void AnimationDock::showPreview()
{
    if (!m_previewing || !run(u"animation.preview"_s, {{u"entity"_s, idText(m_entity)},
                                                       {u"animation"_s, idText(m_animation)},
                                                       {u"time"_s, static_cast<double>(m_time)}}))
    {
        stopPreview();
    }
}

void AnimationDock::addEvent(float time)
{
    std::vector<Assets::AnimationEventMark> events = m_timeline->events();
    const Assets::AnimationEventMark added{.time = time, .name = "event"};
    events.push_back(added);
    setEvents(std::move(events), &added);
    m_name->setEnabled(true);
    m_name->setFocus();
    m_name->selectAll();
}

void AnimationDock::setEvents(std::vector<Assets::AnimationEventMark> events, const Assets::AnimationEventMark* select)
{
    if (!run(u"animation.setEvents"_s, {{u"animation"_s, idText(m_animation)}, {u"events"_s, eventsJson(events)}}))
    {
        return;
    }
    const auto clip = m_world.animationLibrary().clip(m_animation);
    events = m_world.assets().animationEvents(m_animation); // sorted, as saved
    const auto found = select != nullptr ? std::ranges::find(events, *select) : events.end();
    const int chosen = found != events.end() ? static_cast<int>(found - events.begin()) : -1;
    m_timeline->select(-1);
    m_timeline->setAnimation(clip != nullptr ? clip->duration : 0.0F, std::move(events));
    m_timeline->select(chosen);
}

void AnimationDock::showSelected()
{
    const int event = m_timeline->selected();
    const bool any = event >= 0;
    const QSignalBlocker quiet{m_name};
    m_name->setText(any ? QString::fromStdString(m_timeline->events()[static_cast<std::size_t>(event)].name)
                        : QString{});
    m_name->setEnabled(any);
    m_removeButton->setEnabled(any);
}

bool AnimationDock::run(const QString& name, const QJsonObject& parameters)
{
    const Result<QJsonValue> ran = m_commands.execute(name, parameters);
    if (!ran)
    {
        MEOW2_LOG_WARN(m_log, "{}: {}", name.toStdString(), ran.error());
    }
    return ran.has_value();
}
} // namespace Meow2::Editor
