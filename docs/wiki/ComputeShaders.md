# Compute shaders in a project

A game can bring its own compute shaders: small programs that run on the GPU, thousands of threads at a time. They suit
things there are too many of for entities and scripts: a flock, a swarm, falling leaves, a field of asteroids. The
engine runs them every frame, can draw a mesh for each element of their buffers, and lets scripts set their values and
read small results back. A project without any pays nothing for it.

- Status: ✅ M17 (#366; writing from scripts #370). In the editor's Play and in exported games, on Vulkan and Direct3D 12.
- Asset: `.m2compute`, beside the `.hlsl` file it names
- Component: `ComputeEffect`
- Headers: `Meow2/Assets/Shader/ComputeProgram.h`, `Meow2/Effects/ComputeScene.h`, `Meow2/Graphics/Renderer/ComputePass.h`

## Making one

1. In the Assets window, right-click → **Create compute shader**. That writes `NewCompute.m2compute` and
   `NewCompute.hlsl`, a working ring of turning instances, and opens the HLSL in your text editor.
2. Give an entity a mesh (a `MeshRenderer`) and the **ComputeEffect** component, and pick the file as its program.
3. Press Play. Nothing runs while editing.

Save the `.hlsl` or the `.m2compute` and it's compiled again in the background, in Play too. If it doesn't compile, the
Console and the Inspector say where (`Assets/Boids.hlsl:12:5: error: …`), and the last version that worked keeps
running.

## The `.m2compute` file

```toml
version = 1
shader = "Boids.hlsl"       # relative to this file

[[buffer]]                  # memory on the GPU, kept between frames; zero at the start
name = "boids"
stride = 48                 # bytes per element: the size of the struct in the shader, a multiple of 4
count = 20000
write = "float"             # scripts may change elements, with these numbers

[[buffer]]
name = "result"
stride = 4
count = 4
read = "uint"               # scripts may read it, as these numbers

[[value]]                   # shown in the Inspector, set by scripts
name = "speed"
type = "float"              # float, float2, float3, float4 or int
default = 12.0

[[value]]
name = "obstacles"
type = "float4"
count = 8                   # a list

[[step]]                    # what runs each frame, in this order; each sees what the ones before it wrote
entry = "csStart"
over = "boids"              # one thread per element (by the entry point's [numthreads])
once = true                 # only in the first frame

[[step]]
entry = "csSteer"
over = "boids"

[[step]]
entry = "csTotal"
groups = [1, 1, 1]          # or a fixed number of thread groups

[draw]
buffer = "boids"            # draws the entity's mesh once per element
```

A buffer that only holds what one frame needs, such as a grid built anew each time, can say `keep = false`: it's emptied
before the first step of every frame.

Limits: 8 buffers of up to 256 MiB, elements of up to 1024 bytes, 16 steps, 1024 numbers in all values together, and
1024 numbers in a buffer scripts read; scripts can write 65536 numbers a frame. A file that breaks a rule says which.

## The shader

The buffers and values of the file are ready to use; nothing has to be declared or bound. `#include` works, relative to
the file.

```hlsl
struct Boid                         // 48 bytes, as the file says
{
    Instance instance;              // first, because this buffer is drawn
    float3 velocity;
    float seed;
};

[numthreads(64, 1, 1)]
void csSteer(uint3 thread : SV_DispatchThreadID)
{
    const uint i = thread.x;
    if (i >= boids.count())         // the last group may have threads past the end
    {
        return;
    }
    const Inputs input = inputs();
    Boid boid = boids.read<Boid>(i);
    boid.instance.position += boid.velocity * input.deltaTime;
    boids.write(i, boid);
}
```

| Ready to use | What it is |
|---|---|
| `inputs()` | `time` and `deltaTime` in seconds, `frame`, `seed` (another number each time it starts), `origin` (the entity's position), and your values by name |
| `<buffer>.count()` | its number of elements |
| `<buffer>.read<T>(i)`, `<buffer>.write(i, value)` | one element; `T` must be as large as the `stride`, or it doesn't compile. Past the end, reading gives zero and writing does nothing |
| `<buffer>.add(i, amount, offset)` | adds to a `uint` safely from many threads at once and returns what it was; `offset` is in bytes |
| `<buffer>.exchange(i, value, offset)` | the same, replacing it: how threads build linked lists |
| `random(a, b)` | 0 up to 1, the same for the same two numbers |
| `Instance` | `float3 position` in the world, `float scale` (0: not drawn), `float4 rotation` (a quaternion): 32 bytes |

Threads run in no particular order, and all at once. When each element reads its neighbours while they move, results
depend on who came first: that's fine for a flock, but for anything that must be exact, write to a second buffer.

## In the scene

| ComputeEffect field | What it does |
|---|---|
| `program` | the `.m2compute` file |
| `playing` | off: it stands still, and is still drawn |
| `values` | this entity's own values, over the file's defaults (bold, with a reset button) |
| `boundsRadius` | metres around the entity that hold everything drawn; shadows aren't made beyond it |

Each entity has buffers of its own, so two entities with the same program are two swarms. What's drawn is lit, casts
shadows, reflects and blurs as any other mesh does, and is culled one by one on the GPU. The entity's rotation and scale
turn and size the mesh of every element. Clicking an element in the editor selects the entity.

See-through materials aren't drawn this way, and the voxels used for bounced light on graphics cards without ray tracing
leave these instances out.

## From scripts

```lua
self.entity:setComputeValue("target", {x, y, z})      -- a number, or a list for float3 and for lists of values
local result = self.entity:readCompute("result")      -- what the buffer held 2-3 frames ago; nil at first
if result and result[1] > 0 then … end
local age = self.entity:computeAge("result")           -- how many seconds ago that was
self.entity:writeCompute("boids", 12, {x, y, z})      -- numbers into element 12 (from 0), before the next steps
self.entity:writeCompute("boids", 12, {vx, vy, vz}, 8) -- the same, from the element's number 8 on
self.entity:restartCompute()                          -- empty buffers, and the `once` steps run again
```

In C#: `Entity.SetComputeValue("target", new double[] { x, y, z })`, `Entity.ReadCompute("result")`,
`Entity.ComputeAge("result")`,
`Entity.WriteCompute("boids", 12, new double[] { x, y, z })`, `Entity.RestartCompute()`. `ReadCompute` returns an empty array where Lua gets nil.

Results come late because the GPU works a few frames behind: waiting for it would stall the game. Keep what scripts read
small: count hits or find the nearest one in the shader, and read only that.

`writeCompute` changes single elements of a buffer whose file says `write`. The index counts from 0, as in the shader,
and the numbers are 4 bytes each, in the order of the struct's fields; what isn't named stays. Writes arrive before the
next frame's steps (after the `once` steps when it has just started), none is lost when a frame isn't drawn, and a
restart forgets those still waiting. They also show while `playing` is off.

## Swapping an element for an entity

Twenty thousand ships on the GPU look right from far away, but the few around the player need colliders, scripts and
aim. So a game can swap them: near the player an element becomes an entity, and goes back when it's far again. The
engine gives the pieces; the game decides who is swapped and when.

1. **The shader lists who is near.** A step writes the index, position and velocity of elements close to the player into
   a small buffer with `read`, and skips those already taken.
2. **The script makes the entity where the element is now.** What it reads is 2-3 frames old, so it adds the velocity
   times `computeAge`, spawns a [prefab](Prefabs.md) there and gives it the velocity (`setFlightVelocity`, see
   [Flight](Flight.md)).
3. **The element is marked as taken** with `writeCompute`: a scale of 0 isn't drawn, and the shader leaves it alone. The
   script remembers the index, because lists from before the mark still arrive for a few frames.
4. **Going back,** the script writes the entity's position, scale and velocity into the element, clears the mark and
   destroys the entity. One that was shot down just stays taken.

Let them go back a little farther away than where they're taken, or ships at the edge swap back and forth. And limit how
many are swapped in a frame: spawning fifty ships at once is a hitch.

```lua
local near, count, age = swarm:readCompute("near"), swarm:readCompute("nearCount"), swarm:computeAge("near")
for i = 0, count and math.min(count[1], 127) or -1 do
    local index, x, y, z, vx, vy, vz = table.unpack(near, i * 8 + 1, i * 8 + 7)
    if not self.taken[index] and self.full < 300 then
        local ship = scene.spawn(self.ship, { position = { x + vx * age, y + vy * age, z + vz * age } })
        ship:setFlightVelocity({ vx, vy, vz })
        swarm:writeCompute("ships", index, { 0 }, 3)     -- the scale: not drawn
        swarm:writeCompute("ships", index, { 1 }, 11)    -- the mark the shader looks at
        self.taken[index] = ship
    end
end
```

## Games

Packing compiles every `.m2compute` file of the project and stores the result; the `.hlsl` files stay out. So an
exported game has no compiler in it, and a shader that doesn't compile stops the export with its errors. Graphics
drivers finish compiling for the player's own card when the program first runs.

The compiler, Microsoft's DXC, comes with the editor in the release zip (`dxcompiler.dll`, its licences in `DXC/`).

## For agents (MCP)

| Command | What it does |
|---|---|
| `compute.create` | writes a working `.m2compute` and its `.hlsl` |
| `compute.info` | its values, buffers and steps, and whether it compiled, with the errors |
| `compute.compile` | compiles now and waits, for checking an edit at once |

`asset.list` names a project's under `computeShaders`; values are set with `component.setField` on `values`, as
`["speed=20", "target=0, 10, 0"]`.

## How it works

```
Boids.m2compute + Boids.hlsl ──ShaderCooker──► .meow2/shaders/<AssetId>.m2shader      (the editor, in the background)
                                          └──► cooked/shaders/<AssetId>.m2shader     (a packed game)
ComputeEffect, scripts ──ComputeScene──► runs ──ComputePass──► one compute pass per step ──► buffer
buffer ──GpuScene csPlaceSwarm──► instance slots ──► culling, drawing, shadows, rays: as for every other instance
```

- **The engine writes the top of the shader** (`computePrelude`): the structs and functions above, made from the file.
  So there are no binding numbers to keep in step between two files. It's compiled ahead of your text with its own line
  numbers, so errors name your lines.
- **Cooked like the engine's own shaders** ([Shaders](Shaders.md)): DXIL and SPIR-V in one file, with a key made from the
  sources, so nothing unchanged is compiled twice. `.meow2/` is a cache: it can be deleted, and ignores itself in git.
- **`ComputeScene`** decides what runs and with which values, on the CPU, and knows no renderer. **`ComputePass`** owns
  the buffers and pipelines. One that fails is logged once and left out; the rest of the frame goes on.
- **Writes are kept until the renderer confirms them:** each has a number; `ComputePass` copies those it hasn't used from
  an upload buffer and answers with the last number. Only one value per place is copied, the newest, since copies in one
  pass may run in any order.
- **Drawn as ordinary instances:** a small compute pass turns each element into a slot of the
  [instance buffer](Renderer.md), so every later pass treats it like any moving mesh, with motion vectors and without a
  path of its own. Slots are reserved from the buffer's `count`, so nothing is read back to draw.
- **After a backend switch** (Vulkan ↔ Direct3D 12) programs start from the beginning: their state lived on the old
  device.

## Not yet

- Pixel and vertex shaders of a project, and textures written or read by these programs
- Running while editing
- See-through materials on what's drawn

## Tests

`ShaderAssets.ComputeProgramTest.*` (the file), `Shader.ComputeCookTest.*` (compiling), `Effects.ComputeSceneTest.*`
(values, time, results), `RhiGpu.ComputePassTest.*`, `RhiGpuD3D12.ComputePassTest.*` and `SwarmTest` beside the GpuScene's (on both
backends), `Scripting.*.ComputeFunctions`, `Packaging.GamePackagerTest.ComputeShadersAreCooked`,
`Editor.ComputeCommandsTest.*`.
