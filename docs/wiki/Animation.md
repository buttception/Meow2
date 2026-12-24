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

- **It plays in Play and in exported games,** not while editing. While editing, a skinned model follows its joints: turn the `Head` entity and the mesh bends.
- **Joints are ordinary entities.** Parent a sword to the `RightHand` entity and it follows the hand. Scripts and physics can move joints too; an Animator only writes the parts its animation moves.
- **An animation fits every model with the same node names,** also from another file: nodes are found by name below the Animator's entity. Nodes that are missing are skipped.
- **Scripts** change an Animator as they change any component, through its fields. Functions made for it, with blending between animations, come with the next step.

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
Animator ─► AnimationSystem::update ─► LocalTransform of the joint entities, SkinnedMesh::weights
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

- Blending between animations, more script functions and an animation window in the editor: the next step.
- More than four joints per vertex: the four that matter most are kept, with a warning.
- Animated cameras, lights and materials (`KHR_animation_pointer`).
- Retargeting between skeletons with different names or proportions.

## Tests

- `Animation.*`: sampling, binding by name, looping, speed, joint matrices, no overwriting while standing still.
- `Assets.GltfImporterTest.*` and `Assets.AssetManagerTest.*`: skins, morph targets and weights read and mirrored; animation IDs that survive a new export.
- `Renderer.MeshProcessing.OptimizeKeepsInfluencesAndMorphsWithTheirVertices`.
- `RhiGpu*.DeformedMeshTest.*`, on Vulkan and Direct3D 12: a posed cube draws the same picture as a rigid one in the same place (forward and deferred, meshlets on and off, mirrored, morphed), only new poses are worked out, motion vectors, shadow maps and traced shadows follow, and it survives a backend switch. `RayQueryTest.DynamicMeshIsRebuilt`.
- `Game.GameSessionTest.PlaysAnimations`: a saved scene plays its animations, pauses and ends. `Editor.PlayModeTest.SkinnedModelPlaysItsAnimation`: import, list, duplicate, Play and Stop in the editor.
