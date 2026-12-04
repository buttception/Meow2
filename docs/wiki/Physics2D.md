# Physics 2D

2D rigid bodies for 2D games (M9): `Meow2::Physics2D::PhysicsWorld2D`, on [Box2D](https://box2d.org) v3.2 behind the engine's own interface. It's the 2D twin of [Physics](Physics.md): the same rules for bodies, layers, queries and events, in the XY plane, with what 2D games need that a 3D world locked to a plane doesn't have: chain shapes for terrain and one-way platforms.

The scene components (`RigidBody2D`, `Collider2D`) and Play in the editor are on [2D scenes](Scenes2D.md#2d-physics-components); this page is the engine API.

## Using it

```cpp
// Composition root: the library's process-wide state first, then a world (both owned here).
Meow2::Physics2D::PhysicsLibrary2D physics2D{engineLog};
auto world = *Meow2::Physics2D::PhysicsWorld2D::create({.library = physics2D, .jobs = jobs, .log = engineLog}, {});

using namespace Meow2::Physics2D;
// Ground drawn left to right: its top is solid.
const BodyId ground = *world->createBody(
    {.shape = ChainShape{{{-20.0F, 0.0F}, {-5.0F, 0.0F}, {5.0F, 1.0F}, {20.0F, 1.0F}}}, .motion = MotionType::Static});
// A platform you can jump up through.
const BodyId ledge = *world->createBody({.shape = BoxShape{{2.0F, 0.1F}}, .position = {8.0F, 3.0F},
                                         .motion = MotionType::Static, .oneWay = true});
const BodyId player = *world->createBody({.shape = CapsuleShape{0.4F, 0.3F}, .position = {0.0F, 2.0F},
                                          .fixedRotation = true, .userData = entityBits});

// In fixedUpdate (techstack.md §23):
world->addImpulse(player, {0.0F, 5.0F * world->mass(player)}); // a jump: +5 m/s
world->step(1.0F / 60.0F);
const Meow2::Math::Vec2 where = world->position(player);
for (const ContactEvent& event : world->contactEvents()) { /* landed, … */ }
```

| Build option | Values | |
|---|---|---|
| `MEOW2_PHYSICS2D_BACKEND` | `Box2D` (default), `None` | `None` builds the engine without 2D physics: `PhysicsWorld2D::create()` returns `ErrorCode::Unsupported`, and `Physics2D::physicsAvailable()` is false. Independent of `MEOW2_PHYSICS_BACKEND`: a game may have 2D, 3D, both or neither. |

## The API

- **The plane**: the world's XY plane, +X right and +Y up, as the engine's camera sees it looking along +Z. Angles are radians, counter-clockwise (+π/2 turns +X onto +Y). Positions are `Math::Vec2`.
- **Units**: metres, kilograms, seconds. Box2D is tuned for moving things of 0.1 to 10 m, so a pixel-art game uses a pixels-per-metre scale (say 32 or 64) rather than pixels as units. Density is kg/m² (a 2D body has an area).
- **Bodies** (`createBody(BodyDesc)`, `destroyBody`, `contains`): a shape, a position and angle, a `MotionType` (`Static`, `Kinematic`, `Dynamic`, as in 3D), a collision layer, friction, restitution, density or a `mass`, damping, a gravity scale, `fixedRotation` (never turns: platformer characters), `sensor`, `oneWay`, `allowSleep`, `continuous` (a "bullet" that doesn't tunnel through other moving bodies; nothing tunnels through static ones anyway), starting velocities and `userData`.
- **Shapes** (plain data, `ShapeDesc` is a `std::variant`):
  - `CircleShape`, `BoxShape` (half extents), `CapsuleShape` (along local Y: half the straight part and a radius), `PolygonShape` (the hull of 3 to 8 points, optionally rounded);
  - `SegmentShape` (a line, static and kinematic bodies only);
  - `ChainShape` (terrain: a line of segments, open or a `loop`, static bodies only; see below);
  - `CompoundShape` (circles, boxes, capsules and polygons placed in one body).
- **Moving things**: `setTransform` (a teleport), `moveKinematic` (reach a target over the next step, pushing what's in the way), `setLinearVelocity` / `setAngularVelocity`, `addForce` and `addTorque` (during the next step), `addImpulse` (at once: a jump). Each wakes the body. `mass()` gives a dynamic body's mass.
- **Queries**: `castRay` (the nearest hit: point, outward normal, fraction, user data), `castShape` (sweeps a circle, box, capsule or polygon and gives its first hit), `overlap` (every body a shape overlaps, sorted). A `QueryFilter` limits them to some layers, skips one body, and includes or leaves out sensors. A ray that starts inside a shape doesn't hit it.
- **Errors**: bad input (a size not above 0, a polygon of 2 or 9 points or all on a line, a chain with points closer than 1 cm, a segment on a dynamic body, a layer the world doesn't have, a one-way platform without a direction, …) is refused with `ErrorCode::InvalidArgument` and a message, never an assert, the same way for every backend (`PhysicsValidation2D.cpp`). A full world (`maxBodies`) gives `OutOfMemory`. Using a destroyed body with the other functions is a bug, and asserts.

### Chains: terrain

A `ChainShape` is a line of segments that bodies slide along smoothly: a box sliding across two boxes laid side by side catches on the seam between them ("ghost collisions"); across a chain it doesn't, because each segment knows its neighbours.

- **One-sided**: each segment is solid from its *left*, walking from one point to the next. Ground listed left to right has a solid top, and a body that ends up below it (thrown up from underneath) passes through instead of snagging. A closed loop drawn clockwise keeps bodies out (a floating island); counter-clockwise keeps them in (a cave).
- An open chain's ends carry on in a straight line as far as smoothing goes; at least 2 points (3 for a loop).

### One-way platforms

`BodyDesc::oneWay` makes a body a platform that holds others up only from one side, `oneWayUp` in its own space (+Y by default, so it turns with the body). A contact holds while its normal, from the platform towards the other body, is within 60° of up; otherwise it's dropped, so a body jumps up through it from below, walks into it from the side, and lands on it coming down. Turn `oneWayUp` to (0, −1) for a ceiling you can drop through.

This is done in Box2D's pre-solve callback, which runs on worker threads during a step: it reads only what doesn't change during one (our body record through the shape's user data, and the platform's rotation).

### Collision layers and events

Exactly as in 3D ([Physics → Collision layers](Physics.md#collision-layers), [Events](Physics.md#events)): up to 32 layers whose masks must agree both ways; one Begin and one End per pair of bodies after each step, however many shapes of theirs touch, sorted by body id; sensors report bodies going in and out; destroying a body ends its touches with the next step. Box2D keeps contacts while bodies sleep, so no "dormant" bookkeeping is needed here.

### Determinism

Box2D is cross-platform deterministic: the same bodies, created in the same order and stepped with the same times, give bit-identical results whatever the number of threads, and on Windows and Linux alike (`Physics2D.PhysicsWorld2DTest.Determinism` compares 4 threads with 1). That's why angles go through Box2D's own sine, cosine and atan2: an angle reads back within about 0.001 rad of what was set, but the same on every machine, which replays and lockstep multiplayer need.


### Joints

`createJoint(JointDesc)` holds body A to body B, or to the world when B is unset; `destroyJoint` and `contains` as for bodies, and destroying a body destroys its joints. At least one of the two must be dynamic. Anchors and the axis are in world space as the bodies stand when the joint is made; from then on they move with the bodies.

| `JointType` | Holds | Limits |
|---|---|---|
| `Fixed` | the two together, as they are | — |
| `Hinge` | them at `anchor`, free to turn | `minLimit` ≤ 0 ≤ `maxLimit`, radians, how far A turns from where it was |
| `Slider` | A moving only along `axis` through `anchor`, not turning | `minLimit` ≤ 0 ≤ `maxLimit`, metres, how far A moves along the axis |
| `Distance` | `anchor` on A and `anchorB` on B (or in the world) between `minLimit` and `maxLimit` apart | equal: a rod; a range: a rope, free in between |

Bad joints (no body, two bodies that aren't dynamic, a hinge limit outside ±π, a slider whose limits don't include 0, a distance whose maximum isn't above 0) are refused with `InvalidArgument`, like bodies.

### Characters

`createCharacter(CharacterDesc)` makes a walking character: an upright capsule (`height`, `radius`) whose `position` is its feet, moved by code rather than by the simulation, for platformer heroes and enemies.

```cpp
const CharacterId hero = *world->createCharacter({.position = {0.0F, 1.0F}, .maxSlope = 0.87F, .stepHeight = 0.25F});
// Each fixed step, after world->step(): the caller decides the velocity, gravity included (fall is kept between steps).
if (world->characterGround(hero) == GroundState::OnGround) { fall = jump ? 7.0F : 0.0F; }
else { fall += world->gravity().y * dt; }
world->moveCharacter(hero, {walk + world->characterGroundVelocity(hero).x, fall}, dt);
const Meow2::Math::Vec2 feet = world->characterPosition(hero);
```

- **`moveCharacter(id, velocity, seconds)`** moves it as far as it can go: it slides along walls and floors, climbs steps up to `stepHeight`, walks up ground up to `maxSlope` (radians from level) and not steeper, keeps its feet on the ground going down slopes and steps, lands on one-way platforms from above and passes up through them, and walks through sensors.
- **`characterGround`** says what it stands on: `OnGround`, `OnSteepGround` (it slides off) or `InAir`. Moving up faster than the ground (a jump) counts as `InAir`. **`characterGroundVelocity`** is how fast that ground moves at its feet, so it can ride a moving platform; `characterVelocity` is how fast it really moved.
- It isn't a body: bodies don't push it, and queries don't see it. It nudges dynamic bodies it walks into, as if it weighed `mass`.
- `setCharacterPosition` teleports it. A radius under 2 cm, a height not above twice the radius, a slope outside 0 to π/2, a negative step or a mass not above 0 is refused.

## How it works

- **The interface** is one concrete class with a private `Impl` (pimpl), defined by the compiled backend: `src/Physics2D/Box2D/` or `src/Physics2D/None/`. No virtual calls, no Box2D header in a public engine header (techstack.md §3).
- **`PhysicsLibrary2D`** owns Box2D's process-wide hooks: its allocator (`b2SetAllocator`, so in Debug and RelWithDebInfo every allocation is counted under `MemTag::Physics`), its assert hook (reported through `MEOW2_ASSERT`'s handler) and its log hook (warnings in our log). Only one may exist at a time. Box2D refuses null assert and log hooks, so those stay set after it's gone; without a logger they drop their lines.
- **Threads**: Box2D splits a step into tasks and hands each to `enqueueTask`, which runs it with `JobSystem::run()`; `finishTask` waits with `JobSystem::wait()`, which runs other jobs meanwhile. The `Job` handles live in a fixed array of Box2D's maximum task count (256) for the step, so the pointers Box2D keeps stay valid, and are emptied after it. Box2D's solver doesn't depend on tasks running at the same time (its calling thread can do all the work), so any scheduling is safe. Workers: the job system's threads, up to Box2D's 32.
- **Ids**: Box2D's body ids (an index, a world and a generation, 64 bits together) are our `BodyId`s. Our own record per body (user data, one-way settings, its shapes) is the authority for `contains()`, so an id from nowhere is never handed to Box2D.
- **Events**: Box2D reports pairs of shapes (a chain is one shape per segment); a map from shape to body and a count per pair of bodies turn them into one Begin and one End per pair. Begins are applied before Ends, so a pair whose touching shapes change within a step keeps touching. A Begin's point and normal come from the contact's manifold, turned so the normal points from the smaller id to the larger.
- **Layers** become Box2D filters: one category bit per layer, and a mask of the layers it collides with both ways. Queries use a filter that sees every category and keeps the query's mask.
- **Chains** go to Box2D with their points reversed (Box2D's are solid on the right), and with ghost points straight on from each end of an open chain.
- **Masses**: a chosen `mass` keeps the shapes' distribution and scales the rotational inertia with it.
- **Building Box2D**: a C17 library, built from its sources without its CMake project (install rules, samples and a Tracy it would fetch), outside our warnings, as `meow2_box2d`. Its SIMD follows `MEOW2_SIMD`; its 8-wide contact solver needs `/arch:AVX2` on MSVC and is chosen at runtime only on a CPU with AVX2. Asserts in Debug and RelWithDebInfo.
- **Joints** are Box2D's weld, revolute, prismatic and distance joints. Both frames start lined up in world space (a slider's turned onto its axis), so a hinge's angle and a slider's position start at 0. Box2D measures its body B against its body A and ours measures A against B, so they go in the other way round. The world is a static body made on first use. A distance range is Box2D's spring with no stiffness plus its limits.
- **Characters** use Box2D's mover functions, as Erin Catto's geometric mover sample does: collect the planes of what the capsule touches (`b2World_CollideMover`), find the move nearest the wanted one that leaves them all (`b2SolvePlanes`), sweep the capsule along it (`b2World_CastMover`), five times over. Around that:
  - **Steep ground** gets an extra vertical plane, so walking can't climb it while sliding down it still works.
  - **Corners**: a round end resting on a corner gets a slanted normal whatever is beyond it. A corner no higher than a step counts as the ground it's the edge of, read by a short ray just inside it, so the capsule rolls over low steps and stands on ledges. Higher steps are climbed by trying the move again from `stepHeight` up and keeping it if it lands on ground and gets further.
  - **The ground** is found by the same plane collection a little below the feet. Standing, the feet are put down exactly on it, since sweeps stop short by a varying gap. Walking off a slope or a step, it follows the ground down by up to `stepHeight`.
  - **What the sweep ignores**: shapes carry the mask of their layer twice, the second copy in the upper 32 bits, and only shapes that block characters (not sensors, not one-way platforms) get it. The sweep uses a category in the upper bits. One-way platforms are swept separately and stop the capsule only coming down onto their up side.
  - **Nudges** are impulses through the other body's centre, by the speed the character was faster than it, so a crate pushed along ends up at the character's speed.

## Why it's done this way

- **A 2D library, not a 3D one on a plane** (owner decision 2026-11-26): 2D collision is simpler and roughly 2–4× cheaper per contact, and 2D games want chain shapes, one-way platforms and 2D queries, which a 3D world locked to a plane doesn't have.
- **Box2D**: the reference 2D physics engine (Erin Catto, MIT), used in countless shipped games; v3 is multithreaded through a task interface that maps onto our job system, SIMD-accelerated, and cross-platform deterministic.
- **Its own module** (`Physics2D`), not more shapes in `Physics`: 2D and 3D bodies never collide with each other, their types differ (`Vec2` and an angle against `Vec3` and a quaternion), and either can be built without the other.
- **The same rules as 3D**: one Begin and End per pair, sorted events, refused input instead of asserts, a `None` backend, contract tests. Code that handles 3D events reads 2D ones the same way.
- **Chains solid on the left**: level designers draw ground left to right; Box2D's own convention (solid on the right, counter-clockwise loops) would make that ground solid only from below.
- **Alternatives considered**: Box3D or Jolt locked to a plane (3D cost, no 2D tools), Chipmunk2D (single-threaded and much less actively maintained), our own (years of work for a solved problem).
- **A kinematic character, not a body** (as in 3D): a rigid body bounces, slides on slopes, is shoved by everything and has to be fought with forces, while a platformer wants exact, predictable moves. The caller owns gravity and jumps, as with Jolt's `CharacterVirtual`, so a game can give its hero any jump curve.
- **Box2D's mover functions** rather than our own sweeps: they handle many touching shapes at once and chain shapes' seams. Box2D's sample keeps the capsule floating on a "pogo" spring; we keep it standing on the ground and climb steps explicitly instead, so its feet are where the entity's origin is and the 3D and 2D characters behave alike.
- **Joints in world space at creation**, as in 3D: placing a hinge where it should be in the level is easier than working out each body's local frame.

## Tests

The contract (`Meow2Engine/tests/Physics2D/PhysicsWorld2DTests.cpp`); every backend must pass it. In a build without 2D physics each test checks that creating a world reports `Unsupported` and skips the rest.

| Test | What it checks |
|---|---|
| `Physics2D.PhysicsWorld2DTest.BodyFallsAndRests` | A box falls under gravity (position and speed after 0.5 s), rests on the ground and falls asleep; user data and mass. |
| `Physics2D.PhysicsWorld2DTest.ShapesAndMotionTypes` | Circles, boxes, capsules, polygons and compounds come to rest at the right height on a chain; a box on a segment ledge; segments and chains only where they're allowed. |
| `Physics2D.PhysicsWorld2DTest.ChainsAreOneSided` | A ball thrown up from below passes through a chain and lands on top of it. |
| `Physics2D.PhysicsWorld2DTest.OneWayPlatforms` | A box jumps up through a one-way platform and stands on it; a ball flies through it from the side; one turned upside down lets a ball fall through. |
| `Physics2D.PhysicsWorld2DTest.LayersFilterCollisions` | A body falls through the ground of a layer whose mask doesn't allow it both ways; layer counts are checked. |
| `Physics2D.PhysicsWorld2DTest.Queries` | Ray hits with point, normal, fraction and user data; sensors, ignored bodies and layer masks; a swept circle's first hit; a turned box's overlaps sorted and unique; non-convex query shapes refused. |
| `Physics2D.PhysicsWorld2DTest.ContactAndSensorEvents` | One Begin for a two-footed compound landing, normals and points; a sensor's enter and leave; no End while asleep; an End when a body is destroyed, delivered once. |
| `Physics2D.PhysicsWorld2DTest.MotionControl` | A kinematic body reaches its target and pushes a box; a chosen mass whatever the size; forces last one step; torque spins counter-clockwise; fixed rotation; teleports, velocities and gravity. |
| `Physics2D.PhysicsWorld2DTest.Determinism` | 200 bodies stepped for 3 s: bit-identical twice on 4 threads, and the same on 1 thread. |
| `Physics2D.PhysicsWorld2DTest.BadInput` | Bad shapes, densities, positions and one-way directions refused, with nothing half-made left; bad world descriptions; destroyed and made-up ids; a full world. |
| `Physics2D.PhysicsWorld2DTest.FixedJointHoldsBodiesTogether` | A box fixed to the world and a second welded to it: neither falls. |
| `Physics2D.PhysicsWorld2DTest.HingeJointSwingsWithinLimits` | A pendulum keeps its distance to the pivot as it swings; a limited door stops at its limit. |
| `Physics2D.PhysicsWorld2DTest.SliderJointMovesAlongItsAxis` | A body on a slider stays on its axis under gravity, doesn't turn, and stops at its upper limit. |
| `Physics2D.PhysicsWorld2DTest.DistanceJointKeepsItsRange` | A load on a rope falls freely until it's taut; a rod keeps its length. |
| `Physics2D.PhysicsWorld2DTest.JointsRefuseBadInputAndGoWithTheirBodies` | Bad joints refused; destroying a body destroys its joints; a destroyed joint frees its body. |
| `Physics2D.PhysicsWorld2DTest.CharacterFallsStandsWalksAndJumps` | A character falls and stands, walks, jumps and lands, stops at a wall, nudges a crate and rides a moving platform. |
| `Physics2D.PhysicsWorld2DTest.CharacterStopsAtSteepSlopesAndClimbsSteps` | Up a 30° ramp and back down keeping to the ground; stopped by 60° and sliding off it; up a 0.2 m step, stopped by a 0.5 m one. |
| `Physics2D.PhysicsWorld2DTest.CharacterLandsOnOneWayPlatforms` | Up through a one-way platform and onto its top, off its end, and on through a sensor. |
| `Physics2D.PhysicsWorld2DTest.CharacterRefusesBadInput` | Bad character descriptions refused; unknown ids ignored. |
| `Physics2D.PhysicsMemory2DTest.MemoryTagged` | Box2D's memory is counted under `MemTag::Physics` and all of it given back. |

Run them with `ctest --preset windows-msvc-debug -R "^Physics2D\."`.
