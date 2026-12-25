# Behaviour trees

How a character decides what to do (M15, #325 and #327): a tree of small decisions, read from the most important to the
least, that calls functions of the character's own scripts. Several characters share one tree; each has its own state
and its own memory (the *blackboard*).

- Public headers: `Meow2/Ai/BehaviorTree.h` (the file), `Blackboard.h`, `BehaviorRunner.h` (one character),
  `AiComponents.h`, `AiScene.h` (every character of a scene)
- Private code: `src/Ai/`; the editor's commands in `Meow2Editor/src/Editing/Behavior*.cpp`, its window in
  `Meow2Editor/src/Panels/BehaviorTreeDock.cpp` and `BehaviorGraphView.cpp`
- Finding a way around obstacles: `return self.entity:moveTo(x, y, z)` in an action ([Navigation](Navigation.md))

## Using one

1. Right-click in the Assets window → **Create behaviour tree** makes a `.m2tree` file and opens its
   [window](#the-window). Double-click the file to open it again. It's text (TOML), so it can be edited and merged as
   text too.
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

## The window

The graph reads from **right to left**, like the tool shown for *The Division*: the tree starts at the right, children
are to the left of their parent, and what's most important is on top. The numbers on the links are the order children are
tried in.

| To | Do |
|---|---|
| Add a node | **Add node** (under the selected one), right-click, or drag a line from a pin onto nothing |
| Connect two | Drag from the pin at a parent's left to its child, or from a child's right to its parent |
| Change the order | Drag a node above or below its siblings |
| Disconnect | Click the link, then Delete |
| Remove | Select, then Delete; what was under a node stays, faint, and doesn't run |
| Select several | Ctrl + click, or drag a box |
| Look around | Middle or right button pans, the wheel zooms, F shows the selection or everything |
| Open a sub-tree | Double-click its node |
| Tidy up | **Arrange** |

The panel at the right has the selected node's fields, the **blackboard** (keys can be renamed: nodes that use one
follow) and the **problems** that keep the tree from running; click one to go to its node. In values, `2.5` is a number,
`true` a switch, `1, 2, 3` a vector, `$enemy` the value of that key, anything else a text (`"5"` for the text 5).

### Watching a character

Press Play and select a character: the branches it goes through light up.

| Colour | The node |
|---|---|
| Blue | is running |
| Green | succeeded |
| Red | failed |
| Orange | was interrupted by something more important |
| Grey | hasn't run |

A result is brightest right after it happened and fades to a tint in a second and a half, so what just changed stands
out. The word above the node says the same as its colour. The **Character** list shows everybody who runs this tree, also
as a sub-tree of theirs; choosing one selects it in the scene. The blackboard's **Now** column has its values, and
**Latest** its last starts and ends. When a node is used in several places, the graph shows the one that runs, else the
latest.

Changes made while playing are used at once and stay after Stop, but they can't be undone, like every change made while
playing.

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
| `behaviorTree.info` | A tree's keys and nodes, `problems`: what keeps it from running, by node, and `positions`: where the graph shows each node |
| `behaviorTree.set` | Changes `root`, `keys` or `nodes`, each as a whole |
| `behaviorTree.addNode`, `.setNode`, `.removeNodes` | One node, or some: `setNode` changes only the fields given |
| `behaviorTree.connect`, `.disconnect` | A link between two nodes; a loop, or a child a node can't have, is refused |
| `behaviorTree.moveNodes`, `.arrange` | Where nodes are; one moved past a sibling changes places with it |
| `behaviorTree.setRoot` | Where the tree starts |
| `behaviorTree.setKey`, `.removeKey` | A key of the blackboard: add, rename, type, start value |
| `behaviorTree.characters` | While playing: who runs a tree |
| `behaviorTree.state` | While playing: an entity's blackboard, how every node stands or last ended and when, and the latest events |

Everything that changes a tree is one undo step and answers with its `problems`. The window uses the same commands.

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

### The window

- **`BehaviorEdit`** holds the edits as plain functions on a tree. The commands read the file, run one, and write it back;
  undo writes the tree from before.
- **`BehaviorGraphView`** only draws nodes and reports what the mouse did. A drag is reported at the drop, so it's one
  undo step.
- **`BehaviorTreeDock`** turns those reports into commands, and reads the tree again when an asset changed: after its own
  edit, an undo or an agent's.
- **Nodes without a position** (written by hand or by an agent) are placed when shown, not in the file. The first change
  saves all places.
- **Arranging** gives each node without children a row of its own and centres every other between its children, so nothing
  overlaps; a node with several parents goes left of them all.
- **While playing** it asks `behaviorTree.state` 20 times a second and maps the running copies of each node back to the
  one in the file.

## Tests

`Ai.*` (files, checks, blackboard, every node kind, interruption, recording), `Scripting.*.CallsReturnValues`,
`Game.GameBehaviorTest.*` (Lua, C#, reloading), `Editor.AssetCommands.BehaviorTreeCommands`,
`Editor.PlayModeTest.BehaviorTree*`, `Editor.BehaviorEdit.*`, `Editor.BehaviorGraphViewTest.*`,
`Editor.BehaviorTreeDockTest.*`; the Player's packed fixture games run a tree each.
