# Audio

Sound in games (M11): music, effects and 3D sounds placed on entities, played when the game starts or from scripts, mixed off the main thread. The engine's `Meow2/Audio` module, on **[miniaudio](https://miniaud.io)** 0.11.26 (`MEOW2_AUDIO_BACKEND=Miniaudio`, the default), or no sound at all (`None`).

## Parts

| Part | Header | What it does |
|---|---|---|
| `AudioSystem` | `Meow2/Audio/AudioSystem.h` | The process's sound: loads sounds, plays voices on buses, places them in 3D, mixes them on its own thread |
| `SoundBank` | `Meow2/Audio/SoundBank.h` | Sound assets (`AssetId`s) loaded into the system on first use and kept |
| `AudioScene` | `Meow2/Audio/AudioScene.h` | Plays a scene's `AudioSource`s while the game runs and hears them from its listener (the audio twin of `PhysicsScene`) |
| `AudioSource`, `AudioListener` | `Meow2/Audio/AudioComponents.h` | The components, in scene files, the Inspector and MCP |
| `KeptSounds` | `Meow2/Audio/KeptSounds.h` | Music and other sounds that play on when the scene changes |
| `SoundSettings` | `Meow2/Assets/Sound/SoundSettings.h` | A sound's import setting in its `.meta`: decoded or streamed |
| `SoundGroup` | `Meow2/Assets/Sound/SoundGroup.h` | A `.m2soundgroup`: sounds of which one plays each time, how it's picked, volume and pitch variation |
| `BusMix`, `AudioMix` | `Meow2/Audio/AudioTypes.h`, `AudioComponents.h` | A bus's ducking and effects; a scene's five of them, saved as scene settings |

The composition root owns one `AudioSystem` and one `SoundBank`; a game (or the editor's Play) makes an `AudioScene` for the scene it runs.

```cpp
Result<std::unique_ptr<Audio::AudioSystem>> audio = Audio::AudioSystem::create(log, {.output = Audio::AudioOutput::Device});
Audio::SoundBank sounds{**audio, assets, log};
Audio::AudioScene scene{{.scene = world, .audio = **audio, .sounds = sounds, .log = log}};
scene.start();                 // every AudioSource with playOnStart
// each frame, on the main thread:
scene.update();                // the listener, spatial voices follow their entities, finished voices forgotten
(*audio)->update();
```

## Sounds

- **Formats:** `.wav`, `.mp3`, `.flac` (decoded by miniaudio) and `.ogg` Vorbis (through stb_vorbis from miniaudio's `extras/`). A sound is an ordinary asset: its `AssetId` lives in a `.meta` next to the file, so renaming it keeps every reference.
- **Decoded or streamed** (`[sound] loading` in the `.meta`): `decode` reads the whole file into float samples at the mixing rate once, and every voice reads them without copying; `stream` keeps only the file's bytes and each voice decodes them as it plays, on the mixing thread. `auto` (the default) streams files above 1 MiB (music) and decodes the rest (effects).
- `SoundBank::forget(id)` unloads a sound (its voices stop) so the next use reads it again, after its file or settings change.

## Voices and buses

A **voice** is one playing of a sound, named by a `VoiceId` (generation-checked: a finished voice's ID is never someone else's). `play()` takes a `PlayDesc`: bus, volume, pitch, loop, a world position (spatial), distances and rolloff, a fade-in. Voices fade out on `stop(voice, seconds)` and fade between volumes with `setVolume`.

Every voice mixes into a **bus**: `effects`, `music`, `ui` or `voice` (dialogue), all into `master`. A bus's volume (0..1) is a game's sound setting; the editor keeps them in its settings (`audio.masterVolume`, `audio.musicVolume`, `audio.effectsVolume`, `audio.uiVolume`, `audio.voiceVolume`, 0–100).

### Fades

`fadeBus(bus, level, seconds)` moves a bus to a **level** (0..1) over time: music fading out at the end of a level, everything fading in after loading. The level multiplies the bus's volume, so a fade in gameplay and the player's volume setting never overwrite each other. `busLevel(bus)` says where it is now: its fade times its ducking.

### Ducking

A bus can be **ducked** under another: while anything plays on its trigger bus, it goes down to `duckVolume` over `duckAttack` seconds, and back up over `duckRelease` seconds after the last voice there ends. The usual setup is music (and maybe effects) ducked by `voice`, so dialogue is always heard. A bus can't duck under itself.

### Effects

Each bus can run up to four effects, in this order:

| Effect | Fields | Sounds like |
|---|---|---|
| Low-pass | `lowPassCutoff` (Hz) | muffled: underwater, behind a wall |
| High-pass | `highPassCutoff` (Hz) | thin: a radio, a phone |
| Echo | `echoDelay` (s), `echoDecay`, `echoWet` | a canyon, a large hall's slap-back |
| Reverb | `reverbRoomSize`, `reverbDamping`, `reverbWet` | a room's reflections (Freeverb) |

Ducking and effects are a `BusMix`. A scene keeps one per bus as its **`MasterBus`, `MusicBus`, `EffectsBus`, `UiBus` and `VoiceBus` settings** (`[settings.MusicBus]` in the `.m2scene`, the Scene settings dock, `scene.setSetting`), applied by `AudioScene` when the game starts and whenever they change, and put back when it ends. Scripts change them at run time (`audio.setBusMix`), e.g. a low-pass on effects while the player is underwater.

## Music that plays on between scenes

A sound belongs to its scene and stops with it. Music usually shouldn't. There are two ways to keep it, and they work together:

- **Without a script:** tick `keepPlaying` on the `AudioSource`, with `bus` set to `music` and `loop` on. Put the same source in every scene that should have this music.
- **From a script:** `audio.playMusic(sound, options?)`, which loops unless told otherwise.

```lua
function Menu:onStart()
    audio.playMusic(self.theme)                                  -- goes on through scene.open()
end
function Boss:onStart()
    audio.playMusic(self.battle, { fade = 2, volume = 0.8 })     -- crossfades from whatever was playing
end
function Credits:onStart()
    audio.stopMusic(3)                                           -- out over three seconds
end
```

- **One at a time, per bus.** Starting another track fades the one before it out (1 second unless given). `playMusic` uses the music bus; a source with `keepPlaying` uses its own, so an ambience on the effects bus can be kept beside the music. Two such sources on one bus in the same scene replace each other.
- **The same track goes on.** A scene that asks for what's already playing doesn't start it again, and only its volume follows the new scene's. `{ restart = true }` starts it again.
- **A scene that says nothing keeps the music.** For silence, call `audio.stopMusic()`.
- **Never in 3D:** its scene and listener go, so a kept sound is heard the same everywhere, whatever `spatial` says.
- **No gap while loading.** Sound is mixed on a thread of its own that never waits for the game, and the music's bus keeps its effects and fades until the next scene starts. Then that scene's own bus settings apply, and a fade goes back to full over a second.
- It ends with the game: on Stop in the editor.

## Sound groups and variation

The same footstep a hundred times in a row sounds mechanical. Two tools fix that:

- **Variation** on an `AudioSource` (`volumeVariation`, `pitchVariation`, 0..1): each play is up to that much louder or quieter, and up to that much higher or lower (0.1 = ±10 %).
- **Sound groups** (`.m2soundgroup`, TOML): several sounds of which one plays each time. An `AudioSource`, `audio.play` and the editor's preview take a group wherever they take a sound.

| `pick` | Each play gets |
|---|---|
| `random` | any sound, at random |
| `randomNoRepeat` (default) | a random sound, never the one before |
| `sequence` | the next in order, round and round |
| `shuffle` | each once per round in a random order; a round never starts with the last one played |

A group has its own variation too, multiplied by the source's. The randomness comes from the `AudioScene`'s own `Math::Random` (`AudioSceneDeps::seed`, 0 for a new seed each run), so a seed repeats a replay exactly.

```toml
format = "meow2.soundgroup"
version = 1
sounds = ["0193b6a1-…", "0193b6a1-…", "0193b6a1-…"]
pick = "randomNoRepeat"
volumeVariation = 0.1
pitchVariation = 0.05
```

## 3D

A **spatial** `AudioSource` is heard from its entity's `WorldTransform`, followed as it moves: full volume nearer than `minDistance`, quieter out to `maxDistance` at the `rolloff` rate, panned left and right from the listener. The listener is the first active `AudioListener` (in EntityId order), else the main camera, else the world origin. Our left-handed coordinates are flipped to miniaudio's right-handed ones (Z only), so left stays left.

Non-spatial sources (music, interface sounds) sound the same everywhere.

### 2D

In a **2D scene** (the Environment's `mode` is `2d`) spatial sources are **planar**: panned by how far left or right of the listener they are, fully to one side at the listener's `panWidth2D` (10 m by default), and attenuated by their distance in the XY plane, so the camera's distance from the scene (its Z) doesn't make everything quiet. The same `minDistance`, `maxDistance` and `rolloff` apply. `PlayDesc::planar` and `AudioSystem::setPlanarWidth` do the same outside scenes.

## Outputs

| `AudioOutput` | Used by | What happens |
|---|---|---|
| `Device` | games, the editor | the system's default playback device, mixed on miniaudio's device thread |
| `Silent` | headless editor, CI, `audio.output = "silent"` | everything plays and is timed, nothing is heard |
| `Manual` | tests | nothing is mixed until `readFrames()` is called, so tests can check samples exactly |

A build or a machine without sound still runs: `MEOW2_AUDIO_BACKEND=None` makes `AudioSystem::create()` fail with `Unsupported`, and everything that takes an `AudioSystem*` treats null as silence.

## From scripts

Scripts (Lua and C#, [Scripting](Scripting.md)) reach sound through the `entity` and `audio` functions:

| Function | What it does |
|---|---|
| `entity:playSound(fadeIn?)` | Plays the entity's `AudioSource` (from the start); returns the voice |
| `entity:stopSound(fade?)`, `entity:isPlayingSound()`, `entity:setSoundVolume(volume, fade?)` | Its voice |
| `audio.play(sound, options?)` | A sound asset once, not tied to a source; options: `bus`, `volume`, `pitch`, `loop`, `position` or `at` (an entity), `minDistance`, `maxDistance`, `rolloff`, `fadeIn` |
| `audio.playMusic(sound, options?)` | Music that goes on between scenes; options: `volume`, `loop`, `fade`, `restart` ([above](#music-that-plays-on-between-scenes)) |
| `audio.stopMusic(fade?)`, `audio.music()` | Fades the music out (1 second unless given); the ID of what's playing, or empty text |
| `audio.stop(voice, fade?)`, `audio.setVolume(voice, volume, fade?)`, `audio.isPlaying(voice)` | Any voice |
| `audio.setBusVolume(bus, volume)`, `audio.busVolume(bus)` | A game's sound settings |
| `audio.fadeBus(bus, level, seconds?)`, `audio.busLevel(bus)` | A bus's fade, and its level now (fade × ducking) |
| `audio.setBusMix(bus, fields)`, `audio.busMix(bus)` | A bus's ducking and effects: only the fields given change; the mix as a record |

`audio.play` also takes `volumeVariation` and `pitchVariation`, and its sound may be a sound group.

```lua
function Swimmer:onTriggerEnter(water)
    audio.setBusMix("effects", { lowPass = true, lowPassCutoff = 600 })
    audio.fadeBus("music", 0.3, 1.0)
end
```

```lua
function Door:onTriggerEnter(other)
    audio.play(self.creak, { at = self.entity, volume = 0.8 })
end
```

```csharp
Audio.Play(Creak, new Record { { "at", Entity }, { "volume", 0.8 } });
```

## In the editor

- **Play** starts every `AudioSource` with `playOnStart`, **Pause** pauses all sound, **Stop** stops it.
- The **Inspector**'s sound field lists the project's sounds by path.
- Double-click a sound in the **Assets** dock to hear it.
- **Settings → Audio**: the five bus volumes.
- **Scene settings**: each bus's ducking and effects (`MasterBus` … `VoiceBus`), saved with the scene.
- **Sound groups:** Assets dock → right-click → *Create sound group*; double-click one to open its window (its sounds, Add and Remove, the pick mode, the variations, Play).
- **Audio dock** (View → Audio): every bus with its volume, its level now, whether it's ducked and its effects, and every voice playing with its sound, bus, volume, pitch, 2D or 3D distance and time; ten times a second while it's shown.
- **Ranges:** a selected `AudioSource` shows its `minDistance` (light blue) and `maxDistance` (dark blue) as circles in the viewport, three around it in 3D, one in the XY plane in 2D.
- Commands (and MCP tools): `sound.info`, `sound.setSettings` (undoable), `sound.preview` (a sound or a group), `sound.stopPreview`, `soundGroup.create`, `soundGroup.info`, `soundGroup.set` (undoable), `audio.state` (with every bus's `mix` and the `playing` voices); `play.state` counts the voices.

## How it works

- **Threads:** miniaudio mixes on its own thread (the device's callback). Its sound graph may be changed from another thread while it mixes, so the main thread starts, stops and moves voices directly; finished voices are forgotten in `update()` on the main thread, after miniaudio has let go of them. `AudioSystem` itself is used from the main thread only.
- **The bus graph:** every bus is a miniaudio sound group; `master` feeds the output and the others feed `master`. A bus with effects is routed through a chain of miniaudio nodes (`ma_lpf_node`, `ma_hpf_node`, `ma_delay_node`, and the Freeverb `ma_reverb_node` from miniaudio's `extras/nodes`) on its way there. The chain is rebuilt only when its shape changes (an effect turned on or off): the group is first attached straight to its destination, then the new chain is linked from its end backwards, so the mixing thread never reads a half-made chain. Changing a cutoff or a wet level only retunes the nodes in place.
- **Fades and ducking** are one number per bus, `fade × duck`, moved in `update()` and handed to miniaudio as a short ramp lasting about one frame (at most 100 ms), so changes are smooth without a click. Their time is the mixer's clock (frames mixed / rate), not the wall clock, so they keep time in `Manual` output (tests). While paused, ducking stays where it is (nothing plays to trigger or release it); a bus fade goes on, so a menu can fade the music it pauses.
- **Planar voices** are played without miniaudio's spatializer; `update()`, `setPosition` and `setListener` set their pan and their attenuation (the same inverse-distance curve the 3D path uses) from the XY offset.
- **Kept sounds:** `Game::GameRun` owns a `KeptSounds` for the whole game, and each scene's `AudioScene` plays through it. When a scene ends, its `AudioScene` stops only its own voices, and `SoundBank::clear()` leaves the sounds still being played loaded.
- **Memory:** miniaudio's allocations go through its allocation callbacks into the tracker under `MemTag::Audio`; decoded samples come from a `TaggedResource` under the same tag.
- **No resource manager:** miniaudio is built with `MA_NO_RESOURCE_MANAGER` and `MA_NO_ENCODING`. The engine's own sound list loads through the VFS and the asset core, so no library job thread runs and loading follows the engine's rules.
- **Why miniaudio** (owner decision 2026-12-06): one file, public domain or MIT-0, decoding, mixing and 3D on Windows, Linux and Android with run-time-loaded device backends (nothing extra to link). SDL3's audio would need our own mixer and 3D; OpenAL Soft is LGPL; FMOD and Wwise are commercial.

See also [miniaudio's manual](https://miniaud.io/docs/manual/index.html).
