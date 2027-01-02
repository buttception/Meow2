# Changelog

All notable changes to Meow2, per released version. The format follows [Keep a Changelog](https://keepachangelog.com/en/1.1.0/), and versions follow the rules in [techstack.md §21](techstack.md) (until 1.0, MINOR = milestone).

- **Every PR** adds one or more lines under **[Unreleased]**, in the matching group (`Added`, `Changed`, `Deprecated`, `Removed`, `Fixed`, `Security`), ending with the PR number.
- **The release PR** renames `[Unreleased]` to `[X.Y.Z] — <date>`, adds a new empty `[Unreleased]` above it, and bumps `VERSION`.
- **The GitHub Release** for a tag uses that version's section as its description (AGENTS.md §2.7).

## [Unreleased]

### Added
- Music that plays on when the scene changes, also while the next one loads: tick `keepPlaying` on an `AudioSource`, or call `audio.playMusic(sound)` from a script. A scene with the same music lets it go on, another track is crossfaded, and `audio.stopMusic()` fades it out. (#382)
- A loading scene for the whole project: right-click a scene in the Assets window → Shown while scenes load, or `project.setLoadingScene`. Every `scene.open` uses it unless it names another or says `loading = false`. (#384)
- `scene.holdLoading(true)` keeps the loading scene after the next one is ready, for "press any key" or a fade. (#384)
- The Assets window's menu sets the game's start scene. (#384)

### Changed
- Changing scene with a loading screen no longer freezes the game: files, models, textures, materials and fonts are prepared in the background, and textures reach the graphics card over several frames. The old scene now plays on until the loading screen is ready, instead of stopping in the frame that asked; asking for the same scene again meanwhile changes nothing. (#384)
- Opening scenes is faster: the UI's font is prepared once instead of for every scene, and a model's meshes and many colliders at once on all cores. (#384)
- A scene that ends gives back its graphics memory over several frames instead of stopping the game for it. (#384)
- Stars in the night sky and in space look random: pairs, groups, rich and empty regions, and many more faint ones than bright, instead of a grid. They're in other places than before. (#384)

### Fixed
- The time and volume shown for a playing sound (the Audio window, `audio.state`) are always right, also while it is being mixed. (#382)

## [1.1.0] — 2027-01-02

Smooth edges, and two fixes for problems found while making a game. Anti-aliasing is off until you choose it, so existing projects look the same but for the fixes. Projects made with 1.0 open as they are.

To update, unpack the zip into a new folder and open your project with its `Meow2Editor.exe`. Commit the project first: a file saved by this version may not open in 1.0 again. Exported games get the changes when you export them again. What's needed to run it is the same as for 1.0.0.

### Added
- Anti-aliasing for smooth edges: MSAA (2, 4 or 8 samples), which keeps thin glowing lines whole even in fast motion, and FXAA, which is cheap and works in 2D too. Choose it in the Game window, for the editor's view in the settings, with `player.antiAliasing` in games, or with `viewport.setAntiAliasing`. (#377)

### Fixed
- Thin see-through lines, such as a glowing grid, no longer fade out with TAA or FSR while the camera flies. (#377)
- Parts of a model that have no material can be given one: they have a slot after the model's own. (#377)

## [1.0.0] — 2027-01-01

The first stable release. It adds what a real 3D action game needs besides graphics: prefabs, controls players can change, changing scenes and saved games, particles and lightning, skies and space, UI in the world, compute shaders of your own, and battles with thousands of ships.

From now on, a project made with 1.0 opens, plays and exports the same in every 1.x version: its scenes, prefabs, materials and other files, saved games, script functions in Lua and C#, and the editor's commands for agents. Not promised: opening a newer version's files in an older one, the C++ API, packages without their own player, and pictures that match to the pixel.

Needs Windows 10 or 11, 64-bit, a processor with AVX2 and a graphics card with Vulkan 1.3 or Direct3D 12. Unpack the zip anywhere and start `Meow2Editor.exe`. C# scripts need the .NET 10 runtime or SDK installed to try them in the editor; exported games bring their own.

### Added
- Prefabs: save an entity with everything under it as an asset (`.m2prefab`), place copies that may differ from it, and change the prefab once to have the others follow. Right-click an entity → Create prefab, and drag a prefab into the Hierarchy to place it; the Inspector shows what a copy changed, with Apply and Revert. Prefabs can hold other prefabs. Agents use `prefab.*`. (#344)
- A prefab editor: double-click a prefab to open it on its own, edit it like a small scene, and go back to the scene, where its copies have followed. (#344)
- The Inspector names what a field refers to instead of showing an ID: a script's `prefab` is picked by name, entities that share a name are told apart by their parent or a number, and what's gone reads "(missing …)". (#344)
- Scripts spawn prefabs while the game runs: `scene.spawn(prefab, options)` in Lua, `Scene.Spawn` in C#, with their physics, sounds and scripts, and `scene.preload` to load one ahead of time. (#344)
- Named input actions: name what the player does ("Fire") and which keys, mouse buttons, gamepad buttons, triggers and sticks do it, in the new Input window (Windows → Input). Scripts ask for the action: `input.wasPressed("Fire")`. (#346)
- Players can choose their own controls: scripts change an action's controls (`input.setControls`), and exported games remember them. (#346)
- Scripts read the mouse's movement and can lock it into the game for aiming (`input.mouseDelta`, `input.lockMouse`). In the editor, Escape gives the mouse back. (#346)
- Gamepads in scripts: buttons, triggers and sticks by name, movement with a dead zone (`input.vector`, `input.axis`), and rumble. They work in the editor's Play too. (#346)
- Scripts change scenes with `scene.open("Level2")`, with a loading screen shown while the next scene loads, and keep values between scenes with `game.set` and `game.get`. `game.quit` ends the game. (#348)
- Saved games: `save.write` and `save.read` keep named saves in the player's Saved Games folder (the project's `Saves` folder in the editor), with a version number so an updated game can still open old ones. (#348)
- Scripts keep and pass lists of records, such as an inventory. (#348)
- The Assets window shows every file of the project, with a `<?>` icon for types it doesn't know; double-clicking one opens it in the program Windows has for it. (#348)
- Meshes with a texture that can't be found or read are drawn as a glowing pink and black checker, so the mistake is easy to see. (#348)
- A glowing ERROR sign in the same pink and black squares floats where a model doesn't exist. (#348)
- Particle effects, trails and beams: explosions, fire, smoke, sparks, engine exhausts, missile trails, lasers and electric arcs, ready-made in Edit → Create effect and running in the viewport while you change them. (#350)
- Scripts start and stop effects (`entity:playEffect()`, `stopEffect()`, `emitParticles(count)`), and a spawned explosion removes itself once it's over. (#350)
- A night sky: stars that twinkle, the Milky Way and a moon with phases come out as the sun sets, and the moon lights the scene with its own shadows. (#352)
- A sky for space: stars and coloured nebulas all the way round, below too, without air or ground. (#352)
- Skies made up from a number: *Randomize stars* in Scene settings, `scene.randomizeSky` for agents and scripts, with three nebula and three star colours to choose yourself. (#352)
- The moon also shows, pale, in a daytime sky. (#352)
- Suns of every kind: *Create star* makes yellow, red, white and brown dwarfs, giants and neutron stars, pairs and triples that can circle each other, and suns kilometres apart that each light what's near them. Colour, size, light, glow and surface are yours to change. (#354)
- Double-click an entity in the editor viewport or the Hierarchy and the camera follows it, also while the game plays. Turning the camera circles the entity; panning or flying away ends it. (#354)
- The sun in space takes the colour and size from Scene settings, and has a glow to set (`sunGlow`). (#354)
- Colours in Scene settings have a swatch that opens a colour picker. (#352)
- Ready-made skies (Day, Sunset, Night, Space) at the top of Scene settings, and `scene.setSky` for agents. (#352)
- Scripts read and change the scene's settings, such as the sun, the sky and the fog: `scene.setting` and `scene.setSetting`. (#352)
- Slow motion and freeze frames from scripts: `time.slow(0.2, 0.5)` slows the whole game for a moment and brings it back smoothly; `time.setScale` keeps it slow. (#357)
- Camera shake from scripts: `camera.shake(1, { position = … })`, weaker with distance. (#357)
- Materials with a glowing outline, for shields and highlights, and with a grid of glowing lines, for neon arenas and holograms. Neither needs textures. (#357)
- Nebulas to fly through: clouds with depth, lit from inside by suns, lamps and explosions, that hide what is in them. Edit → Create nebula has a nebula, a lightning storm, a glowing red one, dark dust and a cloud bank. (#361)
- Lightning storms: streaks flash inside a nebula and strike ships with a `LightningTarget` at random. Scripts hear `onLightning(point, strength, nebula)` and decide what it does; `nebula.visibility` says whether a cloud hides something. (#361)
- 3D textures in the renderer, on Vulkan and Direct3D 12. (#361)
- Scripts turn things: face a target at once or at a limited speed (`lookAt`, `turnTowards`), read and set the rotation, and ask which way is forward. (#363)
- Scripts spin physics bodies with torque, angular impulses and angular velocity. (#363)
- Wider hit checks for scripts: spheres, circles and boxes swept through space, and boxes that list what is in them. (#363)
- Collision layers: name them in Windows → Layers, choose which collide, and give an entity one with the new PhysicsLayer component. Script queries can be limited to some layers. (#363)
- `camera.worldToScreen` tells scripts where something is on screen, for target markers, lead indicators and arrows at the edge. (#363)
- Colour fields in the Inspector have a swatch that opens a colour picker. It shows the colour in the viewports while you choose, and has a brightness for colours that glow. Scene settings and materials use the same picker. (#363)
- UI in the world: a canvas can stand in the scene as a panel, flat or curved, fixed or turned to the camera, and players click its buttons and drag its sliders. *Edit → Create UI → Canvas in the world*. (#365)
- Target markers: brackets that follow an entity on the screen, sized to it, with a pointer at the screen's edge while it's out of view. (#365)
- Arcs and rings for round gauges, and brackets, as game UI elements. (#365)
- UI effects for any canvas, on the screen or in the world: chromatic aberration, a bulge or pinch, waves and glitches (`UiEffects`). Buttons are clicked where they show. (#365)
- Compute shaders in a game's own project: write a `.hlsl` and a small `.m2compute` file, give an entity the `ComputeEffect` component, and the graphics card runs it every frame and draws the entity's mesh at each element, for flocks and swarms of tens of thousands. Right-click in the Assets window → Create compute shader for one that works. Edits are compiled while you work, in Play too. (#367)
- Scripts set a compute shader's values and read small results back (`setComputeValue`, `readCompute`, `restartCompute`). (#367)
- The release zip contains the shader compiler, so the released editor compiles a project's compute shaders. Exported games hold them compiled, without the compiler. (#367)
- Ships that fly by themselves: give an entity a **FlightAgent** and tell it to fly somewhere, chase, flee, circle or keep formation (`entity:chase(target, 30)`). They steer around each other and around rocks and stations, in every direction. (#371)
- Large battles: scripts can write into a compute shader's buffers (`entity:writeCompute`) and see how old what they read is (`entity:computeAge`), so a ship of a GPU swarm becomes a full entity near the player and goes back when it's far away. (#371)

### Fixed
- Shader hot reload no longer misses an edit to a file the shader had only just begun to include. (#367)
- The editor's and Meow2Renderer's grid no longer breaks up when the camera is far from the origin. (#354)
- The sky no longer breaks into stripes and doubled stars kilometres from the middle of the world. (#354)
- Entities a script destroys no longer leave an invisible collider behind, and what rested on them falls even if it was asleep. (#344)
- The Inspector lists a Script's scripts by name, with a row to add another, instead of as material slots. (#344)
- An asset file deleted and made again under the same name while the editor is open no longer gets one ID in its file and another in the scenes saved with it. (#344)

### Changed
- CI is faster: Linux tests run in parallel, and the builds are split between pull requests and merges to `main`. (#369)

## [0.16.0] — 2026-12-26

M14 and M15, advanced rendering and game AI: lamps, soft and ray-traced shadows, bounced light, glass, fog and camera effects; animated characters that find their way and decide what to do. There is no 0.15: two milestones close together, and the version follows the later one.

### Added
- Point and spot lights: Edit → Create light, or the `Light` component on any entity, with a colour, brightness, range and cone angles. Up to 1024 in view at a low cost: the screen is cut into tiles, and each tile is lit only by the lights that reach it, for solid and see-through surfaces alike. They show in the editor, exported games and Meow2Renderer, have icons that show their reach when selected, and come in with glTF files (`KHR_lights_punctual`). Lua and C# scripts can change them; agents use `light.create`. They don't cast shadows yet. (#301)
- Automatic exposure: the picture adapts to how bright the scene is, like an eye walking from daylight into a cellar. Turn it on in Scene settings, with limits, speeds and a compensation; existing scenes keep their fixed exposure. (#301)
- Shadows from point and spot lights: tick `castShadows` on a Light (new spots start with it on). Maps are drawn again only when the light or something in its reach moves, and the Stats dock counts them. (#303)
- Shadows that soften with distance from what casts them, as real ones do: a `size` on every Light, and `sunSize` in Scene settings. Existing scenes look the same. (#303)
- Editor: every window can be closed, the scene view too, with the cross on its tab or title, and opened again from **Windows** on the toolbar; Reset layout puts them all back. Over MCP: `view.panels` and `view.resetLayout`. (#303)
- Ray-traced shadows: turn on `rayTracedShadows` in Scene settings, and the sun and the four lights largest on screen cast shadows traced with rays, soft in the right places and sharp where things touch. On GPUs without ray tracing the scene uses its shadow maps as before. (#305)
- 2D lighting: tick `lit` on a sprite or tilemap in a 2D scene and it's lit by point, spot and global lights over an ambient colour. Colliders and tilemap walls cast soft shadows with no setup, lights can be limited to sorting layers, and normal maps give flat art relief. Existing scenes look the same. (#307)
- The debug views and the wireframe show sprites and tilemaps: overdraw, normals, light alone, lights per pixel and more. 2D scenes offer only the views that mean something there (#307).
- Sprites and tilemaps can glow (`emission`, with an optional map), and bloom in Scene settings lets bright parts shine over what's around them, in 2D and 3D scenes. (#307)
- Bounced light for 2D scenes: turn on `bouncedLight` in Scene settings, and glowing sprites light what's around them without a lamp, lit walls pass their colour on, and colliders block it. It has no noise and doesn't lag. Off by default, with a strength and a debug view of its own. (#309)
- Bounced light for 3D scenes: turn on `bouncedLight` in Scene settings, and sun through a window lights the whole room, coloured walls tint what's near them, glowing materials light their surroundings, and the sky no longer shines into closed rooms. It follows moving lights and objects within a few frames and stays steady elsewhere, with a `bounceQuality` setting (low, medium, high) that trades GPU time for steadier light. Off by default. GPUs without ray tracing trace through a voxel copy of the scene instead (or every GPU, with `bounceTracing` set to `software`): the same light, a little coarser. Two debug views: the bounced light alone, and the probes that hold it. (#311)
- Animated characters: glTF models with a skeleton or morph targets bend and play their animations in Play and in exported games, with shadows, ray tracing and bounced light following them. Import a model and it gets an `Animator` with its first animation; pick another in the Inspector, or set its speed, looping and time. Joints are entities, so a sword parented to a hand follows it. Over MCP: `animation.list`. (#313)
- Animations blend: a new one fades in from the pose shown, and an `AnimationBlend` mixes idle, walk and run by speed with the steps kept together. Scripts play them by name (`playAnimation`, `stopAnimation`, `setAnimationBlend`, …) and hear marked moments and ends (`onAnimationEvent`, `onAnimationEnd`), for footsteps or hits. Changing `Animator.animation` now fades over 0.2 s; set `fade` to 0 for the old cut. (#315)
- Editor: an Animation window with a timeline: look at any animation without pressing Play, and mark its events. Over MCP: `animation.info`, `animation.setEvents`, `animation.preview`, `animation.stopPreview`. (#315)
- Objects hidden behind others are no longer drawn, nor are the hidden parts of large ones: with 2000 detailed models behind a wall a frame takes 1 ms instead of 7 on an RTX 4080. It needs no setup and nothing pops in. The Stats window counts what was skipped; turn it off in the Debug window or with `renderer.occlusionCulling`. (#317)
- Levels of detail: detailed models are drawn from fewer triangles where nobody can tell, picked by size on screen with nothing to set up. Animated characters that are small on screen are posed less often, and those out of sight hardly at all, while their time and events go on; `alwaysPosed` on an Animator keeps one at full rate. (#319)
- A Lights debug view showing how many lights each part of the screen has, and the number of lights in the Stats dock. (#301)
- Performance overlay: press F3 in the editor, Meow2Renderer or the player for frames per second, and again for a graph, the slowest 1 %, CPU and GPU time, the longest GPU passes and memory. In exported games F3 stays the game's own unless `overlay.key` is on. Over MCP: `debug.setOverlay`. (#321)
- Upscaling and smooth edges: draw a 3D game smaller and rebuild it at full size with AMD's FSR, or with the engine's own temporal anti-aliasing on any GPU. Choose it and its quality at the top of the Game window, or with `player.upscaling` in a game; the UI stays sharp. Off by default. Over MCP: `viewport.setUpscaling`. (#324)
- Behaviour trees: decide what characters do with a tree of conditions and actions (`.m2tree`), shared by as many characters as you like. Actions are functions in the character's own Lua or C# script, each character remembers its own values, and something more important interrupts what runs at once. Save the tree while playing and it's used straight away. Over MCP: `behaviorTree.create`, `.info`, `.set` and `.state`, which shows what a character is doing and why. (#326)
- Behaviour tree window: double-click a `.m2tree` to edit it as a graph, read from right to left with the most important on top, like the tool shown for *The Division*. Drag nodes to change what's tried first, drag from their pins to connect them, and edit their fields and the blackboard beside it. Press Play and select a character: the branches it goes through light up blue, and nodes that ended show green, red or orange (interrupted). Over MCP: `behaviorTree.addNode`, `.setNode`, `.removeNodes`, `.connect`, `.disconnect`, `.moveNodes`, `.arrange`, `.setRoot`, `.setKey`, `.removeKey` and `.characters`. (#328)
- Scripts walk characters through the physics: `entity:walk(x, z)` moves a `CharacterController` (or a `CharacterController2D`) at any speed, stopped by walls and up steps, with `jump()`, `isOnGround()` and `velocity()`, which says what it really moved at (the engine's `characterVelocity()` gave the speed asked for, also against a wall). Moving such an entity with `setPosition` now teleports it; before, it was put back. (#326)
- Navigation: characters find their way around walls and each other. The walkable surface is built from the scene's colliders with nothing to mark; give a character a `NavAgent` and a target, or send it from Lua or C# with `moveTo`, which also works as a behaviour tree action. `NavLink` adds jumps, ladders and doors, and `NavObstacle` makes crates block where they come to rest. In 3D scenes and 2D scenes seen from above. View → Navigation draws the surface and bakes it into a file for large levels. Over MCP: `navigation.show`, `navigation.bake`, `navigation.clear`, `navigation.status`, `navigation.findPath`. (#330)
- Coated materials: a clear coat for car paint and varnish, a sheen for cloth and velvet, and the strength, tint and index of refraction of a non-metal's reflections, each with textures. They come in with glTF models (stronger glowing materials too) and are edited in the material window, material files and over MCP. Scenes without them look and cost the same. (#332)
- Ambient occlusion: turn it on in Scene settings and corners, creases and the ground under things darken softly, with a radius and a strength. (#334)
- Screen reflections: turn them on in Scene settings and polished floors, metal and car paint mirror what's in the picture, blurrier the rougher they are and the farther away what they mirror is; what isn't in it comes from the sky as before. Both effects are for 3D scenes and off by default. (#334)
- Editor: give the Game window a fixed shape (1:1, 4:3, 16:9, 21:9, 9:16 and more) with the Aspect drop-down, with black bars around it, or leave it Free to fill the window. Over MCP: `viewport.setAspectRatio`. (#334)
- Glass and liquids: materials light passes through show what's behind them, tinted, frosted when rough, bent when thick, and darker the more glass there is. They come in with glTF models and are edited in the material window, material files and over MCP (`transmission`, `thickness`, `attenuationColor`, `attenuationDistance`). Models whose glass was drawn solid are now see-through; scenes without glass look and cost the same. (#336)
- Fog and light shafts for 3D scenes: turn on `fog` in Scene settings for haze that hides what's far away, lies low over the ground if you like, and shows the beams of the sun and the lamps where shadows cut them. It has a colour, a glow of its own for nebulae, and a `fogStrength` on every Light. Off by default. (#338)
- Drag a number by its name: the mouse becomes a left-right arrow over a number's name in the Inspector, Scene settings and the material editor, and dragging changes it, live. A vector's or colour's name moves all its numbers together, and its X, Y, Z or R, G, B, A letter just that one; script numbers work too. Shift is faster, Alt finer, Escape cancels. Number boxes in Scene settings and the material editor can now be dragged as well. (#338)
- Colour grading: contrast, saturation, warm or cold white balance, and tints for the dark, middle and bright parts give each scene its own mood, in Scene settings. (#340)
- Camera effects in Scene settings, all off by default: depth of field (one distance is sharp), motion blur (as long at any frame rate), vignette, film grain and colour fringing. They show in the Game window, exported games and Meow2Renderer, not in the Scene view one works in. (#340)

### Changed
- Crowds of animated characters: spawning hundreds at once no longer freezes the game (500 took 1.4 seconds, now 2 milliseconds), and animating them takes a fifth of the time on a CPU with many cores. (#317)
- Editor: the cursor stays where it is while you turn the camera (Alt + left drag, or right drag): hidden, and back where you pressed when you let go, so a turn never stops at the edge of the screen. (#311)
- The sun in the sky dazzles: a bright core with a soft halo around it, orange at sunset, instead of a small white dot. Its disc is as wide as the scene's `sunSize`. (#305)
- Editor: the first layout is like Unity's: Hierarchy left, Scene and Game as tabs in the middle, Inspector right, Assets and Console below, the other windows closed until opened. Play shows the game view and Stop the scene again. Layouts saved before this are replaced by it. (#303)

### Fixed
- Turning the sun slowly no longer leaves some of its shadows behind: every shadow cascade now follows the sun at once, however little it turns. (#340)
- Bounced light no longer leaves black patches beside low blocks, at the foot of walls and in the cracks between things, with ray tracing or without. (#334)
- Editor: the windows at the bottom can be dragged shorter again, not only taller. (#334)
- Ray-traced shadows reach clear-coated surfaces on D3D12 too on GPUs without mesh shaders. (#334)
- Importing a model that requires texture transforms no longer warns that they're ignored: they were applied all along. (#332)
- Gizmos, selected icons, light ranges, collider lines, sprites and a 2D scene's background were darker the higher a scene's exposure was (dark orange instead of orange in new scenes, darker still with automatic exposure in a dim one); now they keep their colours. (#303)
- A mesh given to an entity after its scene was opened, in the Inspector, by a script or over MCP, stayed invisible until the scene was opened again if nothing else used its model; now its model is loaded right away. (#303)
- The Inspector flickered, lost its focus and jumped to the top at every edit, because all its fields were made again; now only the fields that changed are, and Scene settings stays as it is when an entity changes. (#315)
- The player no longer sleeps up to 16 ms a frame while it draws: the display alone paces it, so games run at its full refresh rate. (#321)

## [0.14.0] — 2026-12-18

M13, export: a project becomes a game that runs on another PC, as a folder to zip or a Windows installer, with everything in one compressed package file.

### Added
- Game packages: a whole game in one `.m2pak` file, with a table saying where each file starts and ends. Files are compressed with zstd one by one and unpacked in memory when the game reads them, never extracted to disk; every package is checked when it's opened, so a damaged or cut-off download is caught. The engine reads files from a package exactly as from a folder. (#293)
- Editor: `project.pack` packs the project's assets, scenes and shaders into `Builds/<name>.m2pak`; `project.setStartScene` picks the scene a game starts in, and `project.info` shows the project's settings. (#293)
- Meow2Player plays games: give it a package with `--package <file>`, or put one `.m2pak` beside it. The window takes the game's name, and the start scene runs with physics, scripts, sound and the game UI, drawn from its main camera and driven by the keyboard, mouse and gamepads. Without a game it opens an empty window and says why. (#295)
- `Meow2Packer <project folder>` packs a project from the command line, for builds and tests. (#295)
- Editor: File → Export game… makes a folder with the whole game, to zip and send to someone who has nothing installed: the game's own `.exe`, its package, the runtime files and, for a C# game, .NET beside it. It runs in the background with a progress bar and can be cancelled; exporting again keeps the game's settings and logs. The window warns when only a Debug player is there to ship. Agents use `project.export` and `project.exportState`; `Meow2Packer --export` does it from the command line. (#297)
- Windows installers: tick "Also build a Windows installer" in File → Export game… for one `.msi` that installs the game without an administrator, with Start menu and desktop shortcuts, an uninstaller, and updates that replace the older version. The game's version and publisher are kept in the project (`project.setGameDetails`); agents use `installer` on `project.export`, build servers `Meow2Packer --installer`. The PC that exports needs the WiX Toolset; players need nothing. (#299)
- Meow2Player: copy and paste in the game's input fields, through the system clipboard. (#297)

### Changed
- C# scripts are compiled when a game is packed, one assembly per script, so a packed game starts without compiling anything and never loads the C# compiler; a script that doesn't compile stops the pack with its errors. (#295)
- C# games look for .NET in their own `dotnet/` folder before the PC's. (#297)
- The editor's Play and Meow2Player share one engine `Game` module (the world, the renderer and the play session), so a game behaves the same in both. (#295)
- One script language per project: a project's scripts are all Lua or all C#, chosen when it's made and never changed. File → New project asks for it, and an older project asks once when it's opened. New scripts are made only in that language, Play runs only those, and scripts in the other one are listed as errors, never deleted. (#293)

## [0.13.0] — 2026-12-13

M12, game UI: a UI drawn over the game, made of entities, with text, images, layout, every common widget including text input, scrolling and drop-downs, rich text, and a regex engine for checking what players type.

### Added
- Game UI: a UI drawn over the game, made of entities with UI components, so it is saved in scenes, edited in the Inspector and built by agents. A `UiCanvas` scales with the screen from a reference resolution; `UiRect` places elements with anchors and a pivot; `UiImage` draws a texture or a colour, optionally 9-sliced; `UiText` draws crisp text at any size from distance-field fonts, with alignment, wrapping, outlines and shadows; `UiLayoutGroup` arranges children in rows, columns or grids. Drawn by the editor's game viewport and Meow2Renderer. (#287)
- Fonts: `.ttf` and `.otf` files in a project are font assets, cooked into distance-field atlases through stb_truetype; extra characters are set in their `.meta`. The engine's default UI font is Barlow Semi Condensed. (#287)
- Editor: Edit → Create UI (canvas, image, text, rect); fonts in the Assets dock; agents get `ui.create`, `ui.layout` and `font.info` over MCP. Scripts change text with `entity:setText` (C#: `Entity.SetText`). (#287)
- Game UI widgets: buttons, toggles, sliders and progress bars, clicked and dragged with the mouse or reached with the arrow keys, Enter and a gamepad's D-pad; colour tints for hover, press, focus and disabled. Scripts hear `onClick()` and `onValueChanged(value)` and use `uiValue`, `setUiValue` and `setInteractable` (Lua and C#). In the editor's Play the game view's UI responds; Edit → Create UI makes each widget with its parts, and agents press widgets with `ui.press`. (#289)
- Editor: Unity-style canvas editing. The toolbar's UI button (or F on a UI element) shows the game UI flat in the editor viewport, zoomed and panned; the Rect tool moves, resizes, re-pivots and re-anchors the selected element (Shift, Alt and Ctrl to keep proportions, resize around the centre and snap), and the Inspector has Unity's anchor preset grid. Agents get `ui.setRect`, `ui.anchorPreset` and `viewport.setUiView`. (#289)
- Input fields: click and type, with a blinking caret, selection by dragging, Shift + arrows or Ctrl + A, word jumps, Home and End, copy, cut and paste, Enter to submit and Escape to cancel. A field can take only numbers, a PIN or letters and digits, hide a password, cap its length, filter typed characters with a regex and check its whole text against another. Scripts hear `onTextChanged(text)` and `onSubmit(text)`. (#291)
- Scroll views: content clipped to a mask, scrolled by the mouse wheel, by dragging, by scrollbars and by moving the focus with the keys. Drop-downs: a list of options opened under a caption and picked with the mouse or keys; scripts hear `onValueChanged(index)` and change the options with `setOptions`. Sliders follow the mouse wheel, and any widget can name its up, down, left and right neighbours. (#291)
- Rich text: `<color=#ff8000>`, `<b>`, `<i>`, `<u>`, `<s>`, `<size=…>`, `<alpha=…>`, `<br>` and `<noparse>` in any text, as in TextMeshPro; bold and italic come from the same font. (#291)
- Regular expressions that can't hang the game: the engine's own regex runs in time proportional to the text whatever the pattern, so patterns from players and files are safe. Scripts get `regex.test`, `match`, `findAll`, `replace` and `split` (C#: `Meow2.Regex`), with named groups and `i`, `m`, `s` flags. (#291)
- Editor: Edit → Create UI makes input fields, scroll views and drop-downs with their parts; the game view in Play takes typed text, the wheel and the clipboard. Agents get the new `ui.create` kinds and `regex.test` to try a pattern. (#291)

## [0.12.0] — 2026-12-06

M11, audio: music, effects and 3D and 2D sounds on entities, played when the game starts or from scripts, mixed through buses with fades, ducking and effects, heard in the editor's Play.

### Added
- Sound, on miniaudio: give an entity an `AudioSource` (a sound, its bus, volume, pitch, loop, whether it starts with the game, and for 3D sounds the distances it fades over) and it plays when the game starts; 3D sources are placed where their entity is and followed as it moves, heard from an `AudioListener` (or the main camera). Sounds mix into the master, music, effects and ui buses, whose volumes are in the editor's Settings. `.wav`, `.mp3`, `.flac` and `.ogg` files are sound assets: small ones are decoded once, large ones (music) streamed as they play, changeable per sound (`sound.setSettings`). (#283)
- Scripts play sound: `self.entity:playSound()`, `stopSound`, `setSoundVolume` with fades, and `audio.play(sound, { bus = "ui", volume = 0.5, at = entity })` for one-shots, plus bus volumes for a game's sound settings; the same in C# (`Entity.PlaySound()`, `Audio.Play(sound, new Record { { "volume", 0.5 } })`). (#283)
- The editor plays sound in Play and pauses it with Pause; double-clicking a sound in the Assets dock plays it, and the Inspector's sound field lists the project's sounds by path. Agents get `sound.info`, `sound.setSettings`, `sound.preview`, `sound.stopPreview` and `audio.state` over MCP. (#283)
- Mixing: a `voice` bus for dialogue; buses fade (`audio.fadeBus("music", 0, 2)`), duck under another bus (music lowered while a voice plays) and run effects: low-pass, high-pass, echo and reverb. Each bus's ducking and effects are scene settings (`MusicBus`, `VoiceBus`, … in the Scene settings dock and the `.m2scene`), and scripts change them while the game runs (`audio.setBusMix("effects", { lowPass = true })`). (#285)
- Variation: sound groups (`.m2soundgroup`, made from the Assets dock and edited in their own window) play one of several sounds each time, at random, never the same twice, in order or shuffled; an `AudioSource` (and `audio.play`) can vary each play's volume and pitch. A scene's random picks repeat for the same seed. (#285)
- 2D sound: in a 2D scene, sources are panned by how far left or right of the listener they are and fade with their distance in the plane, not with the camera's distance from it. (#285)
- The editor's Audio dock shows every bus (volume, level, ducking, effects) and every voice playing; a selected `AudioSource` shows its near and far ranges in the viewport. Agents get `soundGroup.create`, `soundGroup.info` and `soundGroup.set`, and `audio.state` reports the buses' mixes and the voices. (#285)

### Fixed
- A script's physics callback no longer gets an entity that an earlier callback of the same step destroyed: it gets nil (C#: `Entity.None`), as for any entity that's gone. (#283)

## [0.11.0] — 2026-12-06

M10, scripting: gameplay scripts in Lua and C#, side by side, with physics, events and properties, run and reloaded by the editor's Play.

### Added
- Scripts in Lua: give an entity a `Script` component, list `.lua` scripts in it, and the editor's Play runs them: `onStart` once, `onFixedUpdate` every fixed step before the physics, `onUpdate` every frame, and `onDestroy` at Stop. Each entity gets its own instance (`self`, with `self.entity`), and scripts find, create, move, re-parent and destroy entities, read and write any component's fields by name, read keys and the mouse, and log. Save a script while playing and it reloads within half a second, keeping each instance's state. Errors name the file and line, stop only the instance that raised them, and are listed by `play.state` for agents. Right-click in the Assets dock → Create script (or `script.create`) writes a template, and double-click opens it in your text editor. Scripts can't reach files or the OS (#277).
- Scripts use the physics and share code: push bodies with `addForce`, `addImpulse` and `setVelocity`, read `velocity()`, cast rays and find what's around a point (`physics.raycast`, `physics.overlapSphere`, and `physics2d` for 2D), and hear `onCollisionEnter`/`Exit` (with the contact point and normal) and `onTriggerEnter`/`Exit` on both entities. A script's plain values (numbers, flags, texts, lists of numbers) are properties: the Inspector shows them under the Script component with their defaults, and an edit sets that entity's own value, saved in the scene as `name=value` text, undoable and bold with a reset button (`script.describe` lists them over MCP). `require("lib/util")` runs another Lua file once, relative to the requiring script, and saving it reloads the scripts that use it (#279).
- Scripts in C#: a `.cs` script is a class deriving from `Meow2.Script`, with the same lifecycle (`OnStart`, `OnFixedUpdate`, `OnUpdate`, `OnDestroy`), physics callbacks and API as Lua, in PascalCase (`Entity.SetPosition(...)`, `Input.IsDown("W")`, `Physics.Raycast(...)`), and C# and Lua scripts run side by side, even on one entity. Its public fields are properties, edited per entity in the Inspector like Lua's. Saving it while playing recompiles it and keeps each instance's field values; compile errors name the file, line and C# error code. Right-click in the Assets dock → Create C# script (or `script.create` with a `.cs` path) writes a template. It needs the .NET 10 SDK to build and the .NET 10 runtime to run; C# scripts aren't sandboxed, so only run ones you trust (#281).

## [0.10.0] — 2026-12-05

M9, 2D: sprites, tilemaps you paint, 2D scenes and 2D physics on Box2D with joints and a platformer character, all in the editor.

### Added
- Parallax layers for 2D games: give an entity a `Parallax2D` and its sprites and tilemaps, with everything under it, move at their own speed as the camera moves: a factor of 0 stays with the camera (a sky), between 0 and 1 drifts slower than the world (far hills), above 1 rushes past (a foreground). A repeat width or height draws the layer again and again, so one strip of clouds or hills never runs out. The game viewport and Meow2Renderer apply it; the editor viewport shows layers where you placed them, so you can edit them, and `cameraX`/`cameraY` say where the camera is when they line up as placed. It's in scene files, the Inspector and MCP (#275).
- 2D joints and a 2D character: `Joint2D` holds a 2D body to another or to the world (fixed, hinge with angle limits, slider along an axis with limits, distance as a rod or a rope), and `CharacterController2D` makes an entity a platformer character that walks, jumps, climbs low steps, stops at slopes too steep to walk, slides off them, rides moving platforms, lands on one-way platforms and pushes crates. In the editor's Play, A and D (or the arrows) walk a `playerInput` character and Space jumps; a selected one shows its capsule, and a selected joint its anchor, axis and what it's tied to. For code, `PhysicsWorld2D` gains `createJoint` and `createCharacter`/`moveCharacter` (#271).
- 2D scenes: F frames the selected sprite or tilemap (and what's under it), and a 2D scene opens framed on its sprites. The grid now shows in 2D scenes too, on the XY plane they play in, with the X axis red and the Y axis green, in the 2D view and in 3D; its cells follow the zoom (#269).
- Selected sprites and tilemaps get the same orange outline as selected 3D objects in the editor viewport, around each sprite's whole rectangle (and a tilemap's filled cells), so you can see what you picked in a 2D scene and how big it really is. Selecting a parent outlines the sprites under it, as it does for models. The outline is also twice as thick (4 pixels) and rounded at the corners, for meshes too (#267).
- Paint tilemaps: Window → Tile palette shows the selected Tilemap's tiles. Pick one and drag over the map in the editor viewport to paint it, click with Fill to flood a region, drag with Erase to empty cells, and Ctrl + click to pick up a tile from the map. The cell under the cursor is outlined, each stroke is one undo step, and it works in the 2D view and in 3D. Agents paint the same way with `tilePalette.set`, `tilemap.setTiles` and the new `tilemap.floodFill` (#265).
- Drag numbers in the Inspector: press on a number box (a position's X, Y or Z, an angle, a colour, any number) and move the mouse left or right to change it, live in the viewports; letting go is one undo step. Shift is faster, Alt finer, Escape puts it back, and a plain click still lets you type. Agents get the same with `component.setField`'s new `preview` and `from` (#264).
- 2D scenes in the editor: the toolbar's new 2D button turns the flat front view off, so the camera orbits and flies as in a 3D scene and the gizmo moves things in depth too; switching keeps what the view shows. Clicking a sprite or a tile in the editor viewport selects it (a tile selects its tilemap), see-through pixels let the click through to what's behind, and clicking again steps back through overlapping sprites. A perspective main camera gives parallax: background layers set back in Z move more slowly as the camera moves. Agents switch the view with `viewport.set2DView` (#261).
- Tilemaps: a `Tilemap` draws a whole grid of tiles from one tileset (tile size, spacing, map size, cell size, tint, sorting and filter), as cheaply as sprites. Give it a `Collider2D` with the new `tilemap` shape and its solid cells become smooth outlines that bodies slide along without catching on the seams. Agents set cells with `tilemap.setTiles`, `tilemap.fill` and `tilemap.resize` and read them with `tilemap.get`, each change one undo step. `Collider2D` also gains `polygon` and `chain` shapes with their points, and the Inspector edits number-list fields (#259).
- 2D scenes: File → New 2D scene starts a scene in the XY plane, seen from the front through an orthographic camera, with a background colour instead of the sky. The editor viewport pans with a middle or right drag and zooms with the wheel, and the gizmo moves, turns and scales things in the plane. Any scene can be switched between 3D and 2D in Scene settings, and Meow2Renderer draws 2D scenes too. `RigidBody2D` and `Collider2D` (box, circle, capsule; one-way platforms and sensors) make Play run 2D physics, with the same rules as the 3D components, and the selection's 2D colliders are outlined. Agents start one with `scene.new` and `"mode": "2d"` (#257).
- Sprites: give an entity a `SpriteRenderer` and pick a texture, and it's drawn as a flat picture in the editor's viewports and Meow2Renderer. Draw part of a texture (an atlas), tint it, set its size in pixels per unit and where its origin is, flip it, and put it in front of or behind others with a sorting layer and order; `nearest` keeps pixel art crisp. A `SpriteAnimation` plays a sprite sheet (a grid of frames, at your speed, looping or not), and 9-slice mode stretches a panel to any size while keeping its corners. Sprites blend over each other back to front, 3D objects in front of them hide them, and they show at their texture's colour whatever the scene's exposure. Both components are in scene files, the Inspector and MCP (#255).
- 2D physics for 2D games: rigid bodies on Box2D 3.2 behind the engine's own `PhysicsWorld2D`, the 2D twin of the 3D physics. Circles, boxes, capsules, polygons, line segments and compounds; chain shapes for terrain, which bodies slide along without catching on the seams; one-way platforms you jump up through and land on; collision layers; forces, torque, impulses, kinematic moves and fixed rotation for platformer characters; ray, shape-cast and overlap queries; and contact and sensor events, one begin and one end per pair of bodies. It runs on the engine's job threads, gives the same results on every machine and thread count, its memory shows up as "Physics", and `MEOW2_PHYSICS2D_BACKEND=None` builds the engine without it. Scene components and the editor follow (#253).

### Changed
- Big 2D levels draw much faster: each camera now draws only the sprites and tiles it can see, and a tilemap's tiles are built once and kept until you paint, move or retexture it, instead of every frame. On a level of 87 000 tiles and 20 000 sprites, sorting and uploading drop from 5.7 ms and 8.6 MB per viewport each frame to well under a millisecond and 44 KB; the editor and Meow2Renderer both use it (#273).

### Fixed
- With both the editor and the game viewport open, sprites in the editor viewport were drawn with the game camera's view (both viewports shared one sprite buffer per frame); each viewport now draws its sprites with its own camera (#261).

## [0.9.0] — 2026-11-29

M8, physics: rigid bodies, joints, terrain and a walking character on Jolt Physics, played in the editor.

### Added
- Characters that walk: give an entity a `CharacterController` and it becomes a capsule that walks up steps and gentle slopes, slides along walls, rides moving platforms and jumps. Tick "player input" and, in the editor's Play, W, A, S and D walk it where the main camera looks and Space jumps; games drive it with `PhysicsScene::setCharacterInput()`. Joints hold bodies together or to the world: `fixed`, `hinge` (doors, with limits in degrees), `slider` (drawers) and `distance` (ropes), as a `Joint` component. Terrain: a `heightField` Collider turns a grayscale texture into static ground of the size you give it. The selection shows characters as their capsule and joints as yellow lines, and all three are in the Inspector, scene files and MCP (#249).
- Materials you make yourself, as in Unreal. Right-click in the Assets dock to create a material (`.m2material`) or an instance of one: an instance takes everything from its parent and changes only what you override, so one master material can have many variations. Double-click a material to open its editor, with a preview sphere and a row per value (colours, metallic, roughness, normal map, occlusion, emissive, alpha, double-sided), each a number or a texture. Give an entity's mesh a material per slot in the Inspector, and the viewports show edits at once. Double-click a texture to open the texture viewer: channels, mip levels, zoom and pan, size and memory, and import settings (colour, data or normal map; compression; mipmaps) saved with the texture. Every edit can be undone, and agents get the same over MCP (`material.*`, `texture.*`, `mesh.slots`, `asset.open`). Meow2Renderer draws the material overrides too (#247).
- Physics in the engine: rigid bodies on Jolt Physics 5.7 behind the engine's own `PhysicsWorld`, so the library can be swapped later (Box3D) without touching games. Static, kinematic and dynamic bodies with spheres, boxes, capsules, convex hulls, meshes and compound shapes; collision layers; forces, impulses and kinematic moves; ray, shape-cast and overlap queries; and contact and sensor events, one begin and one end per pair of bodies, in the same order on every run. It runs on the engine's job threads, its memory shows up as "Physics", and `MEOW2_PHYSICS_BACKEND=None` builds the engine without it (#238).
- Physics in scenes and the editor: give an entity a `Collider` (box, sphere, capsule or its mesh) and a `RigidBody`, and press Play (Ctrl+P) to watch it fall, roll and stack; Stop puts the scene back exactly as it was. Colliders follow Unity's rules: one without a RigidBody is static, a RigidBody takes its children's colliders as one body, and scaling an entity scales its collider; mesh colliders are exact on static objects and a convex hull on moving ones. Undo and saving are off while playing. The selected entities' colliders are drawn as green lines, both components are in the Inspector and scene files, and agents get `play.start`, `play.stop` and `play.state` over MCP. Bodies can also be given a mass instead of a density (#245).
- Meow2Editor: Pause (Ctrl+Shift+P) freezes a playing scene so you can look around and inspect it, and press it again to carry on; Play, Stop and Pause are now icon buttons, with Stop and Pause lit red while on. Agents get `play.pause` and `play.resume` (#245).

### Changed
- Meow2Editor: the text is a quarter smaller (7.5 points instead of 10), so more of the hierarchy, the Inspector and the console fits on screen (#245).
- Scenes and models open faster: a model's textures are decoded and mipmapped on every job thread instead of one after another. Sponza opens in about 1 s instead of 5.5 s in a Debug editor; Meow2Renderer gets the same (#245).
- Meow2Editor: new scenes start in daylight (the sun 55° high behind the main camera, exposure 2.5) instead of looking like dusk; scenes you saved keep their own light (#239).
- The roadmap gains a 2D milestone (M9: Box2D physics, sprites and tilemaps, 2D projects), so Scripting, Audio, Game UI, Export, Advanced rendering and Platforms move to M10–M15 (#238).

### Fixed
- Meow2Editor's texture viewer responds at once: switching channels (R, G, B, A) or mip levels took about 2 seconds on a 2048 × 2048 texture in a Debug editor, because every change made a full-size PNG of the texture and read it back. The viewer now keeps the mip's pixels and only re-colours them, about 25 ms a change (#251).
- The ThreadSanitizer CI job no longer fails at random while cooking shaders: a false race report from inside the prebuilt DXC library is suppressed, and the cook step now gets the same TSan settings as the tests (#245).
- Meow2Editor's docks can be dragged to other places again: a docked panel that shares tabs had no title bar left to drag and its tab couldn't be pulled out, so it couldn't move at all. Now you drag a tab to move that panel, or a title bar to move the whole group (#245).
- Meow2Editor's Hierarchy and Assets docks show a fold arrow on every row with children (the theme had hidden them, so a folded entity looked like one without children), and rows you fold stay folded when the scene changes instead of opening again (#245).
- Meow2Editor no longer opens with its title bar above the screen, where the window couldn't be moved: a saved position too close to the top is moved down for the title bar, and headless runs (`--headless`) no longer save their hidden window's position and dock layout over yours (#241).
- A job-system test no longer fails at random on a busy machine: it waits for a second thread to take part instead of hoping one does (#243).

## [0.8.0] — 2026-11-26

### Added
- Meow2Editor has an MCP server, so AI agents such as Claude Code can build scenes in it: every editor command is a tool (create and edit entities, set component fields, save, undo, capture a frame), and `viewport_screenshot` lets the agent see the editor or game view. Start the editor with `--mcp`, then Help → Copy MCP setup gives you the line to connect Claude Code. The server listens on 127.0.0.1 only, needs this run's token, and refuses requests from web pages; both the current and the 2026-07-28 MCP protocol are served. With `--headless` the editor runs without a window (the viewports draw offscreen), and the new `app.quit` command closes it (#235).
- Meow2Editor captures a frame (F9, or the Render graph dock beside the console): the frame's render graph as a node graph (passes, what each reads and writes, wires coloured by kind), and any texture as a pass left it, shown as a picture with channel and range controls. Every step is a command AI agents can run, and they can fetch the picture as a PNG. The capture now lives in the engine, shared with Meow2Renderer (#233).
- Meow2Editor gets the Renderer's rendering debug tools for its viewport, in a Debug dock: every debug view (normals, UVs, base colour, overdraw, shadow cascades, …), wireframe over the scene or alone, frozen culling with its view volume drawn, and the ground grid (on by default); the game view keeps showing the game. Cameras show as wireframe cameras in the editor viewport, so they're no longer invisible: click one to select it, and a selected camera shows what it sees. Other objects nothing draws can get icons the same way later. A Stats dock shows frame time and FPS with a graph, the GPU and its memory, the scene's counts and memory per tag. The choices are saved, and each is a command AI agents can run too. The debug tools now live in the engine, shared by both apps (#231).
- Meow2Editor, from your feedback: a view-axis gizmo in the editor viewport's corner (click an axis to look from that side); move gizmo squares to drag along two axes at once; thicker, solid gizmo handles and an orange slice showing a turn while rotating; double-click an entity in the Hierarchy to frame it (F frames the selection), standing far enough back to see all of it; a Scene settings dock (File → Scene settings…) for the sun and exposure; Unity-style projects (File → New project…: Assets/, Scenes/ and a project file; imports go in Assets/); the Assets dock shows textures and shaders too, with the engine's asset icons; models and textures edited on disk reload while the editor runs; the Inspector shows each entity's ID under its name and has a search field to add components (#229).
- Meow2Editor moves, turns and scales the selected entity with gizmos in the viewport: arrows, rings and boxes (W, E, R or the toolbar), along the world's axes or the entity's own, with snapping from the toolbar or by holding Ctrl (steps in Settings). A drag is one undo step, and agents get the same through the new `entity.setTransform` command. Docks stacked as tabs now show their tabs on top (#229).
- Meow2Editor selects by clicking in the viewport: a click picks what's under the cursor on the GPU (alpha cutouts respected), a second click at the same spot selects what's behind it, Ctrl + click adds or removes, and a click on nothing clears the selection. Selected objects get an orange outline in the editor viewport, also through what stands in front of them, and not in the game view. Orbiting the editor camera now takes Alt + left drag (as in Unity), so a plain click is free to select (#227).
- Meow2Editor edits scenes: a Hierarchy dock (the entities as a tree: select, rename with F2, drag to re-parent, create) and an Inspector dock (the selected entity's components, with an editor per field: numbers, vectors, colours, drop-downs, rotations as Euler angles that stay as typed; add and remove components). Edit → Create entity, Duplicate (Ctrl+D) and Delete (Del). Every edit can be undone, a deleted entity comes back with its ID and children, and each one is a command AI agents can run too (#225).
- Meow2Editor works on a project folder and opens and saves scene files (`.m2scene`), the same ones Meow2Renderer writes: File → New, Open, Open recent, Save, Save as, Open project folder and Import model, an Assets dock listing the project's scenes and models (double-click to open or import), the scene's name and a `*` for unsaved changes in the title, and a Save / Discard / Cancel question before anything would be lost. The editor reopens the last scene at start, and the scene's sun and exposure light the viewports. Every step is a command, ready for AI agents (#223).
- Scene files (`.m2scene`): scenes saved as TOML text that merges in git (one block per entity, in a fixed order), with a version per component, migrations to read older files and write for older builds, components the app doesn't know kept unchanged, and renamed components still found. Components describe their fields once, for files now and the editor's inspector and AI agents later. A model's meshes keep stable IDs in its `.meta`, so scenes can name them. Meow2Renderer opens `.m2scene` files and saves the open model or scene as one (SAVE AS .M2SCENE), with the sun and exposure in the scene's new `Environment` (#219).
- The GPU scene keeps its instances in a persistent GPU buffer with stable slots, as Unreal's GPU Scene does: each frame only the objects that changed are uploaded (one record for one moved object, whatever the scene's size) and a compute pass writes them into place, with every instance's previous transform kept beside it. Updating instances no longer needs the GPU to be idle, and the camera is subtracted on the GPU, so far-away positions keep their precision. A scene can now be drawn from several cameras in one frame (`GpuScene::addView()`), each with its own culling, G-buffer and shadow maps, ready for the editor's two viewports (#213).
- `MEOW2_MSVC_MP`: compile with MSVC's `/MP` in Visual Studio solutions, so each project's files build in parallel (off by default) (#207).
- The Windows CI and release builds can be kept on some of the PC's processors: set `MEOW2_CPU_AFFINITY` (a hex mask, e.g. `FFFF0000`) in the runner's `.env` file (#207).
- Windows can open without taking keyboard focus (`WindowDesc::focusable`, `window.focusable` in the config), and `Platform::displays()` lists the desktop's displays. The GPU tests that need a real window now open it this way, on a secondary display when there is one, so they no longer interrupt whoever is using the PC (#209).
- Meow2Editor: every action is now a command with a JSON parameter schema, run through one registry with one undo/redo history, ready for AI agents over MCP. The editor gains a log console dock (only the level coloured, level and text filters, copy), a settings window for its preferences in `Meow2Editor.toml`, a File/Edit/Window menu and a toolbar (Save, Undo, Redo, Settings) (#211).
- Meow2Editor draws the scene: an editor viewport in the middle with orbit and fly cameras (right drag flies, F frames the scene) and a Game dock that shows the scene through its main camera, with a render-scale drop-down (100, 75, 50, 25 %) that draws the game smaller and scales it up for less GPU load. A viewport that can't be seen draws nothing, keyboard and mouse reach a viewport only while it has focus (physical keys, so WASD works on any layout), and the dock layout is kept between runs. Until scene files arrive the editor shows a small test scene. New for every app: a `Camera` component with a main camera, and the orbit and fly camera rigs in the engine (#215).

### Changed
- Meow2Editor's Inspector shows components as cards that fold, with compact number fields and X/Y/Z letters, and can't be made so narrow that the scroll bar covers the fields; the console wraps long lines. Scenes keep the sun and exposure as scene settings (`[settings.Environment]` in the file) instead of on an Environment entity; older files are converted when read. Whether something moves is the transform's mobility only (MeshRenderer's `movable` is gone; older files are upgraded) (#229).
- Meow2Editor's Inspector shows mesh and parent fields as drop-downs of names ("Sponza: mesh_12", entity names) instead of IDs (#229).
- Meow2Editor: a dock stacked with others as tabs no longer shows its own title bar above the tab that already names it (#229).
- The roadmap: M7, the Editor, is planned in six steps (commands and undo, an editor and a game viewport with a faster GPU scene, scene files and an asset browser, gizmos and picking, the Renderer's debug tools in Qt, MCP for AI agents), M13 gains inferred static or movable objects, and Audio becomes M10, after Scripting; Game UI, Export, Advanced rendering and Platforms move to M11–M14 (#201).

### Fixed
- Meow2Editor builds on Linux again: a float multiplied by a double in the camera icon click failed the GCC and Clang builds (#233).
- Meow2Editor: typing a letter with the Hierarchy focused no longer jumps to an entity named with it, so W/E/R and F work there; a double-click no longer renames (F2 does) (#229).
- Meow2Editor: flying the camera with the right mouse button moves forward (W) and up (E) again; the gizmo's W/E/R keys now step aside while the camera flies (#229).
- Meow2Editor no longer feels choppy: its frame timer ran on the Windows timer tick (frames every 15 or 31 ms, at most 60 a second); frames now follow the display's refresh rate, and gizmo drags no longer rebuild the Hierarchy and Inspector every frame (#229).
- Meow2Editor: scrolling over a panel no longer changes the values under the mouse; the wheel edits a spin box, drop-down or slider only while it has focus (#229).
- Meow2Editor's File → Import model… works for a model outside the project folder (such as the Khronos samples): it's copied into the project with its folder, then imported, instead of failing with "'' isn't a path inside the project" (#225).
- Meow2Renderer's Render graph window lays the passes out from top to bottom (each dependency level a row, wide levels wrapped) instead of in one long line to the right, so the nodes no longer stretch far off the window (#221).
- Meow2Editor no longer stops on an assertion ("A swapchain can't be resized while a frame is recording") when it starts or a viewport changes size: a viewport's swapchain is now resized before the frame begins (#217).
- Meow2Renderer's Render graph window no longer flickers while the camera moves: the passes that redraw the cached static shadows stay in the graph every frame, shown dimmed as "(cached)" when they don't run (`GraphPass::skipped`) (#206).

## [0.7.0] — 2026-11-14

### Added
- Shadows from the sun: cascaded shadow maps (four cascades, 2048 × 2048 each) with soft edges, in both forward and deferred shading. Objects that never move are drawn into a cached shadow map only when something changes (the sun turns, the camera travels far, a static object moves); moving objects, such as what a glTF animation drives, are drawn every frame. Meow2Renderer has a SHADOWS setting, a Cascades debug view, and counts cache redraws in its Stats window; the golden images now include shadows (#203).
- RHI: depth-only passes and pipelines, with no colour target (#203).
- Deferred shading: opaque surfaces are drawn into a G-buffer (albedo, normal, material, emissive) and lit once per pixel by a Lighting pass that rebuilds each pixel's position from depth. It's the default; DEFERRED in Meow2Renderer's Settings switches back to forward shading, and both draw the same image (the golden images check both) (#199).
- Meow2Renderer: a Position debug view, the positions deferred lighting rebuilds from depth as 1 m colour bands, made by a debug-only pass that runs only while it's shown; its button has a dotted outline (#199).
- Meow2Renderer's Render graph marks debugging passes and the textures only they make with dashed lines, so what belongs to the game's frame stands apart (#199).
- Meow2Renderer screenshots: PrintScreen (or `renderer.screenshotAtFrame`) writes the window's own pixels to a PNG, read back from the GPU (#199).
- RHI: up to four colour targets in one pass, and reading back a swapchain image, on Vulkan and D3D12 (#199).
- Meow2Renderer draws an infinite grid on the ground (y = 0), worked out in a compute pass: the X axis red, the Z axis blue, cells in powers of ten that follow the camera's height, hidden behind geometry and faded far away. GRID in the Settings window turns it off (#197).
- Meow2Renderer: freezing culling also draws the frozen camera's view volume in yellow lines through the scene, so flying out shows what it sees; SHOW FRUSTUM hides it (#197).
- RHI: line-list pipelines (`PrimitiveTopology::Lines`) on Vulkan and D3D12, for debug lines (#197).
- Golden-image tests: the 25 suggested Khronos samples are drawn as Meow2Renderer first shows them, on Vulkan and Direct3D 12, and compared with approved images, so a change that alters how a scene looks fails a test. A failure saves what was drawn and a difference image; `MEOW2_UPDATE_GOLDENS=1` writes new candidates for review (#195).
- PNG writing (stb_image_write), for golden images and later screenshots (#195).
- Meshlets: on GPUs with mesh shaders, scenes are drawn in small clusters of up to 124 triangles, and clusters outside the view or facing away are skipped before their vertices are shaded; other GPUs draw as before, and both give the same image. Meow2Renderer's Settings window turns it on and off (MESHLETS), its Stats window shows how many meshlets and triangles were drawn, and its Debug window has a Meshlets view (#193).
- glTF meshes are reordered for the GPU when a model loads (meshoptimizer): repeated vertices merged, triangles ordered for the vertex cache and to reduce overdraw (#193).
- RHI: mesh pipelines (task and mesh shaders) with direct and indirect dispatches, on Vulkan (`VK_EXT_mesh_shader`) and D3D12; optional, reported per GPU (#193).
- Meow2Renderer can show what each step of the frame does: a Render graph window with the frame's passes as a flow (click one to watch the textures it writes, live, in a small window), F9 to capture a whole frame in memory and browse every texture as each pass left it, and a Debug window with 19 views (triangles, overdraw heat map, depth, normals, UVs, mip levels, each material channel, lighting only, …), wireframe on top or alone, and frozen culling (#191).
- Meow2Renderer: a Console window with every log line (filters by level and text, copy, follow), a Settings window for the debug tools and start-up options that saves to the config at once, and window positions kept between runs (#189).
- Meow2Renderer: orbit and fly (noclip) cameras, the glTF file's own cameras, and its animations played on the scene, so animated cameras and objects move; `renderer.camera`, `renderer.sceneCamera` and `renderer.animation` pick them at start (#189).
- glTF textures are compressed to BC7 (colour, data) and BC5 (normal maps) with DirectXTex: a quarter of the GPU memory. Cooked textures are saved as `.m2texture` files in a cache, so only a model's first load compresses; `renderer.compressTextures` turns it off. Texture transforms (`KHR_texture_transform`: offset, rotation, scale) are drawn (#185).
- A physically based sky (Sébastien Hillaire's method): blue by day, red and orange at sunset, the sun's disc, the ground below the horizon. The scene is lit by it: smooth metals reflect the sky, rough ones a blur of it, and everything gets soft light from all around; sunlight reddens as the sun sets. Meow2Renderer's Stats window has sliders for the sun (#181).
- A new look for Meow2Renderer and Meow2Editor: pure black with one red accent, square panels with red corner brackets, uppercase headings, Barlow Semi Condensed for the UI and Consolas for numbers and logs. Each app has a red cat icon; the editor's carries an E badge, the renderer's an R. Icons for asset types are ready for the editor's asset browser (#179).
- glTF materials drawn with metallic-roughness PBR on Vulkan and D3D12: normal maps (tangents from the file or generated), metallic, roughness, occlusion, emissive and vertex colours, lit by a sun and a sky/ground ambient with a neutral tone curve. Textures get mipmaps and the file's sampler settings; double-sided materials, mirrored nodes and alpha-blended materials (sorted back to front) draw correctly (#177).
- Meow2Renderer has a Dear ImGui shell: a Scenes window to open any Khronos sample (fetching it on the spot) or any `.gltf`/`.glb`, and a Stats window with frame times, the GPU, memory per tag and the open scene's size, plus buttons to switch backend and capture a frame. F1 hides it (#173).
- RHI: scissor rectangles, alpha blending, and a barrier between passes that draw to the same swapchain (#173).
- glTF 2.0 import: `.gltf` and `.glb` files open in Meow2Renderer (`--set renderer.scene=Duck`, or a path) with their node tree, meshes and base colour textures, converted to the engine's left-handed space, on Vulkan and D3D12. `cmake -P cmake/FetchGltfSample.cmake <Model>` downloads Khronos sample models on demand (#170).

### Changed
- Meow2Renderer's windows are translucent: the scene shows through them, and text stays readable (#199).
- Meow2Renderer's Render graph window is a node graph: each pass a node with its inputs and outputs as labelled pins, wires between pins coloured by kind (colour texture, depth, buffer, indirect arguments), ordered so wires cross less. Labels no longer overlap, also with the wireframe overlay on. Clicking a texture's pin shows it in the Pass window; clicking a buffer's lists every pass that writes and reads it. Right-drag pans. The Frame capture window uses the same graph (#197).
- Meow2Renderer's Debug window shows every view as a button, grouped, with the active one highlighted, instead of a drop-down (#197).
- The scene is drawn in high dynamic range and tone mapped in its own pass, before the UI; opaque surfaces, the sky and transparent ones are separate passes (#191).
- Window sizes follow display scaling in every app (the size at 100 %), and a new window takes 80 % of the screen instead of 1920 × 1080; a window too big for its screen is shrunk to fit (#191).
- Meow2Renderer: Fetch only downloads a sample; .GLTF and .GLB buttons beside each downloaded one open that version. Every window but the console is a tab of one panel on the left (#191).
- Vulkan GPUs need wireframe fill (`fillModeNonSolid`), which every desktop GPU has (#191).
- Roadmap: M7 is now the Editor (with scene files, moved out of M6), M8 Physics, M9 Scripting (new), M12 Advanced rendering and M13 Platforms; meshlets move into M6 (#189).
- Meow2Renderer's UI text is smaller, and its figures in Consolas no longer look larger than the labels (#181).
- Meow2Renderer's camera starts in front of a glTF model (on +Z, which glTF models face) instead of behind it, and the default sun lights the front (#177).
- Roadmap: M6 is now "glTF scenes and Meow2Renderer", with the old M7 merged in and stopping at PBR; a new milestone (now M12) holds advanced rendering (#170).
- Vulkan GPUs need BC texture compression (`textureCompressionBC`), which every desktop GPU has (#185).
- Vulkan GPUs need `shaderDemoteToHelperInvocation`, for `discard` in shaders (#170).
- Every app opens at 1920 x 1080 (1080p) by default instead of 1280 x 720; a size saved in the app's config still wins (#176).

### Fixed
- `ctest -L` found nothing for a test suite's second label (`visual`, `windows`): only the first label was kept (#195).
- Rotated texture transforms (`KHR_texture_transform`) turned the texture the wrong way; Khronos' TextureTransformTest now passes (#195).
- Meow2Renderer framed models only a few millimetres across from too far away (MetalRoughSpheresNoTextures) (#195).
- The console window showed some characters wrongly on Windows (`→` as `ΓåÆ`); it now uses UTF-8 (#191).
- Meow2Renderer: the fly camera's keys stopped working after clicking any window (#191).
- Meow2Editor opened bigger than the screen at 125 % or 150 % display scaling (#191).
- Direct3D 12: two pipelines that differed only in fill mode, depth test or blending could load each other from the pipeline cache (#191).
- Builds no longer fail when a server hiccups while configure downloads DXC or the Agility SDK: downloads are retried, and can be kept in a cache folder (`MEOW2_DOWNLOAD_CACHE`), which the Windows CI runner uses (#184).
- Specular highlights and the order of transparent objects in Meow2Renderer used the scene origin instead of the camera's position (#181).
- Meow2Renderer: the mouse lines up with the ImGui buttons on a scaled display (125 %, 150 %), and the UI is drawn at the display's scale (#176).

## [0.6.0] — 2026-11-07

### Added
- Switch between Vulkan and Direct3D 12 while the app runs, on the same window: F10 in Meow2Renderer. Everything on the GPU is made again from what the engine kept on the CPU, and a switch that fails goes back to the backend that was running (#168).
- Direct3D 12 backend: everything Vulkan does, from the bindless heap to GPU-driven drawing, passing the same tests. It ships Microsoft's DirectX 12 Agility SDK runtime in a `D3D12` folder, so it works on Windows 10 as well as 11. Meow2Renderer picks the backend with `--set rhi.backend=d3d12` (#166).
- A lost GPU device (a crash or driver reset) is logged with what the driver knows: DRED on D3D12, `VK_EXT_device_fault` on Vulkan where the driver has it (#166).
- Render graph: automatic barriers and passes recorded in parallel on jobs. GPU-driven drawing: compute frustum culling, indirect draws with a count buffer and vertex pulling. Meow2Renderer draws about 100,000 cubes this way (#164).
- `rhi.renderDoc`: Meow2Renderer loads RenderDoc itself, and F11 captures a frame and opens it in the RenderDoc window (#162).
- Frame infrastructure: `FrameArena`, `UploadRing`, `ReadbackQueue`, `OffscreenTarget`, a `FramePacket` with an `extract` phase in the game loop, command lists recorded on several jobs at once, pass markers, Tracy GPU zones, GPU memory stats per tag, and frame capture from inside the app when launched from RenderDoc (F11 in Meow2Renderer) (#160).
- RHI: buffers, textures, samplers, a bindless heap, explicit barriers, graphics and compute pipelines with a cache on disk, and `PipelineLibrary`, which rebuilds pipelines when a shader is reloaded. Meow2Renderer draws a triangle whose vertices come through the heap (#158).
- RHI: `IRhiDevice`, `IRhiSwapchain` and `IRhiCommandList`, typed handles, and a Vulkan 1.3 backend that picks a GPU, reports what an unsuitable one is missing, and drives several swapchains. Meow2Renderer now clears its window through it (#156).

### Changed
- Roadmap: M5 (the RHI) is done (version 0.6.0) (#168).
- `PipelineLibrary` and `GpuScene` take a `RenderDevice` instead of an `IRhiDevice` (#168).
- Docs: `techstack.md` keeps decisions and rules, with implementation detail in the wiki; M5 is planned as a feature table; agents group related features into larger PRs (#154).

## [0.5.0] — 2026-11-06

### Added
- Shaders: hot reload recompiles a shader on a job when its source, `.meta` or includes change while an app runs; a broken edit keeps the old shader and reports file and line (#150).
- Shaders: the bindless contract every shader follows, with one binding layout for the whole engine and structs compiled by both C++ and HLSL so they can't drift apart (#148).
- Shaders: a normal build cooks everything in `shaders/` with the new `Meow2ShaderCompiler` tool, and a shader that doesn't compile fails the build with file and line (#146).
- Shaders: cooking turns a source and its `.meta` into a `.m2shader` holding every variant, skipping shaders whose source, includes or settings haven't changed; games load these with no compiler (#144).
- Shaders: a shader's entry points, macros and permutation options are declared in its `.meta` file; code picks a variant by name, and a misspelt option is an error (#142).
- Assets: an asset manager with stable IDs in `.meta` files next to each source, so moving a file breaks nothing, one shared loaded copy of each asset, and reloading that reaches every user (#140).
- Shaders: `ShaderCompiler` turns HLSL into DXIL and SPIR-V through DXC, with macros, includes read through the file system, and errors that name file and line. DXC is loaded at runtime, so apps without it still start (#138).
- Shaders: the build downloads a pinned DXC (v1.9.2609) and checks its hash, so every machine compiles shaders with the same compiler (#136).

### Changed
- Roadmap: M4 (shaders and assets) is done (version 0.5.0) (#152).
- Roadmap: M4 is now "Shaders and assets", a feature table with an asset core, shader permutations and a bindless, GPU-driven direction for the renderer; editor picking moves to the GPU (#134).

## [0.4.0] — 2026-11-06

### Added
- Scene: parented transforms. Entities get a local transform relative to their parent and a world transform, updated once per step on all cores (by depth level), recomputing only what moved; the previous step is kept so rendering can interpolate smoothly between fixed steps (#130).
- Math: vertex packing for smaller, faster meshes: half floats, 8/16-bit normalised integers that decode exactly like the GPU, normals in 4 bytes, the whole tangent frame in 8, and positions in 6, each with a tested error bound (#128).
- Math: rays for picking and line of sight: a ray from a screen pixel through the camera, and hit tests against planes, spheres, boxes, rotated boxes and triangles, plus picking the closest of many boxes (the editor will use it to select objects with the mouse) (#126).
- Math: bounding volumes (boxes, spheres, rotated boxes) with containment and overlap tests, the camera frustum (also for the engine's far-plane-free projection), and frustum culling, including a fast batch cull of thousands of spheres (#124).
- Math: camera maths: a lens (perspective or orthographic), view and projection matrices from a transform, world ↔ screen conversion, and camera-relative rendering, which keeps scenes far from the origin as precise as scenes near it (#122).
- Math: reversed-Z projection matrices (perspective with no far plane, perspective with one, orthographic), depth back to distance, and the viewport flip that lets Vulkan and D3D12 share the same matrices (#120).
- Math: easing curves (quad, cubic, sine, expo, back, elastic, bounce, … in, out and in-out) for tweens and UI, and splines (Catmull-Rom, Bézier, Hermite, and smooth rotation through keys); `SplinePath` follows a path through waypoints at constant speed, for camera rails and moving platforms (#118).
- Math: `Transform` (position, rotation, scale) with conversion to and from matrices, moving points between local and parent space, combining for hierarchies, inverting and interpolating for smooth rendering between fixed steps; world positions have their own `WorldPosition` type so larger worlds can change it in one place (#116).
- Math: rotation helpers: rotations from an axis and angle, from Euler angles (a documented order, round-trips, gimbal lock handled), towards a look direction or between two directions; combining with an explicit order, inverting, slerp along the shortest path, and comparing rotations (#114).
- Math: colours: linear float `Color` for maths and lighting, 8-bit sRGB `Color8` for pickers, UI and images, with exact conversion between them (no more muddy blends), hex colours, HSV, premultiplied alpha and named colours (#112).
- Math: a seedable random number generator (PCG32) whose numbers are identical on every platform and compiler, for replays and procedural content: unbiased integer ranges, floats, chances, random directions and points in a sphere, with a separate stream per thread or system (#110).
- Math: scalar helpers for angles (degrees ↔ radians, wrapping to −π..π), interpolation (`lerp` exact at both ends, its inverse, `remap` between ranges), `clamp`/`saturate` and `smoothstep` (#108).
- SIMD: everything is now built for AVX2 (with FMA3 and F16C) on x64, so the maths runs on DirectXMath's fastest paths (`MEOW2_SIMD=SSE4.2` builds for older CPUs). On a CPU without AVX2 the apps show a clear message at startup instead of crashing. Batch helpers transform thousands of points or directions at once and compute bounding boxes (#106).
- Math: DirectXMath (`may2026`, new dependency) and the engine's math types: `Vec2/3/4`, `Quat` and `Mat4`/`Mat3x4` for storing values (zero or identity by default; a rotation is its own type), `load`/`store` to SIMD registers, the left-handed axis constants, `nearlyEqual` with an absolute and relative tolerance, and readable `std::format` output for logs (#104).

### Changed
- Roadmap: M3 (Math) is done (version 0.4.0) (#132).
- Build: GCC and Clang no longer fuse multiplies and adds on their own (`-ffp-contract=off`), so floating-point results match MSVC bit for bit (#110).

## [0.3.0] — 2026-11-05

### Added
- File system: engine code reads and writes files by virtual path (`assets/textures/cat.png`), with each part (`assets`, `save`, …) mounted to a folder by the app; packages and Android assets will plug in the same way. Paths can't escape their mount, writes are atomic (a crash never leaves a half-written file), non-ASCII names work, and any thread can use it (#100).
- Scene: jobs can now create and destroy entities and add or remove components through per-thread command buffers, applied on the main thread at one point in the frame. New transient entities (no saved ID, for bullets and effects), and the ID lookup stays correct however an entity is destroyed (#98).
- Scene: entities and components on EnTT v3.16.0 (new dependency). Every entity gets a saved `EntityId` next to its runtime handle; scenes can be loaded with their saved IDs, component types are registered up front, and all scene memory shows up under the new `Scene` memory tag (#96).
- IDs: 128-bit `Uuid`s for things that are saved (entities, assets, scenes, prefabs). They sort by creation time, carry what kind of thing they name (`EntityId`, `AssetId`, … can't be mixed up), read and write as standard UUID text, and come from a lock-free `UuidGenerator` that needs no coordination between machines (#94).
- Input sources: Player and Renderer now feed the `InputSystem` from SDL: keyboard (physical keys), mouse (motion, buttons, wheel with natural scrolling handled), typed text, and gamepads (plugged in or out at any time; sticks -1..1, triggers 0..1). Gamepad support is optional; without it the apps run as before (#92).
- Input: `InputSystem` keeps keyboard (by physical key), mouse and gamepad state. Gameplay polls it (`isDown`, `wasPressed`, `mouseDelta`, `axis`, …), with presses latched for the fixed-rate `fixedUpdate` so a tap is never lost or doubled; changes go on the `EventBus` (`KeyPressed`, `MouseMoved`, `GamepadConnected`, …). Player and Renderer run it each frame; the SDL sources that feed it come next (#90).
- Game loop: every app now runs its frames through `GameLoop`: events, then `fixedUpdate` at a constant rate (60 Hz by default, `loop.fixedStepHz`), `update` with the frame time and `render` with an interpolation factor. Long frames run at most `loop.maxFixedSteps` simulation steps, so a stall can't snowball. The editor ticks it from its Qt timer (#88).
- Window events: the windowing layer puts `WindowResized`, `WindowMoved`, `WindowStateChanged`, `WindowFocusChanged`, `WindowDisplayScaleChanged`, `WindowCloseRequested` and `QuitRequested` on the `EventBus` (one per kind of change per frame, with the final values). Player and Renderer stop on the close and quit events. `Platform::create` now takes the `EventBus`; `Window::id()` and `displayScale()` are new (#83).

### Changed
- Roadmap: M2 is done (version 0.3.0); M3 (Math) is now a feature table: DirectXMath types, SIMD batches, deterministic random numbers, colours, quaternions, transforms, easing curves and splines, reversed-Z projections, camera, bounding volumes and culling, rays and picking, vertex packing, and the transform hierarchy in the scene (#102).
- Roadmap: M2 is now "Platform & scene foundation", with a feature table that adds 128-bit IDs (time-sorted, with a kind tag such as entity or asset) and an entity/component store on EnTT; techstack.md §24 and §25 describe both, including their threading rules (#81).

## [0.2.1] — 2026-11-02

### Fixed
- Releases: the release workflow stopped after building the zip ("in was unexpected at this time"): a parenthesis in an error message ended a cmd block early. `v0.2.0` therefore has no GitHub Release; `0.2.1` is the first one, with the same engine as 0.2.0 (#85, #86).

## [0.2.0] — 2026-11-02

### Added
- Releases: each version tag builds `Meow2-<version>-windows-x64.zip` (the apps, their PDBs, the MSVC runtime and Qt; runs after unpacking anywhere), checks it by running every app from the unpacked zip, and publishes it as a GitHub Release with that version's CHANGELOG section as notes. Release builds now produce PDBs (#77).
- Sanitizers: two CI jobs build with Clang's AddressSanitizer + UndefinedBehaviorSanitizer and ThreadSanitizer and run every engine and app test under them (presets `linux-clang-asan`, `linux-clang-tsan`) (#75).
- Profiling: Debug and RelWithDebInfo builds include the Tracy client (v0.14.1): connect the Tracy viewer to a running app for a timeline of all threads (`Main`, `Job thread N`), engine zones, frames and memory per tag. It listens on localhost only, records nothing until a viewer connects, and is compiled out of Release (#73).
- Jobs: `JobSystem` (enkiTS v1.12) runs work on all cores: `parallelFor` over a range, single jobs, tasks for the main thread, and a stable per-thread index; waiting threads run jobs themselves. Each app creates one (`jobs.threadCount` in its config) (#71).
- The version string names the commit a build comes from, e.g. `0.1.0+g1a2b3c4` (`.dirty` for uncommitted changes), in every log and at app start; `getBuildMetadata()` returns just that part (#69).
- Events: `EventBus` delivers typed events immediately (`publish`) or queued from any thread (`enqueue` + `dispatchQueued`), with `Subscription`s that unsubscribe when destroyed; subscribing, unsubscribing and enqueueing from inside a handler are safe (#67).
- Doxygen API reference: `docs` CMake target, `Docs.PublicApi.IsDocumented` test that fails on undocumented public API, existing headers converted to Doxygen comments (#34).
- Asserts: `MEOW2_ASSERT`, `MEOW2_ASSERT_SLOW`, `MEOW2_VERIFY` with a replaceable failure handler (`setAssertHandler`), and `isDebuggerAttached()` (#36).
- This changelog (#36).
- README: step-by-step instructions for generating the API reference (#36).
- The API reference is published to GitHub Pages on every merge to `main`: https://buttception.github.io/Meow2/ (#38).
- `windows-vs2022` presets: generate the Visual Studio solution, build and test from any command prompt; `windows-vs2022-regenerate` refreshes the `.sln`/`.vcxproj` files after CMake changes without compiling (#38).
- Logging: `LogSystem` / `Logger` over spdlog v1.17.0 with five levels (`debug` compiled out of Release, `fatal` flushes and aborts), `[hh:mm:ss.ms]<level> Name: message` lines, a log file per run next to the exe (the repo's `logs/` when started from Visual Studio, `--log-dir` to override), console output in Debug/RelWithDebInfo, and failed asserts written to the log; `executablePath()` (#41).
- Git hooks (`.githooks/`, enabled by CMake): after `git pull`, a rebase or a branch switch that changes CMake files, the Visual Studio solution is regenerated and Visual Studio offers to reload (#41).
- Error handling: `Meow2::Result<T>` (tl::expected v1.3.1) with `Error` (code + message), `ErrorCode`, `fail()` and `std::format` support; misuse such as `*result` on an error fails a Meow2 assert (#45).
- `FrameClock`: measures each frame's time with a monotonic clock, clamps it to 0.25 s so a breakpoint or a stall doesn't turn into one huge step, and counts frames; the apps log "Ran N frames in S s" at exit (#63).
- Release builds of Meow2Player, Meow2Renderer and Meow2Editor no longer open a console window next to their own window (Windows GUI subsystem); Debug and RelWithDebInfo keep the console with the coloured log (#61).
- Editor: Meow2Editor is now a Qt application (Qt ≥ 6.8, tested with 6.12.0): a main window with a native viewport for the renderer, whose size, position, maximized state and fullscreen mode are saved in `Meow2Editor.toml` like the other apps'. Without Qt, configure skips the editor with a warning; README and the Building page explain how to install Qt's MSVC kit and point CMake at it. The editor doesn't use the global `new`/`delete` tracking (#59).
- Window: Meow2Renderer and Meow2Player open an SDL3 window (release-3.4.18) and run until it's closed. Its size, position, maximized state and fullscreen mode are saved in the app's config file and restored at the next start (`--set window.mode=fullscreen` for one run); a position on an unplugged monitor falls back to centred. SDL's memory is counted under `MemTag::Platform` (#57).
- Config: each app keeps its settings in `Meow2<App>.toml` next to its exe (`--config <path>` for another file; runs from Visual Studio use the repo's git-ignored `config/` folder) and accepts `--set key=value` overrides for one run. Changed settings are written back safely, and a file with a syntax error is reported and never overwritten (toml++ v3.4.0) (#55).
- Memory: in Debug and RelWithDebInfo every `new`/`delete` in the apps goes through a process-wide `TrackingAllocator` (counted per `MemTag`, debug fills, guard bytes), and each app logs "No memory leaks" or the leaks per tag when it exits (`ScopedLeakCheck`) (#53).
- Memory: `TrackingAllocator` counts every allocation per `MemTag` (current bytes, peak, live and total allocations), lists leaks per tag, and in Debug/RelWithDebInfo catches heap overruns with guard bytes and wrong frees with asserts; `MallocResource` (`malloc`/`free`, any alignment) sits underneath; `MemTagScope` sets the tag for a block of code; arena blocks are counted under their arena's tag (#51).
- Memory: `BlockArena`, a bump allocator for short-lived data that any `std::pmr` container can use (size-class blocks, `reset()` keeps the blocks so a warm arena makes no heap calls, `trim()`), and `MemTag` for attributing memory to subsystems. In Debug and RelWithDebInfo it fills new memory with `0xCD` and freed or reset memory with `0xDD`, so stale reads stand out (`setDebugFill(false)` for profiling) (#49).
- Crash dumps (Windows): every app writes a minidump next to its log when it crashes (access violation, stack overflow, `abort()`/`MEOW2_LOG_FATAL`/failed asserts, `std::terminate`, uncaught exceptions, pure calls, CRT invalid parameters), in all configurations, without error dialogs; skipped under a debugger (#47).
- Visual Studio filters mirror the engine folders (Subsystem\Module\Backend), and projects are grouped into solution folders (Engine, Apps, Tests, External, Tools) (#38).

### Changed
- M1 rescoped as "Core runtime" and M2 as "Platform"; design decisions for memory, logging, input, events, game loop and releases recorded in techstack.md (#32).
- CI: Linux runs Clang Debug and GCC Debug only (Clang RelWithDebInfo/Release dropped), with cached apt packages (#36).
- Clean-state check before a PR uses a temporary git worktree instead of a clone (AGENTS.md §2.4) (#36).

### Fixed
- The text-file lint crashed CMake (stack overflow in a regex) on files larger than a few tens of KB (#32).
- The API docs workflow failed on `main` because it didn't check out submodules (spdlog is needed to configure); its build now also runs on pull requests, so this is caught before merging (#43).
- CI didn't start at all from #59 on (`startup_failure`): the Linux Qt install used a third-party action, which the repository's Actions settings don't allow. Qt is now installed with aqtinstall in a plain, cached step (#65).

## [0.1.0] — 2026-10-27

M0: Foundation. A repository that builds an empty engine and apps in Debug, RelWithDebInfo and Release, runs tests from the command line, and checks every PR in CI.

### Added
- `.gitattributes` normalising line endings (#3).
- Planning docs: techstack.md, AGENTS.md, milestones.md, README, wiki home (#4).
- CMake skeleton: `Meow2Engine` static library, `Meow2Renderer`, `Meow2Editor`, `Meow2Player`, generated `Meow2/Core/Version.h`, smoke tests (#9).
- `CMakePresets.json`: `windows-msvc-*` and `linux-clang-*` for Debug, RelWithDebInfo and Release, with LTO in Release (#10, landed via #21).
- GoogleTest v1.17.0 submodule and `meow2_add_test_suite()` (#11, landed via #21).
- `.clang-format`, the `format` target and `Format.Check` test, warnings as errors via `meow2_set_warnings()` (#12, landed via #21).
- CI: GitHub Actions with hosted Linux jobs and a self-hosted Windows runner (#17).
- Architecture rules: dependency injection, composition root, no mutable globals, threading (#18).
- `Meow2/Core/Platform.h`: platform, compiler, architecture and build-configuration macros (#19).
- `.editorconfig` and the `Lint.EditorConfig.TextFilesFollowRules` test (#20).
- Claude Code setup: `CLAUDE.md`, one git worktree per session (#23).
- RelWithDebInfo CI jobs; clang-format pinned to version 19; plain data structs without `m_` (#26).
- Building from a standard command prompt with the Visual Studio generator (#28).
- Versioning rule: MINOR per milestone, tags, PATCH for release fixes (#30).

[Unreleased]: https://github.com/buttception/Meow2/compare/v0.1.0...HEAD
[0.1.0]: https://github.com/buttception/Meow2/releases/tag/v0.1.0
