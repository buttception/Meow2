# Navigation

How characters find their way (M15, #329): the surface they can walk on (the *navigation mesh*) is built from the
scene's colliders, paths are looked up on it, and agents follow them around walls and each other. In 3D scenes and in
2D scenes seen from above.

- Public headers: `Meow2/Navigation/NavMesh.h` (the surface and paths), `NavCrowd.h` (moving agents), `NavGeometry.h`
  (colliders to triangles), `NavigationComponents.h`, `NavigationScene.h` (a whole scene)
- Private code: `src/Navigation/`, the library only in `src/Navigation/Recast/`; the editor's commands in
  `Meow2Editor/src/Editing/NavigationCommands.cpp`
- Library: [Recast Navigation](https://github.com/recastnavigation/recastnavigation) v1.6.0, chosen with
  `MEOW2_NAVIGATION_BACKEND` (`Recast` or `None`)
- Not here: jumping through platformer levels, several agent sizes in one scene, areas that cost more to cross;
  flying and swimming are [Flight](Flight.md)

## Using it

1. Build the level from entities with a `Collider` (3D) or `Collider2D` (2D). There's nothing else to mark: whatever
   doesn't move is ground and walls.
2. Give the character a **NavAgent**. To have it follow something, set `target` to that entity. Otherwise send it from a
   script:

   ```lua
   function guard:onFixedUpdate(dt)
       local state = self.entity:moveTo(10, 0, 4)   -- "running", "success" or "failure"
   end
   ```
3. Play. **View → Navigation → Show navigation mesh** draws the surface in the editor viewport.

`moveTo` may be called every step: asking again for the same place changes nothing, and it returns what a
[behaviour tree](BehaviorTrees.md) action returns, so `return self.entity:moveTo(x, y, z)` is a whole action.

### Components

| Component | What it does |
|---|---|
| `NavAgent` | Walks: `speed`, `acceleration`, `stoppingDistance`, `radius` (room among other agents), `avoid`, `turnSpeed`, `target` |
| `NavLink` | A way the ground doesn't have, from the entity to `end` (in its local space): a jump (`arcHeight`), a ladder, a door. `bidirectional`, `radius` (how far its ends may be from the mesh), `enabled` |
| `NavObstacle` | How a collider counts. On a moving body (a crate, a door) it blocks wherever the body comes to rest; `enabled` off: navigation ignores the collider |

What moves the agent is what it's made of: a `CharacterController` (or `CharacterController2D`) walks, a dynamic
`RigidBody` (or `RigidBody2D`) gets a velocity, anything else has its transform moved.

### Which colliders count

| Collider | Counts as |
|---|---|
| Without a body, or on a static one | A wall, and ground on top where it isn't too steep |
| On a moving body, or a character | Nothing: agents steer around each other, physics does the rest |
| On a moving body with a `NavObstacle` | A wall where it rests, never ground |
| A sensor, a one-way platform, or `NavObstacle.enabled` off | Nothing |

A door is a `NavLink` through the doorway whose `enabled` a script turns on and off, or a body with a `NavObstacle`.

### Scene settings

The **Navigation** setting says who the mesh is for: `agentRadius` (how far it keeps from walls), `agentHeight` (room
overhead), `maxSlope`, `stepHeight` and `cellSize` (how finely the level is measured: smaller follows walls more
closely and takes longer). One mesh serves every agent of a scene, so choose the values of the largest.

### 2D scenes

A 2D scene is taken as seen **from above**: every `Collider2D` is a wall, and the ground is everything between them,
out to `flatMargin` metres beyond the outermost one. Paths, scripts and agents use X and Y as the scene does. Side-on
platformers aren't covered: a walkable surface there would need to know how high a character jumps.

## From scripts

The same in Lua and C# ([Scripting](Scripting.md)):

| Function | Returns |
|---|---|
| `entity:moveTo(x, y[, z])` | `"running"`, `"success"` or `"failure"` (it can't get there: it goes as near as it can); `z` is needed in 3D |
| `entity:stopMoving()`, `entity:isMoving()` | |
| `navigation.findPath(from, to)` | `{ points, complete, length }`; `points` is a flat list `x, y, z, x, y, z, …`; nil when either end is off the mesh |
| `navigation.nearestPoint(position[, distance])` | The nearest walkable point, or nil (C#: an empty array) |
| `navigation.raycast(from, to)` | `{ point, normal }` where walking straight is stopped, or nil when nothing is in the way |
| `navigation.randomPoint(around, radius)` | A reachable point, or nil (C#: an empty array): wandering |

## Baking

Without anything baked, the mesh is built when a game with an agent starts, on every core. **View → Navigation → Bake
navigation mesh** saves it as `<scene>.m2nav` beside the scene, which then names it, so the game loads it. A baked mesh
is only used while it fits: it remembers a fingerprint of the colliders and settings it was made from, and once the
level has changed the game builds its own. So a stale file costs time, never a character walking through a wall.

Baking is optional, and worth it for large levels.

## Commands

| Command | |
|---|---|
| `navigation.show {on}` | Draws the mesh in the editor viewport; saved in the editor's settings |
| `navigation.bake`, `navigation.clear` | Makes the baked file; stops using it. Undoable, not while playing |
| `navigation.status` | Polygons, tiles, links, `baked` (`none`, `current`, `outdated`, `unusable`), agents, errors |
| `navigation.findPath {from, to}` | The way between two places, to check a level without playing it |

In the viewport the surface is teal with its edges brighter, links are orange (red when they're off or an end found no
mesh), and agents' ways are yellow while playing. Of a level too large to draw whole, the part nearest the camera is
drawn.

## How it works

1. **Colliders to triangles** (`navPieces`): each collider becomes triangles in world space, with a fingerprint. In a
   2D scene the outlines are laid flat and raised into walls over one large floor.
2. **Triangles to a mesh** (Recast): the triangles are drawn into a grid of columns (*voxels*). Columns too steep, too
   low overhead, or nearer to a wall than the agent's radius are dropped, and what's left is cut into convex polygons.
   Because the radius is already taken off, a path may treat the agent as a point.
3. **Tiles:** the level is cut into squares, each built on its own, as jobs. A change builds only the tiles it touches
   again; the result is the same as building everything.
4. **Paths** (Detour): A* over the polygons, then the corridor found is pulled tight like a string, which gives the
   corners.
5. **Agents** (Detour's crowd): each step, an agent picks the velocity nearest to the one it wants that doesn't run into
   the others. Links are crossed by our own code, because Detour crosses them at a speed that can't be set.

`NavigationScene` runs between scripts (and behaviour trees) and physics on the fixed step, so an order given this step
moves the character this step. It looks for changed colliders six times a second.

The library's memory is counted under `MemTag::Navigation`. The same level and calls give the same meshes, paths and
random points on every run.

## Tests

`Navigation.*` (the mesh, colliders, the scene), `Scripting.*` and `Game.GameNavigationTest.*` (a guard walks around a
wall, in Lua and C#), `Editor.NavigationCommandsTest.*` and `Editor.NavigationLinesTest.*`.
