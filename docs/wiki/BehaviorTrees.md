# Behaviour trees

How a character decides what to do (M15 PR 1, #325): a tree of small decisions, read from the most important to the
least, that calls functions of the character's own scripts. Several characters share one tree; each has its own state
and its own memory (the *blackboard*).

- Public headers: `Meow2/Ai/BehaviorTree.h` (the file), `Blackboard.h`, `BehaviorRunner.h` (one character),
  `AiComponents.h`, `AiScene.h` (every character of a scene)
- Private code: `src/Ai/`; editor commands in `Meow2Editor/src/Editing/BehaviorCommands.cpp`
- Not here yet: the window that edits a tree as a graph and lights up the branches taken (the next PR), and finding a
  path around obstacles (navigation meshes)

## Using one

1. Right-click in the Assets window → **Create behaviour tree** makes a `.m2tree` file. It's text (TOML); until its
   window exists, edit it as text or through the commands below.
2. Give an entity a **BehaviorTree** component and pick the tree. The entity also needs a `Script` with the functions the
   tree names. `values` starts this entity's memory differently from the tree, one `key=value` each (`speed=3.5`,
   `home=1, 0, 4`).
3. Play. Saving the tree while playing uses it at once, and characters keep what they remember. A tree that can't run is
   reported in the console, and the old one runs on.

```toml
format = "meow2.behaviortree"
version = 1
root = 1

[[key]]
name = "enemy"
type = "entity"

[[node]]
id = 1
kind = "selector"
children = [2, 5]
comment = "Chase if there's someone to chase, otherwise patrol"

[[node]]
id = 2
kind = "sequence"
children = [3, 4]

[[node]]
id = 3
kind = "condition"
key = "enemy"
compare = "isSet"

[[node]]
id = 4
kind = "action"
function = "chase"
arguments = { target = "$enemy", speed = 4 }

[[node]]
id = 5
kind = "action"
function = "patrol"
```

## Nodes

Every node ends with **success** or **failure**, or is still **running**.

| Kind | What it does |
|---|---|
| `selector` | Tries its children in order and runs the first that doesn't fail. "What's most important that I can do?" |
| `sequence` | Runs its children one after another; fails when one fails |
| `parallel` | Runs all at once; fails when one fails, succeeds when all have. `untilFirst`: ends with its first child, interrupting the others |
| `invert`, `succeed` | Turn the child's result around, or into success |
| `repeat` | Runs its child again each time it succeeds, `count` times (0: forever); fails with it |
| `cooldown` | Fails for `seconds` after its child last ended |
| `timeLimit` | Interrupts its child and fails after `seconds` |
| `condition` | Compares a `key` (`isSet`, `notSet`, `==`, `!=`, `<`, `<=`, `>`, `>=`), or asks a script `function` |
| `action` | Calls a script `function` every step until it's done |
| `wait` | Runs for `seconds`, up to `variation` shorter or longer at random |
| `setValue` | Writes a `value` to a `key` |
| `subtree` | Runs another tree in its place; trees with the same key share its value |

A node may have several parents: each place it's used runs on its own. A text such as `"$enemy"` in `arguments` or
`value` stands for that key's value when the node runs.

## Actions and conditions in scripts

```lua
function Guard:patrolStart(args) end            -- optional: before the first step
function Guard:patrol(dt, args)                 -- every fixed step
    return "running"                            -- or "success", "failure"
end
function Guard:patrolStop(result) end           -- optional: "success", "failure" or "interrupted"

function Guard:canSee(args) return true end     -- a condition: true or false
```

In C# the names start with a capital: `object Patrol(float dt, Record args)`, `bool CanSee(Record args)`. Trailing
parameters may be left out. An action that returns nothing (or `true`) succeeded; `false` is a failure.

Scripts reach the memory with `entity:blackboard(key)`, `entity:setBlackboard(key, value)` and make the tree start
again with `entity:restartBehavior()`. They work from `onStart` on. Keys have a type (`bool`, `number`, `text`,
`vector`, `entity`), and writing another type is an error that names both. An entity that was destroyed becomes none.

A function no script has, or an answer that makes no sense, is reported once, and the node fails.

## Interrupting

What runs is left at once, not at its end, when something more important comes up:

- In a **selector**, when the conditions in front of a more important child *become* true, that child takes over.
- In a **sequence**, when a condition before the running child no longer holds, the sequence fails.

The interrupted action's `Stop` function hears `"interrupted"`, so it can put things right (stop an animation, let go
of a door). A condition with `once` is only checked on the way in and never interrupts.

A branch that failed although its conditions hold waits until they have been false once before it may interrupt again.
Otherwise a guard that sees someone it can't reach would switch between chasing and patrolling every step.

## Commands

| Command | What it does |
|---|---|
| `behaviorTree.create` | A new `.m2tree`, empty or with `keys` and `nodes` |
| `behaviorTree.info` | A tree's keys and nodes, and `problems`: what keeps it from running, by node |
| `behaviorTree.set` | Changes `root`, `keys` or `nodes` (undoable) |
| `behaviorTree.state` | While playing: an entity's blackboard, how every node stands or last ended and when, and the latest events |

The local test project has a scene of guards (`Scenes/AI/Guards.m2scene`) made over MCP. The commands work [over MCP](Mcp.md) like every command. `play.state` counts the trees running and lists their errors with the
scripts'.

## How it works

- **The file is a flat list** of nodes that name their children by ID, so moving a branch changes one line and git
  merges edits to different nodes.
- **`compileBehaviorTree()`** checks a tree and copies its sub-trees and shared nodes to every place they're used, in
  depth-first order. The result never changes and is shared by all characters running it.
- **`BehaviorRunner`** holds one character's state per node and steps from the root down to what runs, every fixed step.
  It knows no scripts: a callback answers for them, so its tests need none. It also records each node's last result
  and the latest 256 starts and ends, which the editor shows.
- **`AiScene`** keeps a runner per entity with the component, picks up entities made and destroyed while playing, and
  steps them in `EntityId` order. Waits are seeded from the entity's ID, so a replay waits the same.
- **Order in a fixed step** (`GameSession`): scripts' `onFixedUpdate`, then the trees, then physics. So what a script
  notices this step is acted on this step, and movement reaches physics in the same one.
- **Stop** ends the trees without telling the running actions; clean up in `onDestroy`.
- **Packed games** need nothing special: `.m2tree` files are packed like any other.
- **Threading:** the main thread, like scripts.

## Tests

`Ai.*` (files, checks, blackboard, every node kind, interruption, recording), `Scripting.*.CallsReturnValues`,
`Game.GameBehaviorTest.*` (Lua, C#, reloading), `Editor.AssetCommands.BehaviorTreeCommands`,
`Editor.PlayModeTest.BehaviorTreeState`; the Player's packed fixture games run a tree each.
