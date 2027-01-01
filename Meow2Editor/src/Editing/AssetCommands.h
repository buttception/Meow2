#pragma once

/// @file
/// @brief AssetCommands: the commands behind the material editor and texture viewer (`material.*`, `texture.*`,
///        `mesh.slots`), so the windows and MCP agents make and edit materials and textures the same way.

#include "Commands/EditorCommandRegistry.h"
#include "Viewports/GameTypes.h"

#include <Meow2/Assets/Material/MaterialFile.h>
#include <Meow2/Assets/Texture/CookedTexture.h>
#include <Meow2/Assets/Texture/TextureSettings.h>
#include <Meow2/Audio/AudioTypes.h>
#include <Meow2/Core/Log/Logger.h>
#include <Meow2/Math/Random.h>

#include <cstdint>
#include <functional>
#include <QImage>
#include <QString>
#include <unordered_map>
#include <vector>

namespace Meow2::Ai
{
struct BehaviorTree;
} // namespace Meow2::Ai

namespace Meow2::Assets
{
class AssetManager;
} // namespace Meow2::Assets

namespace Meow2::Audio
{
class AudioSystem;
class SoundBank;
} // namespace Meow2::Audio

namespace Meow2::Jobs
{
class JobSystem;
} // namespace Meow2::Jobs

namespace Meow2::Scripting
{
class DotNetLibrary;
} // namespace Meow2::Scripting

namespace Meow2::Editor
{
class ProjectShaders;
class SceneDocument;
struct BehaviorTreeFile;

/// @brief What AssetCommands works with. Plain data; everything must outlive it.
struct AssetCommandsDeps
{
    EditorCommandRegistry& commands; ///< Where its commands are registered.
    SceneDocument& document;         ///< The project folder: paths are checked against it.
    Assets::AssetManager& assets;    ///< The project's `.meta` records: asset IDs.
    GameWorld& world;                ///< Its MaterialLibrary hears about edits, so the viewports show them at once.
    Jobs::JobSystem& jobs;           ///< Cooks textures for texture.image.
    Log::Logger& log;                ///< What happened.
    Scripting::DotNetLibrary* dotnet =
        nullptr;                         ///< Compiles C# scripts for script.describe; null: they report an error.
    Audio::AudioSystem* audio = nullptr; ///< Plays sound.preview; null: the sound commands that play refuse.
    Audio::SoundBank* sounds = nullptr;  ///< The sound assets, loaded once (shared with Play); null as with audio.
    ProjectShaders* shaders = nullptr;   ///< Compiles compute shaders; null: the compute commands say there's none.
};

/// @brief Material, texture and sound commands (owner request 2026-11-28: Unreal-style materials and a texture
///        viewer; sounds with M11).
///
/// Materials and textures are referred to by their asset ID or their path in the project (`Assets/Bricks.m2material`);
/// a path without a `.meta` gets one. Edits are written to disk at once, and every edit can be undone (the undo writes
/// the file back as it was). The scene's MaterialLibrary is told, so the viewports change at once.
///
/// | Command | Kind | What it does |
/// |---|---|---|
/// | `material.create` | action | A new material file with the default values |
/// | `material.createInstance` | action | A new instance of a material |
/// | `material.get` | query | Its parent, its resolved values, which it overrides, its own values |
/// | `material.set` | action | Sets (overrides) one value |
/// | `material.inherit` | action | An instance takes one value from its parent again |
/// | `material.preview` | query | The preview sphere as a PNG |
/// | `material.list` | query | The project's materials and their IDs |
/// | `texture.info` | query | Size, mips, format, memory, import settings |
/// | `texture.setSettings` | action | Changes import settings (kind, compression, mipmaps); the texture is cooked again
/// | | `texture.image` | query | A mip level as a PNG, with chosen channels (the viewer's picture, an agent's look) |
/// | `mesh.slots` | query | A mesh's material slots, for MeshRenderer::materials |
/// | `sound.info` | query | Length, channels, rate, loading setting, whether it streams |
/// | `sound.setSettings` | action | Changes how it loads (auto, decode, stream); undoable |
/// | `sound.preview`, `sound.stopPreview` | query | Plays it once on the UI bus to listen to, or stops that |
/// | `behaviorTree.create`, `behaviorTree.set` | action | Creates or changes a behaviour tree |
/// | `behaviorTree.addNode`, `.setNode`, `.removeNodes`, `.connect`, `.disconnect`, `.moveNodes`, `.arrange`,
/// `.setRoot`, `.setKey`, `.removeKey` | action | One small change to a behaviour tree | | `behaviorTree.info` | query
/// | A behaviour tree's keys, nodes and problems | | `audio.state` | query | The sound system: library, output, voices,
/// bus volumes |
/// @par Thread safety
/// Not thread-safe; the GUI thread, like every command.
class AssetCommands
{
public:
    /// @brief Registers the commands.
    /// @param deps What it works with.
    explicit AssetCommands(const AssetCommandsDeps& deps);

    /// @brief Removes the commands.
    ~AssetCommands();

    AssetCommands(const AssetCommands&) = delete;            ///< Registers commands.
    AssetCommands& operator=(const AssetCommands&) = delete; ///< Registers commands.

    /// @brief Counts changes to material and texture files made through these commands (edits, undo, redo), so the
    ///        windows know when to show them again.
    /// @return The count.
    [[nodiscard]] std::uint64_t revision() const
    {
        return m_revision;
    }

    /// @brief One mip level of a texture's preview cook as a picture, every channel as stored: what the texture
    ///        viewer shows, without `texture.image`'s PNG round trip (seconds for a 2048² texture in Debug).
    /// @param texture The texture: its asset ID or project path.
    /// @param mip     The level; clamped to the texture's levels.
    /// @return The picture (`QImage::Format_RGBA8888`, its own copy), or why the texture can't be read.
    [[nodiscard]] Result<QImage> textureMip(const QString& texture, int mip);

private:
    /// @brief An asset named by its ID or its project path (with one of `extensions`), registered if it has no `.meta`.
    [[nodiscard]] Result<AssetId> assetOf(const QString& reference, std::initializer_list<const char*> extensions);
    /// @brief Writes a material file and tells the library; the revision moves on.
    void writeMaterialFile(AssetId material, const std::string& text);
    /// @brief A texture cooked without compression for looking at (cached until its settings change).
    [[nodiscard]] Result<const Assets::CookedTexture*> previewTexture(AssetId texture);
    /// @brief The project-relative path of an asset's source file.
    [[nodiscard]] QString projectPathOf(AssetId asset) const;
    void registerCommands();
    /// @brief Registers `sound.*`, `soundGroup.*` and `audio.state` (SoundCommands.cpp).
    void registerSoundCommands();
    /// @brief Registers `animation.*` but `animation.list` (AnimationCommands.cpp).
    void registerAnimationCommands();
    /// @brief Registers `behaviorTree.create`, `.info` and `.set` (BehaviorCommands.cpp).
    void registerBehaviorCommands();
    /// @brief Registers the commands that change one thing in a tree (BehaviorEditCommands.cpp).
    void registerBehaviorEditCommands();
    /// @brief The tree `parameters.behaviorTree` names (by ID or path), as its file is now.
    [[nodiscard]] Result<BehaviorTreeFile> behaviorTreeOf(const QJsonObject& parameters);
    /// @brief Reads the `root`, `keys` and `nodes` given into a tree, checked by the file's parser.
    [[nodiscard]] Result<void> readBehaviorTree(const QJsonObject& parameters, Ai::BehaviorTree& tree);
    /// @brief Changes the tree `parameters.behaviorTree` names and writes its file: one undo step, or none when
    ///        nothing changed. The outcome is what `change` returns and `problems`. When it fails nothing is written.
    [[nodiscard]] Result<CommandOutcome>
    changeBehaviorTree(const QJsonObject& parameters, const QString& label,
                       const std::function<Result<QJsonObject>(Ai::BehaviorTree&)>& change);
    /// @brief Registers `compute.create`, `.info` and `.compile` (ComputeCommands.cpp).
    void registerComputeCommands();
    /// @brief The compute shader `parameters.program` names (by ID or path).
    [[nodiscard]] Result<AssetId> computeProgramOf(const QJsonObject& parameters);
    /// @brief `compiled` and, when it isn't, `error`, for the results of the compute commands.
    [[nodiscard]] QJsonObject computeStateJson(AssetId program) const;
    /// @brief Registers `font.info` (FontCommands.cpp).
    void registerFontCommands();

    AssetCommandsDeps m_deps;
    std::vector<QString> m_names;                                  ///< The commands it registered.
    std::unordered_map<AssetId, Assets::CookedTexture> m_previews; ///< previewTexture().
    std::uint64_t m_revision = 0;                                  ///< revision().
    Audio::VoiceId m_preview{};                                    ///< What sound.preview plays.
    Math::Random m_soundRandom = Math::Random::fromEntropy();      ///< sound.preview's picks from sound groups.
};
} // namespace Meow2::Editor
