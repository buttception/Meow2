# Prefabs (`.m2prefab`)

An entity with everything under it, saved as an asset. Place copies of it in scenes, change some of them, and change the prefab once to have all the others follow. Scripts spawn copies while the game runs: enemies, missiles, doors, furniture.

- Code: `Meow2/Assets/PrefabLibrary.h` (reading, copies, differences), `Meow2/Scene/PrefabLink.h` (what marks a copy), `Meow2/Scene/EntityRecord.h` (entities as data), `GameWorld::spawnPrefab()` and `GameSession::spawnPrefab()` (while playing), the editor's `PrefabCommands` and `SceneDocument`.
- Status: ✅ M17 PR 1 (#343).

## In the editor

- **Create:** right-click an entity in the Hierarchy → Create prefab. It goes to `Assets/Prefabs`, named after the entity, which becomes the first copy.
- **Place:** drag a prefab from the Assets dock into the Hierarchy, or right-click it → Place in scene.
- **Change a copy:** as any other entity. The Inspector shows changed values in blue; right-click one → Revert to prefab. It also has **Apply** (put all of its changes into the prefab) and **Revert** (take them all back).
- **Edit the prefab itself:** double-click it. It opens on its own, like a small scene, with every tool of the editor; Save writes the prefab, and **← Back to the scene** returns to the scene, where the copies have followed.
- **Unpack:** makes a copy ordinary entities that no longer follow.
- **Prefabs inside prefabs:** place a copy of one inside another. A **variant** is a prefab whose root is a copy of another prefab, changed. A prefab can't contain itself; the editor refuses it.

A copy's own place and name never count as changes: moving a copy doesn't move the others, and Apply leaves them out.

| Command (tool over MCP) | What it does |
|---|---|
| `prefab.create {id, path}` | saves an entity and what's under it; returns the prefab's asset ID |
| `prefab.place {prefab, parent, position, name}` | adds a copy; the prefab by ID or path |
| `prefab.apply {id}` | the copy's changes into the prefab's file |
| `prefab.revert {id, component, field}` | the whole copy, an entity, a component or one value back to the prefab |
| `prefab.unpack {id}` | ordinary entities |
| `prefab.open {path}`, `prefab.close` | the prefab on its own, and back |
| `prefab.info {id}` | the prefab, the copy's root, and what differs |

All but opening and closing can be undone. They're off while the game plays.

## From scripts

```lua
local Gun = { missile = "019a7c2e-41d0-8000-8240-3f2a9c11d5e1" }   -- the prefab's asset ID

function Gun:onStart()
    scene.preload(self.missile)              -- load its models now, not at the first shot
end

function Gun:onUpdate(dt)
    if input.wasPressed("Space") then
        local missile = scene.spawn(self.missile, { at = self.entity, position = { 0, 0, 2 } })
        missile:setVelocity(0, 0, 40)        -- its body is there already
    end
end
return Gun
```

```csharp
Entity missile = Scene.Spawn(Missile, new Record { { "at", Entity }, { "position", new[] { 0.0, 0.0, 2.0 } } });
```

- **`scene.spawn(prefab[, options])`** returns the copy's root. Options: `position`; `rotation` (pitch, yaw and roll in degrees, or a quaternion); then either `parent` (put it under an entity; position and rotation are in its space) or `at` (start where an entity is and as it's turned; position and rotation are relative to it, its scale isn't taken over).
- **What happens when:** the entities, their bodies and their play-on-start sounds are there when `spawn` returns, so the script can push what it made. The copy's own scripts are made, and their `onStart` called, once the functions running now are done, and always before their first `onUpdate`.
- **`entity:destroy()`** takes the entity, what's under it, their bodies, sounds and scripts.
- **`scene.preload(prefab)`** loads its models, scripts and sounds. Without it the first copy makes the frame wait for the files.
- A 3D scene that started without any 2D bodies has no 2D physics world, so 2D bodies spawned there don't move (said once in the log).

**No pool to manage.** Spawning a copy of two entities with a body and a script takes about 5 µs in an optimised build (150 µs in Debug). So nothing keeps destroyed copies for reuse: a pool would save little, and every script would have to put its entity back to how it started. What does cost, loading files, is done once per prefab.

## The file

A prefab is a [scene file](SceneFiles.md) with exactly one entity at the top and no scene settings, and a `.meta` with its `AssetId`. In a scene, a copy is its root and only what differs:

```toml
version = 2

[[entity]]                                  # a copy: unchanged but for its place
id = "019a7c2e-41d0-8000-8140-3f2a9c11d5e1"
name = "Tank 2"
prefab = "019a7c2e-41cf-8000-8240-77e0b2a4c3d9"

[entity.LocalTransform]
position = [4.0, 0.0, 0.0]
rotation = [0.0, 0.0, 0.0, 1.0]

[[entity]]                                  # its turret, with one value of its own
id = "…"
copy = "019a7c2e-41d0-8000-8140-3f2a9c11d5e1"
source = "019a7c2e-41cf-8000-8140-000000000002"

[entity.Health]
value = 50.0
```

- `removed` lists entities the copy doesn't have, `removedComponents` components. Entities added under a copy are ordinary blocks.
- Files without copies stay at version 1, so older builds read them.
- A game package holds the prefabs like other assets.

## How it works

- **`Scene::PrefabLink`** on every entity of a copy names the prefab, the entity in it (its *source*) and the copy's root.
- **Derived IDs:** a child's `EntityId` in a copy is computed from the root's ID and its source's. So an unchanged child needs no line in the scene file, and a reference to it (a script's target, a joint) still finds it next time.
- **Overrides are found, not tracked.** Saving compares each value with the prefab's and writes those that differ. Nothing has to be marked while editing, so every way of changing a value (Inspector, gizmo, agent, undo) works without knowing about prefabs. The price: a value set to what the prefab already says isn't an override, and follows the prefab later.
- **When a prefab changes**, the open scene is written to text with the old prefab, which leaves only the overrides, and read again with the new one. Entities keep their IDs, so undo and the selection survive.
- **Versions:** an override written in an older version of a component is laid over the prefab's values in that version, then migrated with them.
- **A prefab that's missing** leaves a placeholder with the copy's name and place; everything the file said is kept and written back.
- **Spawning** makes the entities from the prefab's records (`copyPrefab()`, `createEntities()`), sets their world transforms without visiting the rest of the scene (`TransformHierarchy::placeNew()`), then hands them to `PhysicsScene::add()`, `AudioScene::startNew()` and `ScriptScene::add()`. Behaviour trees, agents and animations look for new entities themselves every step.

## Why it's done this way

- **Values compared at save** rather than a list of overrides kept beside each copy (Unity's way): one source of truth, and nothing that can disagree with the scene.
- **A copy in a scene file is a reference plus differences** rather than all its entities: that's what makes it follow the prefab, and it keeps files and merges small.
- **The scene file's format again** rather than one of its own: the same reader, writer, migrations and tests, and a prefab opens in the editor as a scene.

## Tests

`Assets.PrefabTest.*` (copies, overrides, following, nesting, cycles, missing prefabs, migrations, applying), `Assets.SceneFileTest.ScenesWithoutCopiesStayVersion1`, `Physics.PhysicsSceneTest.EntitiesComeAndGo` and the 2D one, `Scripting.*.SpawnedEntitiesRunTheirScripts` and `SpawnChecksItsArguments`, `Game.GameSessionTest.SpawnsPrefabs` (prints what a copy costs), `Editor.PrefabCommandsTest.*`, `Editor.McpHeadlessTest.PrefabsOverMcp`.

## Not yet

A list of all of a copy's differences in one window, applying single values to the prefab, and several prefabs open side by side.
