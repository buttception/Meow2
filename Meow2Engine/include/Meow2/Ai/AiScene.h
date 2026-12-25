/// @file
/// @brief AiScene: runs the behaviour trees of a scene's entities while the game plays.
/// @see docs/wiki/BehaviorTrees.md

#pragma once

#include <Meow2/Ai/BehaviorRunner.h>
#include <Meow2/Ai/BehaviorTree.h>
#include <Meow2/Core/Id/Uuid.h>
#include <Meow2/Core/Result.h>
#include <Meow2/Scene/Scene.h>

#include <cstddef>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace Meow2::Log
{
class Logger;
} // namespace Meow2::Log

namespace Meow2::Ai
{
/// @brief Calls a function of an entity's scripts: what it returned, nothing when no script has it, or an error the
///        callee has already reported (Scripting::ScriptScene::callFunction()).
using CallEntityFunction = std::function<Result<std::optional<Value>>(entt::entity entity, std::string_view function,
                                                                      std::span<const Value> arguments, float seconds)>;

/// @brief What an AiScene works on. Plain data; everything must outlive it.
struct AiSceneDeps
{
    Scene::Scene& scene;                        ///< The entities, with their BehaviorTreeComponents.
    Log::Logger& log;                           ///< Receives what couldn't be loaded or run.
    LoadTree treeOf;                            ///< Reads a tree asset (each time: reloadChanged() compares).
    std::function<std::string(AssetId)> pathOf; ///< A tree's path, for messages.
    CallEntityFunction call;                    ///< Runs actions and conditions.
};

/// @brief The behaviour trees of a scene, one BehaviorRunner per entity with a BehaviorTreeComponent.
///
/// - **Actions** call the function they name on the entity's scripts every fixed step: `patrol(dt, arguments)`. It
///   answers `"running"`, `"success"` or `"failure"`, or true (success) or false (failure); nothing means success.
///   If the script has them, `patrolStart(arguments)` is called before the first step and `patrolStop(result)` when
///   it ended, with `"success"`, `"failure"` or `"interrupted"`.
/// - **Conditions** with a function call `canSee(arguments)`, which answers true or false.
/// - **Entities** are picked up and dropped as they come and go, also while playing, and step in EntityId order.
///   When the root is done, the tree starts again the next step.
/// - **Problems** (a tree that can't run, a function no script has, an odd answer) are logged once each and listed by
///   errors(); a node that can't do its work fails.
/// @par Thread safety
/// Not thread-safe: the scene's owner thread (the main thread).
class AiScene
{
public:
    /// @brief A scene without characters yet.
    /// @param deps What it works on.
    explicit AiScene(AiSceneDeps deps);

    ~AiScene();

    AiScene(const AiScene&) = delete;            ///< Not copyable: owns the runners.
    AiScene& operator=(const AiScene&) = delete; ///< Not copyable.

    /// @brief Makes the characters of the scene as it is, so scripts can use their blackboards from `onStart`;
    ///        nothing runs yet.
    /// @return What went wrong, one line each (also logged).
    std::vector<std::string> build();

    /// @brief One step of every enabled tree.
    /// @param seconds The step, > 0.
    void fixedUpdate(float seconds);

    /// @brief Reads every tree in use again; characters whose tree (or a sub-tree) changed start the new one, with
    ///        the blackboard values it still has. A tree that can't run is reported, and the old one runs on.
    void reloadChanged();

    /// @brief An entity's blackboard value, for scripts. An entity that's gone reads as none.
    /// @param entity The entity.
    /// @param key    The key.
    /// @return The value; ErrorCode::NotFound when the entity runs no tree or its tree has no such key.
    [[nodiscard]] Result<Value> blackboardValue(entt::entity entity, std::string_view key) const;

    /// @brief Writes an entity's blackboard value, for scripts.
    /// @param entity The entity.
    /// @param key    The key.
    /// @param value  The value (Blackboard::set()).
    /// @return Nothing; ErrorCode::NotFound as blackboardValue(); ErrorCode::InvalidArgument for another type.
    Result<void> setBlackboardValue(entt::entity entity, std::string_view key, const Value& value);

    /// @brief Makes an entity's tree start again at its next step, interrupting what runs.
    /// @param entity The entity.
    /// @return Nothing; ErrorCode::NotFound when it runs no tree.
    Result<void> restart(entt::entity entity);

    /// @brief An entity's runner: its tree, blackboard and what it did, for the editor.
    /// @param entity The entity.
    /// @return The runner until the next change, or null when it runs no tree.
    [[nodiscard]] const BehaviorRunner* runnerOf(entt::entity entity) const;

    /// @brief How many entities run a tree.
    /// @return The count.
    [[nodiscard]] std::size_t characterCount() const;

    /// @brief The latest problems (at most 100), oldest first, each once.
    /// @return The messages; valid until the next call that changes them.
    [[nodiscard]] std::span<const std::string> errors() const;

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};
} // namespace Meow2::Ai
