# Tilemaps

A `Tilemap` draws a grid of tiles from one tileset texture: a whole level's ground, walls and platforms in one component. It's drawn by the sprite pass ([Sprites](Sprites.md)), and a `Collider2D` with the `tilemap` shape turns its solid cells into collision outlines ([2D scenes](Scenes2D.md#2d-physics-components)).

## Using it

Add a `Tilemap` to an entity in a 2D scene, pick its `tileset`, and set its cells with the `tilemap.*` commands (below) or its `tiles` field.

| Field | Meaning |
|---|---|
| `tileset` | The texture the tiles are cut from |
| `tileWidth`, `tileHeight` | One tile's size in the tileset, in pixels (16 × 16 by default) |
| `spacing` | Pixels between tiles in the tileset (0 for a tightly packed sheet) |
| `width`, `height` | The map's size in cells (16 × 9 by default) |
| `cellSize` | One cell's size in world units (1) |
| `tiles` | The cells, row by row from the top, left to right: a tile number, or −1 for an empty cell. A shorter list leaves the rest empty |
| `color` | A tint for every tile |
| `sortingLayer`, `order` | Where the map sorts among sprites, as on a SpriteRenderer |
| `filter` | `nearest` (default, for pixel art) or `linear` |

- **Tiles are numbered** across the tileset left to right, top to bottom, from 0, stepping by the tile size plus the spacing. A number past the last tile draws nothing.
- **The map's top-left corner is at the entity**, and rows go down: cell (column `c`, row `r`) covers x from `c` to `c + 1` and y from `−r − 1` to `−r`, times `cellSize`, in the entity's space. So moving, turning or scaling the entity moves the whole map.

### Commands

| Command | Does |
|---|---|
| `tilemap.setTiles` | Sets cells: `{"id", "tiles": [{"column", "row", "tile"}, …]}`, tile −1 to empty one |
| `tilemap.fill` | Fills a rectangle with one tile: `{"id", "column", "row", "width", "height", "tile"}` |
| `tilemap.resize` | Changes the size in cells, keeping every tile in its cell (columns and rows added or cut at the right and bottom) |
| `tilemap.get` | Query: `{"width", "height", "rows": [[…], …]}`, one array per row from the top |

Each change is one undo step. A cell outside the map is refused, and so is a rectangle that runs off it. The Inspector edits `tiles` as text (numbers separated by spaces or commas) on small maps, and shows the count on large ones.

### Collision

Give the entity a `Collider2D` with `shape = "tilemap"`. Every non-empty cell is solid. `PhysicsScene2D` traces the outlines of the solid cells (`tileOutlines()`) and makes each one a closed chain, one static body per outline:

- Neighbouring cells merge: a row of tiles is one rectangle, not a box per tile, so bodies slide along it without catching on the seams between tiles.
- Straight runs are one edge (corners in a line are dropped).
- A hole inside solid cells gets its own outline, so things can sit inside it.
- Cells that touch only at a corner are separate outlines.

The collider's `offsetX` and `offsetY` and the entity's scale apply as for any other collider. A tilemap collider is static scenery: under a RigidBody2D it's refused with a warning.

## How it works

- **Drawing:** `gatherSprites()` also walks every entity with a `Tilemap`. `buildTilemapQuads()` makes one `SpriteQuad` per non-empty cell, with that tile's texture coordinates, so tiles sort, blend and depth-test exactly like sprites and go out in the same instanced draw.
- **Collision:** the engine's `PhysicsScene2D` doesn't know about the renderer's `Tilemap`. The app passes a `tilesOf` callback in `PhysicsScene2DDeps` that turns an entity's map into a `TileGrid` (which cells are solid); the editor's is `tileGridOf()`. Height fields get their heights the same way in 3D.
- **Outlines:** each solid cell contributes the edges it shares with an empty cell (or the map's border), directed so solid is on their left, the side a chain treats as solid. The edges are then followed corner to corner into loops; where two loops meet at a corner, the sharpest right turn is taken, so the loops stay apart.
- **The `tiles` field** is an `IntList` (`std::vector<std::int32_t>`), one of the two list field types added with tilemaps (the other, `FloatList`, holds a polygon's or chain's points). Scene files write long lists of whole numbers as integers, 32 to a line ([Scene files](SceneFiles.md#components-describe-their-fields-once)).

## Why it's done this way

- **One component for the whole map**, not an entity per tile. A level has thousands of tiles; entities would cost a transform, an ID and a line in the scene file each. Unity and Godot do the same.
- **Through the sprite pass.** Tiles are sprites in a grid: the same texture coordinates, sorting, blending and tint. A separate pass would duplicate all of it. A tilemap's quads could later live in a persistent buffer, uploaded once ("static and dynamic sprites" in the M9 performance list).
- **Outlines, not a box per cell.** Boxes side by side catch moving bodies on their inner corners (the "ghost collision" problem). Chains along the outline have no inner corners and use far fewer shapes. Box2D's chain shapes are made for this.
- **The tile data in the scene file**, not a separate asset: one file per scene stays true, and the integer list is wrapped at a fixed count, so changing one cell changes one line and git merges edits to different parts of the map. Large maps may move to their own file later.
- **A callback for the grid** keeps the physics module free of renderer types, so the engine can still be built without either.

## Not yet

- **Painting tiles** in the viewport with a palette and a paint tool, the next PR.
- Per-tile collision shapes (slopes, half tiles) and tiles that aren't solid; today every non-empty cell is a full square.
- Animated tiles, autotiling (rule tiles), and several layers in one component (use several entities for now).

## Tests

| Test | What it checks |
|---|---|
| `Renderer.Sprites.TilemapQuads` | One quad per non-empty cell, positioned from the top-left corner downwards; tile numbering with spacing; empty, unknown and missing cells skipped. |
| `Renderer.Sprites.TilemapRoundTrip` | A Tilemap through a scene file, its tiles written as whole numbers on wrapped lines. |
| `Physics2D.TileOutlines.Shapes` | A row is one rectangle; an L has six corners; a ring has an outside and a hole; diagonal cells are separate loops. |
| `Physics2D.PhysicsScene2DTest.TilemapPolygonAndChain` | A box rests on a tilemap collider; a polygon lands on a chain; a chain under a RigidBody2D is refused. |
| `Editor.SceneEditorTest.TilemapCommands` | `tilemap.setTiles`, `fill`, `resize` and `get`; refusals outside the map; undo and redo; the `tiles` field takes whole numbers only. |
