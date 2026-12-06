# Audio

Sound in games (M11): music, effects and 3D sounds placed on entities, played when the game starts or from scripts, mixed off the main thread. The engine's `Meow2/Audio` module, on **[miniaudio](https://miniaud.io)** 0.11.26 (`MEOW2_AUDIO_BACKEND=Miniaudio`, the default), or no sound at all (`None`).

## Parts

| Part | Header | What it does |
|---|---|---|
| `AudioSystem` | `Meow2/Audio/AudioSystem.h` | The process's sound: loads sounds, plays voices on buses, places them in 3D, mixes them on its own thread |
| `SoundBank` | `Meow2/Audio/SoundBank.h` | Sound assets (`AssetId`s) loaded into the system on first use and kept |
| `AudioScene` | `Meow2/Audio/AudioScene.h` | Plays a scene's `AudioSource`s while the game runs and hears them from its listener (the audio twin of `PhysicsScene`) |
| `AudioSource`, `AudioListener` | `Meow2/Audio/AudioComponents.h` | The components, in scene files, the Inspector and MCP |
| `SoundSettings` | `Meow2/Assets/Sound/SoundSettings.h` | A sound's import setting in its `.meta`: decoded or streamed |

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

Every voice mixes into a **bus**: `effects`, `music` or `ui`, all into `master`. A bus's volume (0..1) is a game's sound setting; the editor keeps them in its settings (`audio.masterVolume`, `audio.musicVolume`, `audio.effectsVolume`, `audio.uiVolume`, 0–100).

## 3D

A **spatial** `AudioSource` is heard from its entity's `WorldTransform`, followed as it moves: full volume nearer than `minDistance`, quieter out to `maxDistance` at the `rolloff` rate, panned left and right from the listener. The listener is the first active `AudioListener` (in EntityId order), else the main camera, else the world origin. Our left-handed coordinates are flipped to miniaudio's right-handed ones (Z only), so left stays left.

Non-spatial sources (music, interface sounds) sound the same everywhere.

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
| `audio.stop(voice, fade?)`, `audio.setVolume(voice, volume, fade?)`, `audio.isPlaying(voice)` | Any voice |
| `audio.setBusVolume(bus, volume)`, `audio.busVolume(bus)` | A game's sound settings |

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
- **Settings → Audio**: the four bus volumes.
- Commands (and MCP tools): `sound.info`, `sound.setSettings` (undoable), `sound.preview`, `sound.stopPreview`, `audio.state`; `play.state` counts the voices.

## How it works

- **Threads:** miniaudio mixes on its own thread (the device's callback). Its sound graph may be changed from another thread while it mixes, so the main thread starts, stops and moves voices directly; finished voices are forgotten in `update()` on the main thread, after miniaudio has let go of them. `AudioSystem` itself is used from the main thread only.
- **Memory:** miniaudio's allocations go through its allocation callbacks into the tracker under `MemTag::Audio`; decoded samples come from a `TaggedResource` under the same tag.
- **No resource manager:** miniaudio is built with `MA_NO_RESOURCE_MANAGER` and `MA_NO_ENCODING`. The engine's own sound list loads through the VFS and the asset core, so no library job thread runs and loading follows the engine's rules.
- **Why miniaudio** (owner decision 2026-12-06): one file, public domain or MIT-0, decoding, mixing and 3D on Windows, Linux and Android with run-time-loaded device backends (nothing extra to link). SDL3's audio would need our own mixer and 3D; OpenAL Soft is LGPL; FMOD and Wwise are commercial.

See also [miniaudio's manual](https://miniaud.io/docs/manual/index.html).
