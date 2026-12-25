# Animation

Characters that walk, flags that wave, faces that smile: models from glTF files that bend with a skeleton (**skins**), change shape (**morph targets**) and move by the animations saved with them.

## Using it

Import a model with a skeleton or animations as any other (drop it into the scene, or `asset.importModel`). Its entity gets an **Animator** with the model's first animation. Press Play and it moves; Stop puts the pose back.

### Animator

On the entity above the model's nodes.

| Field | Default | What it does |
|---|---|---|
| `animation` | the model's first | Which animation. The Inspector lists every animation in the project, as "Fox: Walk"; for agents, `animation.list` gives names and IDs |
| `playing` | on | Whether time passes. An animation that doesn't loop turns it off at its end |
| `loop` | on | Starts again at the end |
| `speed` | 1 | 0.5 is half speed; a negative speed plays backwards |
| `time` | 0 | Where it is, in seconds. Set it to start somewhere else |
| `fade` | 0.2 | How many seconds a change of `animation` takes to blend over; 0 changes at once |
| `alwaysPosed` | off | Poses it every frame, however small or out of sight ([Levels of detail](LevelsOfDetail.md#animation)). For one whose joints matter beyond its looks: a script aims from its hand |
| `returnToBlend` | on | With an AnimationBlend: an animation that doesn't loop goes back to the blend when it ends |

- **It plays in Play and in exported games,** not while editing. While editing, a skinned model follows its joints: turn the `Head` entity and the mesh bends.
- **Joints are ordinary entities.** Parent a sword to the `RightHand` entity and it follows the hand. Scripts and physics can move joints too; an Animator only writes the parts its animation moves.
- **An animation fits every model with the same node names,** also from another file: nodes are found by name below the Animator's entity. Nodes that are missing are skipped.
- **Another animation fades in** from the pose shown, however it was chosen: by a script, in the Inspector during Play or over MCP. A fade that's interrupted by a third animation goes on from where it was, without a jump. What the new animation doesn't move goes back to its rest pose.

### AnimationBlend

Beside an Animator, for movement: mixes animations by one number, usually the speed. It plays while `Animator.animation` is empty.

| Field | Default | What it does |
|---|---|---|
| `animations` | none | What it mixes, e.g. Idle, Walk, Run |
| `positions` | none | Each one's place on the line, in the same order, e.g. `0 1.5 4` (metres per second) |
| `value` | 0 | Where you are on the line: 0.75 is half Idle, half Walk |
| `smoothing` | 0.1 | About how many seconds the mix takes to follow `value` |

- **The steps stay together:** all of them are at the same fraction of their length, and the mix's length lies between theirs. So make the animations start on the same foot.
- **One-shots over it:** `playAnimation("Wave", { loop = false })` fades from the movement to the wave and back.

### From scripts

```lua
function Hero:onUpdate(dt)
    self.entity:setAnimationBlend(self.speed)                    -- idle, walk or run
    if input.wasPressed("Space") then
        self.entity:playAnimation("Wave", { fade = 0.25, loop = false })
    end
end

function Hero:onAnimationEvent(name)                             -- a moment marked in the Animation window
    if name == "step" then audio.play(self.stepSound, { at = self.entity }) end
end

function Hero:onAnimationEnd(name) end                           -- one that doesn't loop reached its end
```

The same functions in C#: `Entity.PlayAnimation("Wave", new Record { { "loop", false } })`, `OnAnimationEvent(string name)`.

| Function | What it does |
|---|---|
| `playAnimation(name[, options])` | Fades to an animation, by name (of this model first) or asset ID. Options: `fade` (seconds), `loop`, `speed`, `restart` (from the start even if it's playing), `returnToBlend`. Asked for again while it plays, it goes on, so it can be called every frame. `fade` is kept in `Animator.fade` for the changes after it, so the way back takes as long |
| `stopAnimation([fade])` | Fades back to the blend; without one it stops and holds the pose |
| `isPlayingAnimation([name])` | Whether that animation, or any, is playing |
| `animationLength(name)` | Seconds |
| `setAnimationBlend(value)` | `AnimationBlend.value` |

A name no loaded model has is an error, which `pcall` or `catch` can catch.

### The Animation window

**Windows → Animation.** Select the model, or any part of it.

- **Look at an animation without Play:** drag the ruler, or press **Preview**. The scene view shows the pose; the scene isn't changed, so there's nothing to undo or save. **Stop**, another selection, closing the window or Play ends it.
- **Events:** double-click under the ruler, or **Add event** at the playhead, and type its name. Drag one to move it, Delete removes it. Every change can be undone. Events belong to the animation, not to one character: they're saved in the model's `.meta` and stay when the model is exported again.
- **During Play** it follows the selected character.

Over MCP: `animation.info`, `animation.setEvents` (undoable), `animation.preview` (then `viewport.screenshot`) and `animation.stopPreview`.

### SkinnedMesh

On each entity whose mesh bends; made by the import, rarely changed by hand.

| Field | What it does |
|---|---|
| `root` | The entity the model's nodes are under: where its joints are looked for |
| `skin` | Which of the model's skins; −1 for a mesh that only has morph targets |
| `weights` | How much of each morph target, usually 0 to 1. Animations write them; without one, set them by hand (a smile, an open door) |

As glTF asks, a skinned mesh is moved by its joints only: moving the mesh's own entity does nothing. Move the model's root.

### What follows the pose

Everything that's drawn: all shadow maps, ray-traced shadows, bounced light, picking, outlines, wireframes and motion vectors. **Physics doesn't:** a mesh collider keeps the shape in the file. Use capsules on the joints instead.

## How it works

```
Animator, AnimationBlend ─► AnimationSystem::update ─► LocalTransform of the joint entities, SkinnedMesh::weights
                                              │ TransformHierarchy
SkinnedMesh ◄─ joints' WorldTransform ◄───────┘
     │ Game::MeshPoser: one matrix per joint
     ▼
GpuScene::setPose ─► "Deform meshes" (csDeform) ─► posed vertices ─► culling, drawing, shadows, rays
```

### Files

A model's animations are parts of it, as its meshes are: each has an `AssetId`, kept with its name in the model's `.meta` (`AssetManager::animationIds()`). An animation keeps its ID when the model is exported again with its animations in another order, because names are matched first. `AnimationLibrary` holds the clips, node trees and skins of the models in use, by those IDs; what it returns never changes and is shared.

### Posing the entities (CPU)

`AnimationSystem::update()` runs after the scripts, so a script's change shows in the same frame. It advances every Animator, samples each of its channels (step, linear or cubic keys) and writes the joints' local transforms. The first update of an animation shows its start time without advancing. An Animator that stands still writes nothing, so it doesn't fight whoever else moves the joints.

**Crowds** (#316). The work is in three steps: each Animator's time, events and layers in turn; then every pose on the job system, each job writing only its own results; then those results into the scene, in turn again. So two characters that share an entity can't race, and the outcome never depends on the threads.

Which entity is which joint is looked up by name once per character and kept. It's checked again only when something in the scene got or lost a transform or a parent (`TransformHierarchy::structureVersion()`), and the search uses one list of everybody's children, made once per change rather than once per character.

**Far away or unseen** (#318), a character is posed only every few frames, and its mesh moves smoothly from pose to pose: [Levels of detail](LevelsOfDetail.md#animation).

500 characters of 40 joints, half of them blending, on a Ryzen 9 9950X3D (RelWithDebInfo):

| | Before | Now |
|---|---|---|
| The first update, which finds the joints | 1404 ms | 2.4 ms |
| Each frame, 2 threads | 3.5 ms | 1.8 ms |
| Each frame, 16 threads | 3.5 ms | 0.7 ms |
| Each frame, with one model that misses a joint while other things spawn | 6.7 ms | 0.8 ms |

### Mixing

Each Animator has a stack of **layers**, the oldest at the bottom. A new animation starts a layer on top, whose *coverage* grows from 0 to 1 over the fade (smoothstep, so it starts and ends gently). The ones below keep playing and share what's left: with the top at 30 %, everything under it has 70 %. That's why a fade can be interrupted at any time: the pose just before and just after the new layer appears is the same. A layer that's fully covered is dropped.

For every joint, positions and scales are averaged by weight. Rotations are quaternions, where `q` and `−q` are the same rotation, so each is first flipped to the side of the first one, then they're averaged and made unit length again (*nlerp*). A joint one of the animations doesn't move counts there with its rest pose.

A single animation without a fade skips all this and is written directly.

### Events

An update remembers where each animation was and is, and reports the marks in between, also across the loop and backwards; a long frame reports each round. Only the newest layer reports, and in a blend only its heaviest animation, so a mix of Walk and Run doesn't step twice. `GameSession` hands them to the scripts straight after the animations are posed.

### Preview

The editor's preview works out world matrices from the animation and writes only those (`AnimationSystem::applyPreview()`), after the transform hierarchy. They're derived every time from the local transforms, which stay as they are, and saving, undo and the Inspector only ever read those.

### Skinning

Each vertex follows up to four joints, each with a weight. For every joint there's a matrix

    joint matrix = inverse bind matrix × joint's world matrix

The inverse bind matrix takes the vertex from where it was modelled into the joint's own space; the joint's world matrix takes it to where the joint is now. The vertex is moved by the weighted average of its joints' matrices (*linear blend skinning*). Morph targets come first: each is a list of offsets per vertex, added in proportion to its weight.

### On the GPU

`GpuSceneDeform.cpp` and `shaders/Deform.hlsli`. A compute pass writes the posed vertices once per frame into a buffer of the same format as any mesh's, and everything after it reads them as if the mesh had been modelled that way. Doing it in the vertex shader instead would repeat the work in every shadow map and pass, and rays couldn't see it at all.

- **A copy per entity.** Every skinned entity has its own mesh in the `GpuScene` (`acquireDeformedMesh()`): the triangles, meshlets and materials are shared, the vertices are its own. Copies are used again when an entity goes.
- **Only what moved.** A pose equal to the last one costs nothing. A new one is worked out twice, in its frame and the next, so the motion vectors return to zero.
- **A fixed box.** Positions are stored as 16-bit numbers inside a box, and the box of a moving body changes every frame. So the pass writes them inside a cube from −1 to 1, and the entity's instance transform (a move and a scale) puts that cube around the pose. The box is found on the CPU from each joint's own vertices.
- **Meshlets** of a bent mesh aren't culled one by one: their spheres and normal cones belong to the shape in the file. The whole mesh still is, by its cube.
- **Ray tracing:** the mesh's acceleration structure is made again from the posed vertices, in the mode that builds fast instead of the one that traces fast.
- **Bounced light without ray tracing** puts the posed triangles into its voxels as moving objects.

## Not yet

- A state machine graph, animations for part of a body only (waving while walking), animations added on top, movement taken from the animation (*root motion*), and feet placed on the ground (*IK*).
- More than four joints per vertex: the four that matter most are kept, with a warning.
- Animated cameras, lights and materials (`KHR_animation_pointer`).
- Retargeting between skeletons with different names or proportions.

## Tests

- `Animation.AnimationSystemTest.*`: fades, interrupted fades, blends by value, one-shots, events and the preview; `Scripting.{Lua,CSharp}AnimationTest.PlaysAnimations`: the same contract in both languages; `Editor.AnimationDockTest.*`: the window's preview, events and undo; `Assets.AssetManagerTest.KeepsAnimationEvents`.
- `Animation.AnimationSystemTest.CrowdsPoseLikeOneAlone`: a hundred characters at different times, some blending, each pose as if it were alone; `FindsJointsThatComeAndGo`: a joint added later is moved, one moved elsewhere isn't.
- `Animation.*`: sampling, binding by name, looping, speed, joint matrices, no overwriting while standing still.
- `Assets.GltfImporterTest.*` and `Assets.AssetManagerTest.*`: skins, morph targets and weights read and mirrored; animation IDs that survive a new export.
- `Renderer.MeshProcessing.OptimizeKeepsInfluencesAndMorphsWithTheirVertices`.
- `RhiGpu*.DeformedMeshTest.*`, on Vulkan and Direct3D 12: a posed cube draws the same picture as a rigid one in the same place (forward and deferred, meshlets on and off, mirrored, morphed), only new poses are worked out, motion vectors, shadow maps and traced shadows follow, and it survives a backend switch. `RayQueryTest.DynamicMeshIsRebuilt`.
- `Game.GameSessionTest.PlaysAnimations`: a saved scene plays its animations, pauses and ends. `Editor.PlayModeTest.SkinnedModelPlaysItsAnimation`: import, list, duplicate, Play and Stop in the editor.
