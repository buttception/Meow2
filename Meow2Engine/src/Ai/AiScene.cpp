/// @file
/// @brief AiScene (AiScene.h).

#include <Meow2/Ai/AiComponents.h>
#include <Meow2/Ai/AiScene.h>
#include <Meow2/Core/Log/Logger.h>
#include <Meow2/Scripting/ScriptComponents.h>

#include <algorithm>
#include <array>
#include <format>
#include <map>
#include <set>
#include <tuple>
#include <unordered_map>
#include <utility>
#include <variant>

namespace Meow2::Ai
{
namespace
{
/// @brief How many errors errors() keeps.
constexpr std::size_t c_maxErrors = 100;

/// @brief A tree as last read: ready to run, or why not. Plain data.
struct LoadedTree
{
    std::shared_ptr<const CompiledTree> compiled; ///< What characters run: the last version that could.
    std::string error;                            ///< Why the version last read can't run; "" when it can.
    /// @brief The files it was made of, to see changes; null for one that couldn't be read.
    std::map<AssetId, std::shared_ptr<const BehaviorTree>> files;
};

/// @brief Whether two sets of files have the same contents.
bool sameFiles(const LoadedTree& a, const LoadedTree& b)
{
    return std::ranges::equal(a.files, b.files,
                              [](const auto& x, const auto& y)
                              {
                                  return x.first == y.first && (x.second == nullptr) == (y.second == nullptr) &&
                                         (x.second == nullptr || *x.second == *y.second);
                              });
}

/// @brief One entity's tree at work. Plain data.
struct Character
{
    AssetId tree;                           ///< Which.
    std::unique_ptr<BehaviorRunner> runner; ///< Null: the tree can't run (reported).
    bool enabled = true;                    ///< BehaviorTreeComponent::enabled at the last step.
};
} // namespace

/// @brief The trees and the characters.
struct AiScene::Impl
{
    explicit Impl(AiSceneDeps sceneDeps)
        : deps(std::move(sceneDeps))
    {
    }

    /// @brief Logs a problem and keeps it, once.
    void report(std::string line)
    {
        if (!said.insert(line).second)
        {
            return;
        }
        MEOW2_LOG_ERROR(deps.log, "{}", line);
        if (errors.size() == c_maxErrors)
        {
            errors.erase(errors.begin());
        }
        errors.push_back(std::move(line));
    }

    /// @brief Reads and compiles a tree.
    [[nodiscard]] LoadedTree load(AssetId id) const
    {
        LoadedTree loaded;
        Result<std::shared_ptr<const CompiledTree>> compiled =
            compileBehaviorTree(id,
                                [&](AssetId file) -> Result<std::shared_ptr<const BehaviorTree>>
                                {
                                    Result<std::shared_ptr<const BehaviorTree>> tree = deps.treeOf(file);
                                    loaded.files[file] = tree ? *tree : nullptr;
                                    return tree;
                                });
        if (compiled)
        {
            loaded.compiled = std::move(*compiled);
        }
        else
        {
            const std::string path = deps.pathOf(id);
            const std::string& message = compiled.error().message;
            loaded.error = message.starts_with(path) ? message : std::format("{}: {}", path, message);
        }
        return loaded;
    }

    /// @brief An entity's name for messages.
    [[nodiscard]] std::string nameOf(entt::entity entity) const
    {
        const auto* name =
            deps.scene.contains(entity) ? deps.scene.registry().try_get<Scene::NameComponent>(entity) : nullptr;
        return name != nullptr && !name->name.empty() ? std::format("\"{}\"", name->name)
                                                      : std::format("entity {}", entt::to_integral(entity));
    }

    /// @brief Starts an entity's tree with its own values.
    void start(entt::entity entity, Character& character)
    {
        auto [found, added] = trees.try_emplace(character.tree);
        if (added)
        {
            found->second = load(character.tree);
            if (!found->second.error.empty())
            {
                report(found->second.error);
            }
        }
        if (found->second.compiled == nullptr)
        {
            character.runner.reset();
            return;
        }
        // Seeded by the entity: guards made alike don't wait alike, and a replay waits the same.
        const auto* id = deps.scene.registry().try_get<Scene::IdComponent>(entity);
        const std::uint64_t seed =
            id != nullptr ? id->id.uuid().high() ^ id->id.uuid().low() : std::uint64_t{entt::to_integral(entity)};
        character.runner = std::make_unique<BehaviorRunner>(found->second.compiled, seed);
        applyValues(entity, *character.runner);
    }

    /// @brief Writes BehaviorTreeComponent::values to a new runner's blackboard.
    void applyValues(entt::entity entity, BehaviorRunner& runner)
    {
        const BehaviorTreeComponent& component = deps.scene.registry().get<BehaviorTreeComponent>(entity);
        for (const std::string& entry : component.values)
        {
            const std::optional<Scripting::PropertyOverride> value = Scripting::splitProperty(entry);
            Result<void> written = fail(ErrorCode::InvalidArgument, "it isn't key=value");
            if (value)
            {
                const Result<Value> parsed = parseValue(runner.blackboard(), value->name, value->value);
                written = parsed ? runner.blackboard().set(value->name, *parsed)
                                 : Result<void>{Unexpected<Error>{parsed.error()}};
            }
            if (!written)
            {
                report(
                    std::format("{}: behaviour tree value \"{}\": {}", nameOf(entity), entry, written.error().message));
            }
        }
    }

    /// @brief A value's text as its key's type.
    [[nodiscard]] Result<Value> parseValue(const Blackboard& blackboard, std::string_view key,
                                           const std::string& text) const
    {
        const Result<Value> current = blackboard.get(key);
        if (!current)
        {
            return current;
        }
        if (!std::holds_alternative<Scripting::ScriptEntity>(*current))
        {
            return Scripting::parsePropertyValue(text, Scripting::kindOf(*current));
        }
        if (text.empty())
        {
            return *current;
        }
        const Result<Uuid> uuid = Uuid::parse(text);
        const Result<EntityId> id =
            uuid ? EntityId::fromUuid(*uuid) : Result<EntityId>{Unexpected<Error>{uuid.error()}};
        const std::optional<entt::entity> found = id ? deps.scene.find(*id) : std::nullopt;
        if (!found)
        {
            return fail(ErrorCode::NotFound, "there's no such entity");
        }
        return Value{Scripting::ScriptEntity{*found}};
    }

    /// @brief Matches the characters with the scene's components.
    void sync()
    {
        const Scene::Scene::Registry& registry = deps.scene.registry();
        bool changed = std::erase_if(characters,
                                     [&](auto& entry)
                                     {
                                         const bool exists = deps.scene.contains(entry.first);
                                         if (exists && registry.all_of<BehaviorTreeComponent>(entry.first))
                                         {
                                             return false;
                                         }
                                         if (exists && entry.second.runner != nullptr)
                                         {
                                             // Only the component went: its scripts live on and hear the action ended.
                                             toStop.push_back(std::move(entry.second.runner));
                                             stopFor.push_back(entry.first);
                                         }
                                         return true;
                                     }) != 0;
        for (const auto [entity, component] : registry.view<const BehaviorTreeComponent>().each())
        {
            auto [found, added] = characters.try_emplace(entity);
            changed = changed || added;
            if (added || found->second.tree != component.tree)
            {
                if (found->second.runner != nullptr)
                {
                    toStop.push_back(std::move(found->second.runner));
                    stopFor.push_back(entity);
                }
                found->second.tree = component.tree;
                if (component.tree.isValid())
                {
                    start(entity, found->second);
                }
            }
            found->second.enabled = component.enabled;
        }
        if (changed)
        {
            order.clear();
            for (const auto& [entity, character] : characters)
            {
                order.push_back(entity);
            }
            // By saved ID (entities without one last), so every run steps them in the same order.
            const auto key = [&registry](entt::entity entity)
            {
                const auto* id = registry.try_get<Scene::IdComponent>(entity);
                return std::tuple{id == nullptr, id != nullptr ? id->id.uuid() : Uuid{}, entt::to_integral(entity)};
            };
            std::ranges::sort(order, [&](entt::entity a, entt::entity b) { return key(a) < key(b); });
        }
        // After the loop over the components: a script told that its action was interrupted may add some.
        for (std::size_t i = 0; i < toStop.size(); ++i)
        {
            toStop[i]->stop(callerFor(stopFor[i], *toStop[i], 0.0F));
        }
        toStop.clear();
        stopFor.clear();
    }

    /// @brief What a runner calls for one entity.
    [[nodiscard]] CallBehavior callerFor(entt::entity entity, const BehaviorRunner& runner, float seconds)
    {
        return [this, entity, &runner, seconds](const BehaviorCall& call)
        {
            return callScript(entity, runner, seconds, call);
        };
    }

    /// @brief Calls an entity's script for a node, and reads its answer.
    NodeStatus callScript(entt::entity entity, const BehaviorRunner& runner, float seconds, const BehaviorCall& call)
    {
        using Stage = BehaviorCall::Stage;
        const std::string& name = call.node.function;
        const std::array<Value, 2> stepArguments{Value{static_cast<double>(seconds)}, Value{call.arguments}};
        const Value result{std::string{nodeStatusName(call.result)}};
        Result<std::optional<Value>> answer{std::optional<Value>{}};
        switch (call.stage)
        {
            case Stage::Start:
                static_cast<void>(deps.call(entity, name + "Start", std::span{stepArguments}.last(1), seconds));
                return NodeStatus::Success;
            case Stage::Stop:
                static_cast<void>(deps.call(entity, name + "Stop", std::span{&result, 1}, seconds));
                return NodeStatus::Success;
            case Stage::Test:
                answer = deps.call(entity, name, std::span{stepArguments}.last(1), seconds);
                break;
            case Stage::Step:
                answer = deps.call(entity, name, stepArguments, seconds);
                break;
        }
        if (!answer)
        {
            return NodeStatus::Failure; // the script's error is reported where it was raised
        }
        const auto complain = [&](const std::string& what)
        {
            report(std::format("{}: node {}: {}", deps.pathOf(treeOfNode(runner, call.node)), call.node.id, what));
            return NodeStatus::Failure;
        };
        if (!answer->has_value())
        {
            return complain(std::format("no script of {} has a function {}", nameOf(entity), name));
        }
        const Value& value = **answer;
        if (const auto* flag = std::get_if<bool>(&value))
        {
            return *flag ? NodeStatus::Success : NodeStatus::Failure;
        }
        if (std::holds_alternative<std::monostate>(value))
        {
            // Nothing: an action that has done its work; a condition that isn't true, as in the scripts' `if`.
            return call.stage == Stage::Test ? NodeStatus::Failure : NodeStatus::Success;
        }
        const auto* text = std::get_if<std::string>(&value);
        if (text != nullptr && call.stage == Stage::Step)
        {
            for (const NodeStatus status : {NodeStatus::Running, NodeStatus::Success, NodeStatus::Failure})
            {
                if (*text == nodeStatusName(status))
                {
                    return status;
                }
            }
        }
        const std::string got = text != nullptr
                                    ? std::format("\"{}\"", *text)
                                    : std::format("a {}", Scripting::valueKindName(Scripting::kindOf(value)));
        return complain(call.stage == Stage::Test
                            ? std::format("{} returned {}, not true or false", name, got)
                            : std::format("{} returned {}, not \"running\", \"success\" or \"failure\"", name, got));
    }

    /// @brief The file a runner's node is from (`node` is one of its compiled nodes').
    [[nodiscard]] static AssetId treeOfNode(const BehaviorRunner& runner, const BehaviorNode& node)
    {
        const CompiledTree& tree = *runner.tree();
        const auto found =
            std::ranges::find_if(tree.nodes, [&](const CompiledNode& entry) { return &entry.node == &node; });
        return tree.trees[found != tree.nodes.end() ? found->tree : 0];
    }

    /// @brief Clears blackboard values naming entities that are gone, so "is set" means it still exists.
    void forgetDestroyed(Blackboard& blackboard) const
    {
        for (const BlackboardKey& key : blackboard.values())
        {
            const auto* entity = std::get_if<Scripting::ScriptEntity>(&key.value);
            if (entity != nullptr && entity->entity != entt::null && !deps.scene.contains(entity->entity))
            {
                static_cast<void>(blackboard.set(key.name, Value{}));
            }
        }
    }

    /// @brief An entity's runner, or null.
    [[nodiscard]] BehaviorRunner* find(entt::entity entity) const
    {
        const auto found = characters.find(entity);
        return found == characters.end() ? nullptr : found->second.runner.get();
    }

    AiSceneDeps deps;
    std::map<AssetId, LoadedTree> trees;                    ///< Every tree in use.
    std::unordered_map<entt::entity, Character> characters; ///< By entity.
    std::vector<entt::entity> order;                        ///< The characters as they step.
    std::vector<std::unique_ptr<BehaviorRunner>> toStop;    ///< During sync(): replaced runners,
    std::vector<entt::entity> stopFor;                      ///< and whose they were.
    std::vector<std::string> errors;                        ///< errors().
    std::set<std::string> said;                             ///< Reported already.
};

AiScene::AiScene(AiSceneDeps deps)
    : m_impl(std::make_unique<Impl>(std::move(deps)))
{
}

AiScene::~AiScene() = default;

std::vector<std::string> AiScene::build()
{
    m_impl->trees.clear();
    m_impl->characters.clear();
    m_impl->order.clear();
    m_impl->errors.clear();
    m_impl->said.clear();
    m_impl->sync();
    return m_impl->errors;
}

void AiScene::fixedUpdate(float seconds)
{
    Impl& impl = *m_impl;
    impl.sync();
    // Nothing adds or removes characters until the next sync(): scripts only change the scene.
    for (const entt::entity entity : impl.order)
    {
        const Character& character = impl.characters.at(entity);
        if (character.runner == nullptr || !impl.deps.scene.contains(entity))
        {
            continue;
        }
        BehaviorRunner& runner = *character.runner;
        const CallBehavior call = impl.callerFor(entity, runner, seconds);
        if (!character.enabled)
        {
            runner.stop(call);
            continue;
        }
        impl.forgetDestroyed(runner.blackboard());
        static_cast<void>(runner.step(seconds, call));
    }
}

void AiScene::reloadChanged()
{
    Impl& impl = *m_impl;
    for (auto& [id, tree] : impl.trees)
    {
        LoadedTree loaded = impl.load(id);
        if (loaded.error == tree.error && sameFiles(loaded, tree))
        {
            continue;
        }
        impl.said.clear(); // what was wrong before may be wrong again, or in another way
        if (loaded.compiled == nullptr)
        {
            impl.report(tree.compiled != nullptr ? std::format("{} (the tree runs on as it was)", loaded.error)
                                                 : loaded.error);
            loaded.compiled = tree.compiled;
            tree = std::move(loaded);
            continue;
        }
        tree = std::move(loaded);
        MEOW2_LOG_INFO(impl.deps.log, "Reloaded {}", impl.deps.pathOf(id));
        for (const entt::entity entity : impl.order)
        {
            Character& character = impl.characters.at(entity);
            if (character.tree != id || !impl.deps.scene.contains(entity) ||
                !impl.deps.scene.registry().all_of<BehaviorTreeComponent>(entity))
            {
                continue;
            }
            const std::unique_ptr<BehaviorRunner> old = std::move(character.runner);
            impl.start(entity, character);
            if (old != nullptr)
            {
                character.runner->blackboard().take(old->blackboard());
                old->stop(impl.callerFor(entity, *old, 0.0F));
            }
        }
    }
}

Result<Value> AiScene::blackboardValue(entt::entity entity, std::string_view key) const
{
    const BehaviorRunner* runner = m_impl->find(entity);
    if (runner == nullptr)
    {
        return fail(ErrorCode::NotFound, "the entity runs no behaviour tree");
    }
    Result<Value> value = runner->blackboard().get(key);
    if (value)
    {
        const auto* held = std::get_if<Scripting::ScriptEntity>(&*value);
        if (held != nullptr && !m_impl->deps.scene.contains(held->entity))
        {
            return Value{};
        }
    }
    return value;
}

Result<void> AiScene::setBlackboardValue(entt::entity entity, std::string_view key, const Value& value)
{
    BehaviorRunner* runner = m_impl->find(entity);
    if (runner == nullptr)
    {
        return fail(ErrorCode::NotFound, "the entity runs no behaviour tree");
    }
    return runner->blackboard().set(key, value);
}

Result<void> AiScene::restart(entt::entity entity)
{
    BehaviorRunner* runner = m_impl->find(entity);
    if (runner == nullptr)
    {
        return fail(ErrorCode::NotFound, "the entity runs no behaviour tree");
    }
    runner->restart();
    return {};
}

const BehaviorRunner* AiScene::runnerOf(entt::entity entity) const
{
    return m_impl->find(entity);
}

std::size_t AiScene::characterCount() const
{
    return static_cast<std::size_t>(
        std::ranges::count_if(m_impl->characters, [](const auto& entry) { return entry.second.runner != nullptr; }));
}

std::span<const std::string> AiScene::errors() const
{
    return m_impl->errors;
}
} // namespace Meow2::Ai
