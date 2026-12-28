#pragma once

/// @file
/// @brief Test fixture with everything the editor's commands and windows need: a settings file in a fresh folder,
///        the settings, the history, the registry with the built-in commands, a console buffer, an input system and a
///        world without a GPU.

#include "Commands/EditorCommandRegistry.h"
#include "Commands/EditorCommands.h"
#include "Commands/EditorSettings.h"
#include "Commands/UndoStack.h"
#include "Editing/NavigationCommands.h"
#include "Editing/PrefabCommands.h"
#include "Editing/SceneEditor.h"
#include "Editing/TilemapCommands.h"
#include "Editing/TilePainter.h"
#include "EditorMainWindow.h"
#include "Project/SceneDocument.h"
#include "QtTestApplication.h"
#include "Viewports/GameTypes.h"

#include <Meow2/Ai/AiComponents.h>
#include <Meow2/Animation/AnimationComponents.h>
#include <Meow2/Audio/AudioComponents.h>
#include <Meow2/Audio/AudioSystem.h>
#include <Meow2/Audio/SoundBank.h>
#include <Meow2/Core/Config/Config.h>
#include <Meow2/Core/Events/EventBus.h>
#include <Meow2/Core/Id/UuidGenerator.h>
#include <Meow2/Core/Jobs/JobSystem.h>
#include <Meow2/Core/Log/ConsoleBuffer.h>
#include <Meow2/Core/Memory/GlobalTracking.h>
#include <Meow2/Core/Platform.h>
#include <Meow2/Effects/EffectComponents.h>
#include <Meow2/GameUi/UiComponents.h>
#include <Meow2/Graphics/Renderer/SceneModel.h>
#include <Meow2/Navigation/NavigationComponents.h>
#include <Meow2/Physics/PhysicsComponents.h>
#include <Meow2/Physics2D/PhysicsComponents2D.h>
#include <Meow2/Platform/FileSystem/FileSystem.h>
#include <Meow2/Platform/Input/InputSystem.h>
#include <Meow2/Scene/ComponentRegistry.h>
#include <Meow2/Scripting/ScriptComponents.h>

#include <gtest/gtest.h>

#include <cstdint>
#include <filesystem>
#include <format>
#include <fstream>
#include <memory>
#include <system_error>

namespace Meow2::Tests
{
/// @brief Writes a mono 16-bit 48 kHz WAV file of `frames` samples at a constant level (0..1), for the sound tests.
inline void writeTestWav(const std::filesystem::path& path, std::uint32_t frames, float level = 0.25F)
{
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    const auto put = [&out](std::uint32_t number, int size)
    {
        for (int i = 0; i < size; ++i)
        {
            out.put(static_cast<char>((number >> (8 * i)) & 0xFFU));
        }
    };
    constexpr std::uint32_t c_rate = 48000;
    const std::uint32_t dataBytes = frames * 2;
    out << "RIFF";
    put(36 + dataBytes, 4);
    out << "WAVEfmt ";
    put(16, 4);
    put(1, 2); // PCM
    put(1, 2); // mono
    put(c_rate, 4);
    put(c_rate * 2, 4);
    put(2, 2);
    put(16, 2);
    out << "data";
    put(dataBytes, 4);
    const auto sample = static_cast<std::uint32_t>(static_cast<std::int16_t>(level * 32767.0F)) & 0xFFFFU;
    for (std::uint32_t i = 0; i < frames; ++i)
    {
        put(sample, 2);
    }
}

/// @brief The editor's composition root in miniature, for tests (QApplication on the offscreen platform included).
class EditorTest : public QtTest
{
protected:
    EditorTest()
        : m_config(Config::Config::empty(configPath(), m_log))
        , m_settings(m_config)
        , m_commands(m_history, m_log)
    {
        const Result<void> registered = Editor::registerEditorCommands(
            {.commands = m_commands, .history = m_history, .settings = m_settings, .console = m_console});
        EXPECT_TRUE(registered) << registered.error().message;
        // A project folder of its own, next to the test's settings file, before the document opens it.
        m_project = m_config.path().parent_path() / "project";
        m_config.setString(Editor::c_projectKey, m_project.string());
        m_document = std::make_unique<Editor::SceneDocument>(Editor::SceneDocumentDeps{.commands = m_commands,
                                                                                       .history = m_history,
                                                                                       .config = m_config,
                                                                                       .world = m_world,
                                                                                       .renderer = nullptr,
                                                                                       .files = m_files,
                                                                                       .assets = m_assets,
                                                                                       .log = m_log});
        m_prefabs = std::make_unique<Editor::PrefabCommands>(Editor::PrefabCommandsDeps{.commands = m_commands,
                                                                                        .document = *m_document,
                                                                                        .world = m_world,
                                                                                        .components = m_components,
                                                                                        .log = m_log});
        m_navigation =
            std::make_unique<Editor::NavigationCommands>(Editor::NavigationCommandsDeps{.commands = m_commands,
                                                                                        .settings = m_settings,
                                                                                        .document = *m_document,
                                                                                        .assets = m_assets,
                                                                                        .world = m_world,
                                                                                        .log = m_log});
    }

    /// @brief What the main window needs, made from the members.
    Editor::EditorMainWindowDeps windowDeps()
    {
        return {.commands = m_commands,
                .settings = m_settings,
                .console = m_console,
                .log = m_log,
                .world = m_world,
                .input = m_input,
                .document = *m_document,
                .editor = m_sceneEditor,
                .renderer = nullptr,
                .audio = m_audio.get(),
                .sounds = m_sounds.get(),
                .tilePainter = &m_tilePainter,
                .navigation = m_navigation.get()};
    }

    /// @brief Records a step that sets `m_value` from `from` to `to`, as a command would.
    void pushValueStep(int from, int to)
    {
        m_value = to;
        m_history.push({.label = std::format("Set value to {}", to).c_str(),
                        .undo = [this, from] { m_value = from; },
                        .redo =
                            [this, to]
                        {
                            m_value = to;
                        }});
    }

    Log::ConsoleBuffer m_console{100};
    Config::Config m_config;
    Editor::EditorSettings m_settings;
    Editor::UndoStack m_history;
    Editor::EditorCommandRegistry m_commands;
    int m_value = 0; ///< What pushValueStep() changes.
    Events::EventBus m_events{Memory::globalTracker()};
    Input::InputSystem m_input{m_events};
    Jobs::JobSystem m_jobs{{.threadCount = 2}, m_log};
    UuidGenerator m_ids;
    FileSystem::FileSystem m_files{m_log};
    Assets::AssetManager m_assets{m_files, m_ids, m_log};
    /// @brief Sound with Manual output (nothing reaches a device; mixed only when a test asks); null in a build without
    ///        sound (MEOW2_AUDIO_BACKEND=None).
    std::unique_ptr<Audio::AudioSystem> m_audio = [this]() -> std::unique_ptr<Audio::AudioSystem>
    {
        if (!Audio::audioAvailable())
        {
            return nullptr;
        }
        Result<std::unique_ptr<Audio::AudioSystem>> made =
            Audio::AudioSystem::create(m_log, {.output = Audio::AudioOutput::Manual});
        EXPECT_TRUE(made) << made.error().message;
        return made ? std::move(*made) : nullptr;
    }();
    /// @brief The sound assets, as the editor shares them between the sound commands and Play; null without sound.
    std::unique_ptr<Audio::SoundBank> m_sounds =
        m_audio ? std::make_unique<Audio::SoundBank>(*m_audio, m_assets, m_log) : nullptr;
    /// @brief The engine's, the renderer's, the physics and the script components, as the editor registers them.
    Scene::ComponentRegistry m_components = []
    {
        Scene::ComponentRegistry registry;
        Scene::registerSceneComponents(registry);
        Renderer::registerRenderComponents(registry);
        Physics::registerPhysicsComponents(registry);
        Physics2D::registerPhysics2DComponents(registry);
        Scripting::registerScriptComponents(registry);
        Audio::registerAudioComponents(registry);
        Ai::registerAiComponents(registry);
        Navigation::registerNavigationComponents(registry);
        Animation::registerAnimationComponents(registry);
        Effects::registerEffectComponents(registry);
        GameUi::registerUiComponents(registry);
        return registry;
    }();
    /// @brief Without a GPU: entities and cameras only.
    Editor::GameWorld m_world{
        {.ids = m_ids, .jobs = m_jobs, .components = m_components, .assets = m_assets, .log = m_log}};
    /// @brief The edit commands, as the editor makes them.
    Editor::SceneEditor m_sceneEditor{
        {.commands = m_commands, .world = m_world, .components = m_components, .log = m_log}};
    Editor::TilemapCommands m_tilemapCommands{m_commands, m_world};               ///< The tilemap commands.
    Editor::TilePainter m_tilePainter{m_commands, m_sceneEditor, m_world, m_log}; ///< The Tile palette.
    std::filesystem::path m_project;                          ///< The project folder (temporary, per test).
    std::unique_ptr<Editor::SceneDocument> m_document;        ///< Made in the constructor, after the project is set.
    std::unique_ptr<Editor::PrefabCommands> m_prefabs;        ///< The prefab commands, over the document.
    std::unique_ptr<Editor::NavigationCommands> m_navigation; ///< The navigation commands, over the document.

private:
    /// @brief A settings file in a fresh folder per test.
    static std::filesystem::path configPath()
    {
        const auto* info = ::testing::UnitTest::GetInstance()->current_test_info();
        const std::filesystem::path directory =
            std::filesystem::temp_directory_path() /
            std::format("meow2-editor-config-{}-{}-{}", c_configName, info->test_suite_name(), info->name());
        std::error_code ignored;
        std::filesystem::remove_all(directory, ignored);
        std::filesystem::create_directories(directory, ignored);
        return directory / "Meow2Editor.toml";
    }
};
} // namespace Meow2::Tests
