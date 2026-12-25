# 2D scenes

A project can have 2D scenes next to its 3D ones (M9). A 2D scene lives in the world's XY plane and is seen from the front: an orthographic camera, a background colour instead of the sky, sprites ([Sprites](Sprites.md)), and 2D physics ([Physics2D](Physics2D.md)) in Play. It's an ordinary `.m2scene` file whose Environment says `mode = "2d"`.

## Making one

- **File → New 2D scene**, or `scene.new` with `{"mode": "2d"}` over MCP. It starts with:
  - a main camera 10 m back on −Z, looking along +Z, orthographic, 10 m of the plane high;
  - an Environment with `mode = "2d"`, a dark blue `background` and an exposure of 1.
- **Any scene** becomes 2D by setting its Environment's `mode` to `2d` in Scene settings (or `scene.setSetting`), and back to 3D the same way.
- **Save** as usual: the mode and background are saved in `[settings.Environment]`. Files from before 2D scenes are 3D scenes (the setting's version 1 is migrated to 2).

## In the editor

- **The editor viewport** looks at the plane from the front, orthographic, framed on the scene when it opens:

  | Input | 2D view |
  |---|---|
  | Middle drag, right drag, or Alt + left drag | pan: the plane moves with the cursor |
  | Wheel | zoom (15 % a notch) |
  | WASD (with the right button held) | pan, a view's height a second (Shift: four) |
  | F | frame the selection (its meshes and sprites, and those under it) or the whole scene |

  The view-axis gizmo is hidden (a 2D view doesn't turn). The grid lies in the XY plane in a 2D scene (the X axis red, the Y axis green), in the 2D view and in 3D, with cells in powers of ten that follow the 2D view's zoom (#268). A 2D scene opens framed on its sprites and meshes. Back in a 3D scene the orbit is where it was.
- **The 2D button** on the toolbar (also in the View menu; `viewport.set2DView` over MCP) turns the 2D view off and on, as Unity's does. Off, the editor camera moves as in a 3D scene: Alt + left drag orbits, the right button flies with WASD, the view-axis gizmo turns it, and the gizmo moves things along Z too. That's how you see how far back each layer is, and change it. Switching keeps what the view shows: the 3D camera starts from the front, as far back as shows the same height, and switching back centres the 2D view on what the 3D camera was looking at. The scene stays 2D, and each 2D scene you open starts in the 2D view.
- **The gizmo** works in the plane in the 2D view: X and Y arrows and the XY square (move), the Z ring (turn), X, Y and the centre box (scale).
- **Clicking a sprite selects it**, as with meshes ([Editor → Selecting in the viewport](Editor.md#selecting-in-the-viewport)). See-through pixels (opacity below 0.1) aren't picked, so a click there reaches what's behind. Clicking the same spot again selects the sprite under it. A click on a tile selects its Tilemap. **The selection is outlined in orange**, as in 3D, around the sprite's whole rectangle (its real size and pivot, see-through parts included), around the filled cells of a selected Tilemap, and around the sprites under a selected parent.
- **The game viewport** shows the main camera: orthographic for a new 2D scene. Its `orthographicHeight` is how much of the plane it shows.

## Depth and parallax

Every sprite has a depth: its entity's Z (+Z is farther from the default camera). What's drawn on top is decided by the sorting layer, then the order, then the distance along the camera's view. So Z only decides between sprites with the same layer and order, as in Unity's 2D renderer.

- **With an orthographic camera** (the default), depth changes nothing on screen except that order: a layer 10 m back looks the same size and moves with the camera like one at 0. The camera's own Z only has to keep the scene in front of its near plane.
- **With a perspective camera** (set the main camera's `projection` to `perspective` in the Inspector), depth gives **parallax** for free. Layers farther back look smaller and move more slowly as the camera moves sideways, as in a side-scroller's distant hills. Put the backgrounds at Z = 10, 20, 40, scale them up to fill the view (a layer at distance d from the camera needs d / d₀ times the size it would have at d₀), and keep the playing field at Z = 0, where physics runs. The `Parallax2D` test scene shows it.
- **With `Parallax2D`** (any camera, orthographic included): give a background's root entity a `Parallax2D`, and its sprites and tilemaps, with everything under it, move at their own speed as the camera moves. It's how most 2D games do it, and it needs no scaling for depth.

  | Field | Meaning |
  |---|---|
  | `factorX`, `factorY` | How much the layer moves with the world: 1 like the world (no parallax), 0 with the camera (a sky that never moves on screen), 0.2 a far mountain range, 0.6 near hills, above 1 a foreground that rushes past. |
  | `cameraX`, `cameraY` | Where the camera is when the layer lines up as placed. Set them to the camera's start, and the level looks in the editor as it will when the game begins. |
  | `repeatWidth`, `repeatHeight` | Above 0, the layer is drawn again every that many world units across (or up), as far as the camera can see: one strip of clouds or hills never runs out. Make it the strip's width for a seamless loop. |

  A layer is drawn at its place plus `(camera − (cameraX, cameraY)) × (1 − factor)`. The **game viewport** and Meow2Renderer apply it; the **editor viewport** shows layers where they were placed, so you can select, move and paint them. The nearest `Parallax2D` above a sprite wins (layers don't stack), only X and Y move, and the drawing order is unchanged: keep backgrounds on low sorting layers. It's only drawing: colliders in a layer don't move with it, so keep physics out of parallax layers. The `ParallaxLayers2D` test scene shows a sky, mountains, hills, the level and a foreground.
- **Camera depth:** with a perspective camera, its distance from the plane and its field of view set how much of the plane at Z = 0 it shows: 2 d tan(fov / 2) high at distance d. A camera 10 m back with a 60° field of view shows about 11.5 m.
- **Rendering:** the background colour is drawn instead of the sky, as chosen: the exposure only multiplies light. 3D meshes in a 2D scene are still drawn (lit by the sun); sprites draw over them in their own order.
- **Lighting:** sprites and tilemaps that are `lit` are drawn by the scene's lights and ambient light, with shadows from colliders ([2D lighting](Lights2D.md)).
- **Physics:** `RigidBody2D` and `Collider2D` components, joints and characters (below) are built into a Box2D world when Play starts and stepped with the 3D one; Stop puts the scene back. The selection's Collider2D shapes are drawn as green outlines.

## 2D physics components

| Component | Fields |
|---|---|
| `RigidBody2D` | `motion` (static, kinematic, dynamic), `mass` (0: from area × density), `linearDamping`, `angularDamping`, `gravityScale`, `fixedRotation` (platformer characters), `continuous` (bullets), `allowSleep` |
| `Collider2D` | `shape` (box, circle, capsule, polygon, chain, tilemap), `points` (x, y pairs for a polygon or a chain), `loop` (a chain that closes), `offsetX`, `offsetY`, `width`, `height`, `radius`, `density` (kg/m²), `friction`, `restitution`, `sensor`, `oneWay` (a platform you land on from above and pass through from below) |

They follow Unity's rules, as the 3D ones do ([Physics → In scenes](Physics.md#in-scenes-rigidbody-and-collider)):
- A Collider2D without a RigidBody2D on its entity or an ancestor is static scenery.
- A RigidBody2D's body is its own Collider2D and its descendants' as one compound, so a level piece can be one collider with tile sprites as children.
- The entity's world scale sizes the shapes (a circle by the larger of X and Y).

**Polygons** are convex, up to 8 points (their convex hull is used). **Chains** are lines of segments for ground and walls, solid on their left: draw ground left to right and its top is solid. A mirrored entity reverses the points so the same side stays solid. **Tilemap** colliders outline the entity's Tilemap's cells ([Tilemaps](Tilemaps.md#collision)). Chains and tilemaps are static scenery only: under a RigidBody2D they're refused with a warning. `Collider2D` is at version 2. A version-1 file reads unchanged, and an older build reading a newer file sees the new shapes as boxes.

`PhysicsScene2D` does the work: an entity's position is its world X and Y, its angle the direction its X axis points. Each step, kinematic bodies go where their entities are, the world steps, and awake dynamic bodies write their position and angle back to their entities' LocalTransform. Their Z and scale are kept, and the rotation becomes a turn about Z.

### Joints and characters

| Component | Fields |
|---|---|
| `Joint2D` | `type` (fixed, hinge, slider, distance), `connected` (the other entity; none: the world), `anchorX`, `anchorY` (where it holds, in the entity's local units), `axisAngle` (a slider's direction, degrees from the entity's +X), `limited`, `minLimit`, `maxLimit` (a hinge's in degrees, −180 to 0 and 0 to 180; a slider's and a distance's in metres), `connectedAnchorX`, `connectedAnchorY` (a distance's point on the other entity, or in the world), `collideConnected` |
| `CharacterController2D` | `height`, `radius` (metres), `maxSlope` (degrees), `stepHeight`, `moveSpeed` (m/s), `jumpSpeed` (m/s; 7 is about 2.5 m high), `playerInput` |

- **A Joint2D** holds the body that moves its entity (its own RigidBody2D or static Collider2D, or its RigidBody2D owner's) to the connected entity's, or to the world. At Play its anchors and axis are turned into world space as things stand then. A distance joint with `maxLimit` 0 is a rod as long as its two points are apart at Play; with a range it's a rope. A joint whose entity or connected entity has no 2D body is skipped with a warning. Joints are made after the bodies, in EntityId order.
- **A CharacterController2D** makes its entity a walking character (Physics2D's [Characters](Physics2D.md#characters)): an upright capsule standing on the entity's origin, its own shape, so it needs no RigidBody2D or Collider2D. Each step it walks at `moveSpeed` times its input, falls with the world's gravity, rides what it stands on, jumps at `jumpSpeed` from the ground, and writes its feet's position back (Z, angle and scale kept). Code drives it with `PhysicsScene2D::setCharacterInput(entity, move, jump)`, scripts with `entity:walk(x)` and `entity:jump()` ([Scripting](Scripting.md)); in the editor's Play, characters with `playerInput` walk with A and D (or the arrow keys) and jump with Space.
- **Selected**, a character shows its capsule and a joint shows its anchor (a cross), a slider's axis, and a line to the connected entity or the distance joint's other point.

## Test scenes

The local test project (`F:/Meow2/TestProject`, `Scenes/2D/`) has a scene for each part, built over MCP from generated art in `Assets/Sprites/`:

| Scene | Shows |
|---|---|
| `Sprites2D` | nearest against linear filtering, flipped, tinted and half-transparent sprites, the eight regions of a tile atlas, sorting by layer and order, a turned sprite pivoted at its feet, a background on layer −10 |
| `Animation2D` | a 4 × 2 sprite sheet at three speeds, coins spinning, stopped and played once, frames 2–4 of a sheet flipped. The smallest ball shows a sliver of the frame above it: a mipmapped atlas without padding between frames bleeds at small sizes |
| `NineSlice2D` | one 48-pixel panel 9-sliced to five sizes (two small enough for the borders to shrink), and stretched for comparison |
| `Platformer2D` | tiled ground, a brick wall, one-way wooden platforms, a stone ramp, crates, bouncing balls, spinning coins (sensors) and the pixel hero (a capsule with fixed rotation); press Play |
| `Tilemap2D` | one 24 × 12 Tilemap with its tilemap collider: walls, grass, a stone shelf, a stepped pyramid, a block with a hole (its own outline; a ball sits inside), two ice cells touching only at a corner (separate outlines); crates, balls and the hero to drop on it. Play builds 6 outlines and 11 bodies |
| `Character2D` | Platformer2D with the hero as a `CharacterController2D` (A, D and Space in Play), a crate swinging on a rope from the sky, one hinged at its corner, and two crates welded together |
| `Lighting2D` | a dark brick room lit by three torches, glowing crystals and a moonbeam: shadows from the tilemap, the hero and a crate, normal maps, emission and bloom ([2D lighting](Lights2D.md)) |
| `ParallaxLayers2D` | an orthographic camera over a level, behind it a sky that stays still (factor 0), mountains (0.2) and hills (0.5) repeating across, and a foreground (1.5) in front; the game viewport scrolls them at their speeds, the editor viewport shows them as placed |

## How it works

- **The mode is a field of the Environment setting**, not a setting of its own: scene files, Scene settings, the reader's migrations and `scene.setSetting` handle it with no new code. The Environment was already "how the scene is lit and seen", and settings were written for one table.
- **`Scene::is2D(scene)`** is what everything asks. The editor's `ViewportController` sets the camera's 2D view and the gizmo's planar mode from it each frame. `GameRenderer` and Meow2Renderer turn the sky pass off and clear to the background (`GpuScene::setSkyPass(false)`).
- **The 2D camera** is a separate state in `EditorCamera`: a centre and a height. It stands 100 m back on −Z, with a far plane at 10 km. A pan converts pixels to world units by the view's height over the viewport's, so the plane follows the cursor exactly.

## Not yet

- **Live2D-style animation** (our own, owner decisions 2026-11-29 and 2026-12-05): moved to M14, with the rest of animation.

## Tests

| Test | What it checks |
|---|---|
| `Physics2D.PhysicsScene2DTest.BodyFallsOntoGround` | A RigidBody2D falls onto a static Collider2D, its LocalTransform follows, its Z is kept; one without a collider is skipped with a warning. |
| `Physics2D.PhysicsScene2DTest.ShapesChildrenAndRotation` | Scale sizes shapes; children's colliders join the body; a wheel rolls down a turned slope and its entity turns. |
| `Physics2D.PhysicsScene2DTest.KinematicAndOneWay` | A kinematic body follows its entity and pushes a crate; a one-way collider lets a body jump up through it. |
| `Physics2D.PhysicsScene2DTest.TilemapPolygonAndChain` | A box rests on a tilemap collider; a polygon lands on a chain; a chain under a RigidBody2D is refused. |
| `Physics2D.PhysicsScene2DTest.ComponentsRoundTrip` | Both components through a scene file. |
| `Physics2D.PhysicsScene2DTest.BuildsJointsFromComponents` | A lamp swings on a rod from a static beam; a sign hangs from the world at its hinge's limit; joints without a body, or connected to an entity without one, are skipped with warnings. |
| `Physics2D.PhysicsScene2DTest.CharacterControllerWalksAndJumps` | A CharacterController2D falls onto a static Collider2D, walks at its speed, jumps 2.5 m and lands; its entity follows its feet and keeps its Z. |
| `Physics2D.PhysicsScene2DTest.JointAndCharacterComponentsRoundTrip` | Joint2D (the connected entity by its id) and CharacterController2D through a scene file. |
| `Editor.EditorCameraTest.TwoDView` | The front view, orthographic; a drag pans exactly with the cursor; the wheel zooms; no turning; back to 3D. |
| `Editor.GizmoTest.PlanarShowsOnlyThePlane` | Only the XY handles are drawn and can be grabbed. |
| `Editor.PlayModeTest.TwoDSceneAndPhysics` | `scene.new` 2D: a 2D Environment and an orthographic camera; 2D bodies fall in Play; Stop restores. |
| `Editor.PlayModeTest.KeysDriveA2DCharacter` | In Play, D walks a `playerInput` CharacterController2D right and Space jumps it; selected, it shows its capsule in the plane; Stop puts it back. |
| `Assets.SceneFileTest.TwoDSceneSetting` | Mode and background round-trip; a version-1 file is a 3D scene. |
