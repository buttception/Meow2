# Changing scenes and saving the game

A game is more than one scene: a menu, levels, a result screen. Scripts change scenes, keep values between them, show a loading screen, save the player's progress and end the game (M17 PR 3, #347). It works the same in the editor's Play and in an exported game.

## Changing scenes

```lua
scene.open("Level2")                                  -- Scenes/Level2.m2scene
scene.open("Level2", { loading = "Loading" })         -- with a loading screen
scene.open(scene.current())                           -- start this one again
```

- **When:** at the end of the frame. The script asking still finishes what it's doing. The last request in a frame wins.
- **What ends:** everything in the old scene. Its scripts' `onDestroy` run, its sounds stop (but for [music that plays on](Audio.md#music-that-plays-on-between-scenes)), a locked mouse is let go, and `time.seconds()` starts at 0 in the new one.
- **What stays:** the values kept with `game.set`, saved games, the player's own controls, and music started with `audio.playMusic` or an `AudioSource` with `keepPlaying`.
- **Names:** a path in the project (`"Scenes/Boss/Arena.m2scene"`), or the part after `Scenes/` (`"Level2"`, `"Boss/Arena"`). A scene that isn't there is an error where the script asks. One that can't be read is an error in the log, and the scene being played goes on.
- **In the editor,** opening the scene you pressed Play in opens it as it was then, with unsaved edits. Stop always puts that scene back.

### A loading screen

Without `loading`, the frame waits until the next scene's models are read. With it, the loading scene is shown at once and plays like any other (a camera, UI, scripts), while the models are read in the background:

```lua
-- On the progress bar of Loading.m2scene
function Bar:onUpdate(dt)
    self.entity:setUiValue(scene.loadingProgress())    -- 0 to 1
end
```

The next scene replaces it as soon as it's ready. For a small scene that can be after a frame or two. Asking for a different scene meanwhile drops the one being loaded. Sending the models to the graphics card, textures and starting the scripts still happens in the frame of the change.

## Values kept between scenes

```lua
game.set("score", game.get("score", 0) + 100)          -- get's second argument answers when there's none
game.set("ship", { name = "Vanguard", weapons = { { id = "laser", level = 2 } } })
game.set("ship", nil)                                  -- forgets one
game.clear()                                           -- forgets all, e.g. for a new game
game.quit()                                            -- the window closes; the editor stops playing
```

Flags, numbers, texts, lists of one kind, records, and lists of records can be kept, up to 32 levels deep. Entities can't: they go with their scene. A value is copied, so changing a table after `game.set` changes nothing. Values are gone when the game ends; what must last is saved.

## Saving the game

```lua
save.write("slot 1", { level = 4, health = 0.5, items = { { id = "laser", count = 1 } } }, 2)

local data = save.read("slot 1")                       -- nil when there's no such save
if data and save.version("slot 1") < 2 then data.items = {} end
save.exists("slot 1")   save.list()   save.delete("slot 1")
```

In C# it's the same with records:

```csharp
Save.Write("slot 1", new Record { { "level", 4 }, { "names", new[] { "a", "b" } } }, 2);
Record? data = Save.Read("slot 1");
double level = data?.GetNumber("level") ?? 1;          // GetBool, GetString, GetStrings, GetRecord, GetRecords too
Scene.Open("Level2", new Record { { "loading", "Loading" } });
```

- **Values** are those `game.set` takes. A field that is nil isn't saved.
- **The version** (1 if left out) is the game's own number. Raise it when what you save changes, and look at it when reading, so an updated game still opens old saves.
- **Names** become file names, so `/`, `:`, a dot at the start or end, and names Windows reserves (`con`) are errors.
- **A damaged file is an error**, not an empty save, so a game doesn't start over and then write over something that could have been rescued. Catch it with `pcall` or `catch (ScriptException)`.
- **Tables in Lua:** `{ x = 1, y = 2, z = 3 }` and `{ r = …, g = …, b = … }` are vectors and colours where a function takes any value, so they come back as lists; name such fields differently to get them back by name. A table can't be both a list and named.

### Where saves are

| Running | Folder |
|---|---|
| The editor's Play | `Saves/` in the project folder, listed in the Assets window (double-click opens one as text); not packed with the game |
| An exported game on Windows | `Saved Games\<game>\` in the player's user folder |
| An exported game on Linux | `$XDG_DATA_HOME/<game>/`, usually `~/.local/share/<game>/` |

`player.saveFolder` in `Meow2Player.toml` (or `--set`) names another folder. Nothing is created until the first save.

Each save is one readable `.m2save` text file (TOML). It's written beside the old one and then renamed over it, so a crash or a full disk leaves the old save whole. Players can edit it; there's no encryption or checksum, which wouldn't stop anyone with the game's files anyway.

## How it works

- **`Game::GameRun`** is a whole game; a [`GameSession`](Game.md) is one play of one scene. The run holds the kept values and the saves, hands them to every session through `ScriptGame`, and does the change after the session's `update`, because the scripts asking are part of the scene that goes.
- **Order of a change:** read the new scene (`GameWorld::loadScene`, `readModels`), so a damaged one costs nothing; end the old session; `showScene` replaces the world's entities and the GPU scene; start the new session. If that session can't start, the game ends.
- **The loading thread** has a job system of its own and only reads files into memory. It never touches a scene, an entity or the GPU. A `std::atomic` carries the progress.
- **Stop in the editor** normally puts back the entities alone, which keeps the models. After a scene change the models are other ones, so the snapshot is opened as a scene file is.
- **`Scripting::SaveFiles`** checks names (`Text::checkFileName`), turns records into TOML and back, and writes through a `saves` mount of the [file system](FileSystem.md), whose writes are atomic.

## Not yet

Several scenes at once (a level that streams in beside another), sounds that play on across a change, saving a whole scene as it is, cloud saves.

## Tests

`Game.GameRunTest.*` (changing, keeping, refusing, loading screens, restarting, saves from Lua and C#), `Scripting.SaveFilesTest.*`, `Editor.PlayModeTest.StopRestoresAfterASceneChange` and `QuitStopsPlaying`, and the Player's fixture games, which save, restart through a loading scene and check what they kept.
