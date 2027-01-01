# Flight

Ships, drones, birds and fish that steer through open space: to a place, after another entity, away from it, around it
or in formation with it, while they keep clear of each other and of colliders. [Navigation](Navigation.md) is for
characters that walk: it only knows surfaces.

- Status: ✅ M17 (#370)
- Component: `FlightAgent`
- Header: `Meow2/Navigation/FlightScene.h`
- Private code: `src/Navigation/FlightScene.cpp`. No library: it needs no navigation mesh, so it also works in builds
  without one (`MEOW2_NAVIGATION_BACKEND=None`)
- 3D scenes only

## Using it

1. Give the entity a **FlightAgent**. With a dynamic `RigidBody` (gravity scale 0) it's flown by its velocity and can be
   pushed and hit; without one its transform is moved.
2. Give it an order, in the Inspector (`order`, `target`, `destination`) or from a script:

   ```lua
   function Wing:onFixedUpdate(dt)
       self.entity:chase(self.enemy, 30)      -- "running", and "success" once within 30 m
   end
   ```
3. Play.

| FlightAgent field | What it does |
|---|---|
| `speed`, `acceleration`, `turnSpeed` | its fastest (m/s), how fast that changes (m/s²) and how fast it turns (degrees per second) |
| `alongNose` | on: it only flies where it points, as a plane; off: any way, as a drone |
| `bank` | how far it leans into turns, degrees |
| `radius` | the room it needs, metres |
| `avoidAgents`, `avoidColliders`, `lookAhead` | what it steers around, and how many seconds of flight ahead it looks for colliders |
| `order`, `target`, `destination` | what it does, to whom or where |
| `stoppingDistance`, `distance`, `offset` | near enough to a place; how far from its target; its place in a formation, in its leader's own directions |

## From scripts

| Function | What it does |
|---|---|
| `entity:flyTo(x, y, z)` | flies to a place |
| `entity:chase(target[, distance])` | flies to where the target will be, up to `distance` metres from it |
| `entity:flee(target[, distance])` | flies away until `distance` metres from it |
| `entity:orbit(target[, distance])` | circles it, until told otherwise |
| `entity:follow(leader[, offset])` | keeps its place in the leader's formation: `{right, up, forward}` in metres |
| `entity:stopFlying()` | brakes, and stays |
| `entity:isFlying()` | false once it's there, has no order, or its target is gone |
| `entity:flightVelocity()`, `entity:setFlightVelocity(v)` | its velocity; set it on a ship that appears in full flight |

The first five answer `"running"`, or `"success"` once it's there, so each is a whole
[behaviour tree](BehaviorTrees.md) action. They may be called every step or once. C# has the same functions in
PascalCase (`Entity.Chase(target, 30)`).

## What it doesn't do

- **Find a way through a maze.** It flies around an asteroid or a station, not out of a closed hall with one door. Send
  ships from place to place there.
- **Guarantee no collision.** Speed, acceleration and turning have limits, so a fast ship with a slow turn can still hit
  something. Give `lookAhead` more seconds, or the ship more `turnSpeed`.

## Thousands of ships

Full entities are for the ships near the player. For the rest use a [compute shader](ComputeShaders.md), and swap the
ships that come near: see [Swapping an element for an entity](ComputeShaders.md#swapping-an-element-for-an-entity).

### What it costs

One fixed step of `FlightScene`, in a RelWithDebInfo build on 16 threads of a Ryzen 9 9950X3D
(`FlightSceneTest.DISABLED_Cost`; physics, scripts and drawing come on top):

| Ships | In open space | Around 300 rocks |
|---|---|---|
| 1,000 | 1.0 ms | 2.2 ms |
| 2,000 | 2.0 ms | 3.2 ms |
| 5,000 | 5.0 ms | 7.9 ms |
| 10,000 | 12.7 ms | 14.8 ms |

A step has 16.7 ms for everything at 60 per second, so keep full ships to one or two thousand.


## For agents (MCP)

`component.add` and `component.setField` set a `FlightAgent` up; `navigation.status` lists all of them under
`flightAgents`, with their order, and while playing their status and velocity.

## How it works

Each fixed step, after the scripts and before the physics:

1. **Where everybody is:** positions and velocities of agents and targets are read on the main thread. Steps 2 to 4 run
   on jobs.
2. **Colliders:** a quarter of the agents, in turn, sweep a sphere along their flight for `lookAhead` seconds. What's hit
   is remembered until the next look. A moving ship changes little in four steps, and sweeps are the most expensive part.
3. **Steering:** the order gives a velocity the agent would like. Chasing matches the target's movement across the line
   between them, so that line keeps its direction and the two meet (parallel navigation). Then neighbours bend it: for
   each, the time at which the two come closest is worked out, and the agent moves aside by what would be missing then.
   So ships that pass each other safely don't react at all, and ships on a collision course react early. Neighbours come
   from a grid sorted by where each ship will be halfway through the time looked ahead: the sphere around that point
   holds its whole way, so only ships whose spheres touch need a closer look.
4. **Flight:** acceleration, turning and banking limit what comes of it, and the result goes to the body or transform.

Agents only read what was there at the start of the step, and are handled in a fixed order, so the same inputs give the
same flight however many threads work on it.

## Tests

`FlightSceneTests.cpp` (orders, avoidance, colliders, bodies, limits, determinism, nonsense input),
`GameSessionTests.cpp` (Lua and C# giving orders in a game), `NavigationCommandsTests.cpp` (over commands).
