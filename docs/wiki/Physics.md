# Physics

Rigid bodies for games: things fall, collide, slide and rest; rays and shapes can be cast into the world; code learns what touched what. The engine talks to one interface, `Meow2::Physics::PhysicsWorld`, and the library behind it is chosen at build time (techstack.md §3, §14).

- Code: `Meow2Engine/include/Meow2/Physics/` (`PhysicsTypes.h`, `PhysicsLibrary.h`, `PhysicsWorld.h`); `src/Physics/PhysicsValidation.*` (checks every backend shares); `src/Physics/Jolt/` (the Jolt backend); `src/Physics/None/` (a build without physics).
- Library: **Jolt Physics v5.7.0** (`external/JoltPhysics`, MIT).
- Status: ✅ M8. The interface, the Jolt and None backends and the contract tests (#236); `RigidBody` and `Collider` components with `PhysicsScene`, and Play in the editor (#244); joints, height-field terrain and a character controller (#248). 2D physics (Box2D) is its own milestone, M9; double precision comes with terrain streaming.

## In scenes: RigidBody and Collider

Games and the editor don't create bodies by hand: entities get components, and a `PhysicsScene` turns them into bodies (`PhysicsComponents.h`, `PhysicsScene.h`). The rules are Unity's (owner decision 2026-11-27):

- **`Collider`** gives an entity a shape: `box` (`size`, full lengths), `sphere` (`radius`), `capsule` (`height` overall and `radius`, along the entity's Y) or `mesh` (the triangles of the entity's `MeshRenderer` mesh), offset by `center`, with `friction`, `restitution` and `sensor`.
- **A Collider without a RigidBody** on it or above it is **static**: the level, the floor, walls.
- **`RigidBody`** (`motion`: `dynamic` or `kinematic`, `mass` (0: from the volume), damping, `gravityScale`, `continuous`, `allowSleep`) makes the entity a body, and **every Collider on it and on its descendants** (down to the next RigidBody) becomes one compound shape, placed where they are under it.
- **World scale scales colliders**: a box scaled 2 × 1 × 1 has a collider twice as long; a sphere takes the largest axis; a capsule the largest of X and Z for its radius and Y for its height.
- **Meshes**: a mesh collider on a static entity is the triangles; on a body it becomes their **convex hull** (Jolt, like every library, can't simulate a moving triangle soup). A body made of several mesh parts uses a hull per part.
- **Each step** (`PhysicsScene::step()` in `fixedUpdate`): kinematic bodies are moved to their entity's world transform; the world steps; awake dynamic bodies write their pose back into the entity's `LocalTransform` (relative to its parent, its scale kept); then the world transforms are updated.
- **Entities that come and go while it runs:** `PhysicsScene::add()` makes the bodies of entities just added ([spawned prefabs](Prefabs.md#from-scripts)), whole trees at a time; a collider can't join a body that has its shapes already. Each step first drops the bodies, joints and characters of destroyed entities. `PhysicsScene2D` does the same.
- `PhysicsScene::build()` returns what couldn't be simulated (a shape with a size of 0, a mesh with no triangles, a hull from a flat mesh) as warnings, also logged, and leaves those parts out.
- The component fields are in the scene file like any others (`[entity.RigidBody]`, `[entity.Collider]`), and in the editor's Inspector and MCP commands (`component.add`, `component.setField`).
- **`heightField`** colliders are terrain from a grayscale texture asset (`heightMap`, its red channel, 0 black to 1 white): `size.x` by `size.z` metres centred on `center`, white `size.y` high, static only (one under a RigidBody is skipped with a warning). `heightMapFromImage()` turns a decoded picture into a square grid (nearest texel, at most 257 samples a side); the app gives `PhysicsScene` a `heightMapOf` callback that reads the texture (the editor decodes the project file), so physics doesn't depend on the asset manager.
- **`Joint`** holds the entity's body (its RigidBody, or the one it's under) to the `connected` entity's body, or to the world when it has none: `fixed`, `hinge` (about `axis`, limits in degrees), `slider` (along `axis`, limits in metres) or `distance` (between `anchor` and `connectedAnchor`, from `minLimit` to `maxLimit` metres). `anchor` and `axis` are in the entity's space. Joints are built after the bodies, in EntityId order.
- **`CharacterController`** makes the entity a walking character instead of a body: an upright capsule (`height`, `radius`) standing on the entity's origin, that climbs steps up to `stepHeight`, walks up slopes up to `maxSlope` degrees, slides along walls and rides moving platforms. `PhysicsScene::setCharacterInput(entity, move, jump)` says where to walk (a direction, times `moveSpeed`) and whether to jump (`jumpSpeed`, from the ground only); gravity and falling are the scene's. Only its position is written back, and it turns to face where it walks. Code that steers a character uses `setCharacterVelocity(entity, velocity)` and `jumpCharacter(entity)` instead (scripts: `entity:walk()`, `entity:jump()`, see [Scripting](Scripting.md)): any speed, and the caller turns it. Changing its entity's position yourself teleports it. In the editor's Play, characters with `playerInput` walk with W, A, S, D (relative to the main camera, on the ground) and jump with Space.
- Mesh triangles come from `CollisionMeshes` (positions and indices per mesh `AssetId`), filled by whoever loads models (the editor keeps them when it imports); `PhysicsScene` asks a callback which mesh an entity shows, so the physics module doesn't depend on the renderer.

## Using it

```cpp
// Composition root: the library's process-wide state first, then a world (both owned here).
Meow2::Physics::PhysicsLibrary physics{engineLog};
auto world = *Meow2::Physics::PhysicsWorld::create({.library = physics, .jobs = jobs, .log = engineLog}, {});

using namespace Meow2::Physics;
const BodyId floor = *world->createBody({.shape = BoxShape{{50.0F, 0.5F, 50.0F}},
                                         .position = {0.0F, -0.5F, 0.0F},
                                         .motion = MotionType::Static});
const BodyId crate = *world->createBody({.shape = BoxShape{}, .position = {0.0F, 5.0F, 0.0F}, .userData = entityBits});

// In fixedUpdate (techstack.md §23):
world->step(1.0F / 60.0F);
const Meow2::Math::WorldPosition where = world->position(crate);
for (const ContactEvent& event : world->contactEvents()) { /* play a sound on Begin, … */ }
```

| Build option | Values | |
|---|---|---|
| `MEOW2_PHYSICS_BACKEND` | `Jolt` (default), `None` | `None` builds the engine without a physics library: `PhysicsWorld::create()` returns `ErrorCode::Unsupported`, and `physicsAvailable()` is false. |

## The API

- **Bodies** (`createBody(BodyDesc)`, `createBodies` for many at once on all cores, `destroyBody`, `contains`): a shape, a position and rotation, a `MotionType`, a collision layer, friction, restitution, density (mass comes from volume × density), damping, a gravity scale, `sensor`, `allowSleep`, `continuous` (no tunnelling for fast bodies), starting velocities and `userData` (an `EntityId`'s bits, given back in hits and events).
  - `Static`: never moves, cheapest. `Kinematic`: moved by code with `moveKinematic()`, which gives it the velocity to get there in one step, so it pushes what's in the way. `Dynamic`: moved by the simulation.
  - A destroyed body's id stays invalid even when the library reuses its slot.
- **Shapes** (plain data, `ShapeDesc` is a `std::variant`): `SphereShape`, `BoxShape` (half extents), `CapsuleShape` (along local Y: half the cylinder's height and a radius), `ConvexHullShape` (points; at least 4, not flat), `MeshShape` (triangles, clockwise seen from the front like the renderer's; static and kinematic bodies only) and `CompoundShape` (convex parts placed in the body).
- **Moving things**: `setTransform` (a teleport), `moveKinematic`, `setLinearVelocity` / `setAngularVelocity`, `addForce` (during the next step), `addImpulse` (at once), and for spin `addTorque` and `addAngularImpulse`. Each wakes the body.
- **Queries**: `castRay(origin, translation)` gives the nearest hit with its point, outward normal and fraction; `castShape` sweeps a convex shape and gives its first hit; `overlap` lists every body a shape overlaps, sorted. A `QueryFilter` limits them to some layers, skips one body, and includes or leaves out sensors.
- **Height fields** (`HeightFieldShape`): a square grid of `sampleCount` × `sampleCount` heights (row by row along Z, each row along X), `spacingX` and `spacingZ` metres apart, starting at the body's origin. Static bodies only, at least 4 samples a side; not a query shape.
- **Joints** (`createJoint(JointDesc)`, `destroyJoint`, `contains`): `Fixed`, `Hinge`, `Slider` and `Distance` between body A and body B, or the world when B is unset, with the anchor and axis in world space where the joint is made; limits in radians (hinge) or metres. Refused: no body A, a body joined to itself, two bodies that can't move. Destroying a body destroys its joints first.
- **Characters** (`createCharacter(CharacterDesc)`, `destroyCharacter`, `moveCharacter(id, velocity, seconds)`, `characterPosition`, `setCharacterPosition`, `characterVelocity`, `characterGround`, `characterGroundVelocity`): a kinematic capsule moved by the caller's velocity, gravity included, that collides with the world, steps up and sticks to the ground on the way down (Jolt's `CharacterVirtual::ExtendedUpdate`). Its position is its feet. `characterGround` says `OnGround`, `OnSteepGround` (sliding off) or `InAir`; `characterGroundVelocity` is the speed of what it stands on, for moving platforms.
- **Errors**: bad input (a size not above 0, a flat hull, a mesh index out of range, a mesh on a dynamic body, a layer the world doesn't have, …) is refused with `ErrorCode::InvalidArgument` and a message, never an assert, and the same way for every backend (`PhysicsValidation.cpp`). Using a destroyed body with the other functions is a bug, and asserts.

### Collision layers

A world has up to 32 layers (`PhysicsWorldDesc::layerCount`), and `layerMasks[a]` has bit `b` set when layer `a` collides with layer `b`. Two layers collide only when both masks allow it. Everything collides with everything by default. Queries take a layer mask of their own.

#### Layers in a project

Games name their layers: "Ships", "Shots", "Rocks". They belong to the project, not to a scene, so every scene and prefab means the same by them.

- **Windows → Layers** lists them. Select one and untick the layers it passes through. "Default" is always there, can't be removed, and is what an entity without a layer is in. At most 32.
- **On an entity**, the `PhysicsLayer` component picks a layer by name; it goes for every collider under the entity too, unless one has its own. A rigid body is in one layer as a whole.
- **Scripts** limit their queries to some layers ([Scripting](Scripting.md#physics)).
- **Changes count from the next Play.** A scene that names a layer that has been removed says so when it starts, and the entity counts as "Default". Renaming is adding a layer and removing the old one, because scenes, prefabs and scripts hold the name.

The project file keeps them ([Packaging](Packaging.md)), with what each one ignores:

```toml
[[collisionLayers]]
name = "Shots"
ignores = ["Shots"]
```

`CollisionLayers::create()` checks the list and turns it into `layerMasks`, in order, with "Default" as layer 0. A pair named in either layer ignores each other both ways. Agents use `physics.layers`, `physics.setLayer` and `physics.removeLayer`.

### Events

After each `step()`, `contactEvents()` lists the pairs of bodies that started (`Begin`, with a point and a normal from A to B) or stopped (`End`) touching, and `sensorEvents()` the bodies that entered or left a sensor.

- **One Begin and one End per pair**, however many parts of two bodies touch (a compound, a mesh's triangles): the backend counts the touching parts and reports the pair's first and last.
- **Sorted by body id**, so every run gives the same events in the same order, though the library reports them from several threads.
- **Sleeping bodies still touch.** A box resting on a floor falls asleep after half a second, and Jolt then drops the contact, reporting it as removed. That isn't the box leaving the floor, so the pair is kept as *dormant*: when a body of the pair wakes, either the contact comes back (no new event) or, if Jolt no longer finds them in contact, the pair ends then.
- **Destroying a body** ends its touches at once; the End events come with the next step.

### Determinism

The same bodies, created in the same order and stepped with the same times, give bit-identical results on one platform, whatever the number of threads (`Physics.PhysicsWorldTest.Determinism`). Across platforms (Windows against Linux) Jolt needs its `CROSS_PLATFORM_DETERMINISTIC` mode, which costs speed and isn't on yet.

## How it works

- **The interface** is one concrete class with a private `Impl` (pimpl), defined by whichever backend is compiled. No virtual calls, and no library header in a public engine header (techstack.md §3).
- **`PhysicsLibrary`** owns Jolt's process-wide state: its allocation, trace and assert hooks (plain function pointers, set while it lives) and its type registry (`JPH::Factory`, `RegisterTypes()`). Only one may exist at a time. The composition root makes it before any world and destroys it after the last one.
- **Memory**: in Debug and RelWithDebInfo every Jolt allocation goes to the process-wide tracker under `MemTag::Physics`, including a world's scratch memory for a step (`PhysicsWorldDesc::tempMemoryBytes`, 10 MiB, taken once). `Physics.PhysicsMemoryTest.MemoryTagged` checks it all comes back. Release uses Jolt's default allocator.
- **Messages**: Jolt's trace output becomes debug lines in the log; its failed asserts are reported through ours (`MEOW2_ASSERT`'s handler), so the same break/continue/abort rules apply.
- **Layers in Jolt**: Jolt sorts bodies into *broad-phase layers* (separate bounding-box trees) and *object layers* (what collides with what). Each of our layers becomes two object layers, one for static bodies and one for moving ones (`layer * 2 + moving`), and the broad phase has two trees, static and moving. So static bodies are never tested against each other, moving ones only search the trees they can collide with, and our masks decide the rest.
- **Threads** (`JoltJobSystem`): Jolt splits a step into jobs with dependencies and waits for groups of them at *barriers*. `JoltJobSystem` (a `JPH::JobSystemWithBarrier`) takes jobs from a fixed pool, as Jolt's own thread pool does, and hands each one whose dependencies are done to our `JobSystem::run()`, so physics uses the engine's enkiTS threads instead of starting its own (techstack.md §19). A barrier's waiter runs ready jobs itself, so waiting never idles a core. `run()` returns a handle that waits for its job when destroyed, and Jolt forgets the jobs it queues, so the handles are kept until the step ends (`endStep()`); by then every job has finished. A job can be picked up twice (by our thread and by a barrier's waiter); Jolt's `Execute()` makes the second call do nothing.
- **Shapes** are built from Jolt's shape settings on the stack (`settings.Create()` keeps the shape, not the settings). A box's edges are rounded by a convex radius no larger than its smallest half extent.
- **The broad phase is rebuilt** (`OptimizeBroadPhase()`) at the next step after 256 or more bodies were added, as after a level load, not every step.
- **Steps longer than 1/60 s** are split into collision steps of at most 1/60 s, so fast bodies don't jump further between checks.
- **Building Jolt**: from its own `Jolt/Jolt.cmake`, inside a CMake function because that file sets `CMAKE_CXX_STANDARD` 17 for its scope. The target is SYSTEM, so our warnings don't apply to its headers. Jolt reads its SIMD level (AVX2, FMA, F16C) from the compiler flags `MEOW2_SIMD` already sets, so the library and the engine always agree. The debug renderer, profiler, object streams and GPU compute are off. In the Jolt source files `<Jolt/Jolt.h>` is fenced from clang-format's include sorting, because it must come before every other Jolt header.

## Adding a backend (e.g. Box3D)

1. Add the library (a submodule: needs the owner's approval) and a `MEOW2_PHYSICS_BACKEND` value in `cmake/Meow2External.cmake`.
2. Add `src/Physics/<Backend>/` with `PhysicsLibrary` and `PhysicsWorld` defined over it, and list it in `Meow2Engine/CMakeLists.txt`.
3. Use `PhysicsValidation.h` for input checks, so every backend refuses the same things.
4. Make the contract tests pass (`ctest -R "^Physics\."`) with that option. Box3D's allocator hook (`b3SetAllocator`), assert hook (`b3SetAssertFcn`) and task callbacks (`enqueueTask` / `finishTask`) map onto the same engine pieces as Jolt's.

## Why it's done this way

- **One interface, build-time selection**: games and the editor never see the library, so it can be replaced (Jolt now, Box3D possibly later) without touching them, and there are no virtual calls on the hot path. Runtime switching, as the RHI does between Vulkan and D3D12, isn't worth its cost here: nobody swaps physics engines while a game runs.
- **Jolt first** (owner decision 2026-11-26): mature, used in shipped games and in Godot, MIT, with a job interface that fits our job system and a double-precision mode for large worlds. Box3D is newer (alpha since June 2026) and fits the same interface.
- **2D separately** (owner decision 2026-11-26): a 3D world locked to a plane (Jolt's `EAllowedDOFs::Plane2D`) still pays for 3D collision and lacks 2D tools such as chain shapes and one-way platforms, so 2D games get Box2D in a `Physics2D` module (M9).
- **A virtual character, not a body** (#248): a capsule body pushed by forces tips over, bounces off steps and slides down every slope; a kinematic "virtual" character is moved by code each step and asks the world what's in the way, so walking, stepping and slopes do what a player expects. Gravity stays the caller's, as in Unity's CharacterController and Jolt's `CharacterVirtual`, so a game can have its own jump curve. It's the shared concept every library offers (PhysX's and Box3D's character movers too).
- **Joints in world space** (#248): a joint made where the bodies already are needs no second set of local frames to keep consistent, and both bodies' frames come from one point and axis. The editor's component keeps them in the entity's space, so the joint moves with the entity while editing.
- **Height maps through a callback** (#248): the scene layer shouldn't read textures itself (that's the asset manager's job, and Meow2Player will read cooked data), so it asks the app for a grid of heights, cached per texture while a scene is built.
- **Events with dormant pairs**: what code wants to know is "did these touch", not "did the library keep a contact"; libraries differ on what they report when bodies sleep, so the interface promises the physical meaning and each backend provides it.

## Tests

The contract (`Meow2Engine/tests/Physics/PhysicsWorldTests.cpp`); every backend must pass it. In a build without physics, each test checks that creating a world reports `Unsupported` and skips the rest.

| Test | What it checks |
|---|---|
| `Physics.PhysicsWorldTest.BodyFallsAndRests` | A box falls under gravity (position and speed after 0.5 s), lands and rests on a floor, falls asleep, and wakes for an impulse. |
| `Physics.PhysicsWorldTest.ShapesAndMotionTypes` | Every shape kind makes a body; static bodies stay put, kinematic ones follow `moveKinematic` with the right velocity, dynamic ones keep a set velocity; teleports; gravity. |
| `Physics.PhysicsWorldTest.LayersFilterCollisions` | A body falls through the floor of a layer it ignores, another lands; queries see only their mask's layers; layer counts are checked. |
| `Physics.PhysicsWorldTest.Queries` | Ray hits with point, normal, fraction and user data; ignored bodies; misses; a swept sphere's first hit; overlaps sorted and unique; non-convex query shapes refused. |
| `Physics.PhysicsWorldTest.ContactAndSensorEvents` | One Begin for a box landing on the floor (none when it falls asleep), a sensor's enter and leave for a ball passing through, an End when a body is destroyed, delivered once. |
| `Physics.PhysicsWorldTest.Determinism` | 64 bodies stepped for 3 s twice, on 4 threads: bit-identical positions and rotations. |
| `Physics.PhysicsWorldTest.BadInput` | Bad shapes and values refused with `InvalidArgument`, nothing half-made left; destroyed ids refused, and not reused. |
| `Physics.PhysicsMemoryTest.MemoryTagged` | Jolt's memory is counted under `MemTag::Physics` and all of it comes back (Debug and RelWithDebInfo). |
| `Physics.PhysicsWorldTest.MassOverride` | `BodyDesc::mass` replaces the mass from density, whatever the size (an impulse gives the same speed); a negative mass is refused. |
| `Physics.PhysicsWorldTest.CharacterWalksAndClimbs` | A character walks up a 25 cm step, stops a radius from a wall, comes down past the step, falls and lands when lifted; bad characters refused. |
| `Physics.PhysicsWorldTest.CharacterSlopes` | It walks up a 20° ramp and not up a 70° one. |
| `Physics.PhysicsWorldTest.Joints` | A hinged door turns within ±30° and keeps its distance from the hinge, a fixed joint holds, a rope goes taut at 2 m, a slider stops at its limit and moves only along its axis; a destroyed joint lets go; bad joints refused. |
| `Physics.PhysicsWorldTest.HeightField` | A ray finds a sloped height field at the sampled height and a box rests on it; too few samples, the wrong number of heights, a dynamic one and a query with one refused. |

The scene layer (`Meow2Engine/tests/Physics/PhysicsSceneTests.cpp`):

| Test | What it checks |
|---|---|
| `Physics.PhysicsSceneTest.StaticAndDynamic` | A static collider and a dynamic box: the box falls, lands and its `LocalTransform` follows. |
| `Physics.PhysicsSceneTest.CompoundFromChildren` | A RigidBody's children's colliders become one body (the children have none of their own), which rests on them, the children keeping their places. |
| `Physics.PhysicsSceneTest.ScaleAndOffset` | World scale and `center` size and place colliders (rays hit inside the scaled box, miss outside it, find the offset shape). |
| `Physics.PhysicsSceneTest.MeshColliders` | A ball rests on a static mesh's triangles, and a dynamic mesh (made a hull) lands on it, with no warnings. |
| `Physics.PhysicsSceneTest.KinematicFollowsTransform` | A kinematic body follows its entity and pushes a dynamic one. |
| `Physics.PhysicsWorldTest.TorqueSpinsBodies` | A torque held for a second and an angular impulse give a sphere the spin its inertia says; static bodies ignore both. |
| `Physics.CollisionLayers.ChecksAndMasks` | Names become masks that agree both ways; bad lists are refused with a reason. |
| `Physics.PhysicsSceneTest.BodiesTakeTheirLayer` | The nearest `PhysicsLayer` at or above a body counts, an unknown name is a warning; `teleport()` takes a dynamic body along. |
| `Physics.PhysicsSceneTest.ComponentsRoundTrip` | Both components survive a scene file, enums as text. |
| `Physics.PhysicsSceneTest.CharacterAndJointComponents` | Joint components hold a box to the world and another to it (a Joint without a body is a warning); a CharacterController walks 4 m/s from `setCharacterInput`, jumps once and lands, its `LocalTransform` following; both components survive a scene file, the connected entity found again by its id. |
| `Physics.PhysicsSceneTest.HeightFieldFromTexture` | `heightMapFromImage` reads the red channel into a square grid (capped); a height-field Collider is terrain of its size (rays hit at the expected heights, miss past its edge); a missing texture and a height field under a RigidBody are warnings. |

See also: techstack.md §3, §14, §19; [Memory](Memory.md), [Jobs](Jobs.md), [GameLoop](GameLoop.md).
