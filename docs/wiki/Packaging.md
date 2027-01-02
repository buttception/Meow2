# Packaging

A game ships as **one package file** (`.m2pak`): a header, every file's bytes, and a table that says where each file starts and ends (owner decision 2026-12-13). Files are compressed with **zstd** one by one and unpacked in memory when they're read, so nothing is ever extracted to disk. The [file system](FileSystem.md) mounts a package like a folder, so code that reads files doesn't know the difference.

This page covers exporting a game and its installer, packing a project, the package format and the project's one script language. `Meow2Player`, which runs packages, is on the [Game](Game.md) page.

## Exporting a game

**File → Export game…** in the editor makes a folder that holds the whole game. Zip it and send it: the other PC needs nothing installed, not even .NET for a C# game.

1. The project needs a start scene (right-click a scene in the Assets window → Start scene of the game, or `project.setStartScene`) and its scenes saved: the game gets the files on disk.
2. Tick **Also build a Windows installer** if you want one ([below](#the-windows-installer)), and give the game a version and publisher. Choose the game's **name** (its executable and window title), its **folder** (`Builds/<name>` in the project at first) and how hard to **compress** (*Fast* while trying things out, *Small* for a game to give away).
3. **Export.** It runs in the background with a progress bar, so the editor stays usable; **Cancel** leaves nothing behind. Errors, such as a C# script that doesn't compile, are shown in the window.

```
Cat Game/
  Cat Game.exe      the player, renamed
  Cat Game.m2pak    the game's files, compressed
  fonts/            the UI font
  D3D12/            the Direct3D 12 runtime
  FSR/              AMD's upscaler and its licence
  *.dll             the C++ runtime (RelWithDebInfo and Release players)
  dotnet/           C# games only: the script host and the .NET runtime, about 77 MB
```

**Use a Release player for a game you give away.** The export ships the best `Meow2Player` it finds that was built from the same engine version as the editor: Release, then RelWithDebInfo, then Debug, next to the editor or in the other presets' build folders. With only a Debug one the window warns: that game runs slowly and needs Debug DLLs that only PCs with Visual Studio have. Build the Release preset once and export again:

```
cmake --workflow --preset windows-msvc-release
```

**Exporting again** into the same folder replaces the game and keeps what it wrote there (`Meow2Player.toml`, `logs/`). A folder with other files in it is refused, and so are the project's own folders. Close the game first: Windows doesn't replace a running one.

Agents over [MCP](Mcp.md) use the same commands, inside the project only:

| Command | Kind | Parameters | What it does |
|---|---|---|---|
| `project.exportInfo` | query | — | The default name and folder, the player that would be shipped, a warning if it isn't one to give away, unsaved changes, the game's `version` and `publisher`, `installerProblem` if this PC can't build installers |
| `project.setGameDetails` | action | `version`, `publisher` | What the installer says about the game, saved in the project file |
| `project.export` | action | `name`, `output` (relative to the project), `level`, `installer` | Starts an export and returns at once |
| `project.exportState` | query | — | `none`, `packing` (`filesDone` of `files`), `copying`, `installer`, `finished` (`executable`, `bytes`, `dotnetVersion`, `installer`, `warning`) or `failed` (`error`) |
| `project.cancelExport` | action | — | Stops it |
| `project.exportTo` | action | `name`, `folder` (a full path), `level`, `installer` | The window's command: any folder. Not offered over MCP |

From the command line: `Meow2Packer <project folder> --export <folder> [--name <game>] [--level <1..22>] [--installer]`. From C++: `Packaging::GameExport::start()`.

## The Windows installer

Besides the folder, an export can make **one `.msi` file** that installs the game: `<name> <version>.msi`, beside the game's folder. The player double-clicks it and gets the game in the Start menu and on the desktop, and an entry in Windows' installed apps to remove it.

- **No administrator needed.** It installs for the current user, into `%LocalAppData%\Programs\<name>`.
- **Nothing else to install.** The C++ runtime and .NET are in the game's folder already, so the installer carries no `vc_redist`.
- **Updating:** raise the version and export again. The new installer replaces the installed game and keeps its settings and logs; an older one is refused. Uninstalling also leaves the settings and logs.
- **The first run is blocked by SmartScreen** ("Windows protected your PC") until the file is signed or well known: the player clicks *More info*, *Run anyway*. Signing needs a certificate and isn't part of the export.

### Once per PC: the WiX Toolset

Only the PC that builds installers needs it; exporting a plain folder doesn't. It's a .NET tool, so it needs the .NET SDK:

```
dotnet tool install --global wix --version 7.0.1
wix eula accept wix7
```

The second line accepts WiX's licence, the Open Source Maintenance Fee: read it first ([wixtoolset.org/osmf](https://wixtoolset.org/osmf/)), because it asks companies that earn money with WiX for a fee. The editor never accepts it for you; without it the export fails with WiX's own message.

### The game's details

They're in the project file, set in the Export window or with `project.setGameDetails`:

```toml
gameVersion = "1.2.0"
publisher = "Cat Studio"
# Tells Windows that a newer installer updates this game; don't change it once the game is out.
gameId = "0193d6a1-…"
```

- **`gameVersion`**: three numbers, at most 255.255.65535 (what Windows Installer stores); `1.0.0` until set.
- **`gameId`** is made by the first export with an installer. Commit it: two copies of a project with different IDs make installers that don't update each other. `Meow2Packer --installer` doesn't make one, because a build server starting from a fresh checkout would make another each time; it says which line to add instead.
- **Keep the game's name** once it's out, too: the name is the folder it's installed in.

A game over 2 GB doesn't fit in an `.msi` and is refused: zip the folder instead.

## Packing a project

In the editor (or over [MCP](Mcp.md)):

```
project.setScriptLanguage { "language": "lua" }          # once per project
scene.saveAs              { "path": "Scenes/Main.m2scene" }
project.setStartScene     { "path": "Scenes/Main.m2scene" }
project.pack              { }                            # → Builds/<name>.m2pak
```

`project.pack` takes an optional `output` (relative to the project, ending in `.m2pak`) and `level` (zstd's level, 1 to 22, 19 by default). It answers with the number of files, how many were compressed, and the sizes before and after. Files are packed as they are on disk, so save the scene first.

From C++, `Packaging::packGame(files, desc, &jobs, log)` does the same with any mounted project folder.

From the command line (builds, tests), **`Meow2Packer`** packs a project folder with the cooked shaders next to it:

```
Meow2Packer <project folder> [--output <file>] [--level <1..22>]
Meow2Packer <project folder> --export <folder> [--name <game>] [--level <1..22>] [--installer]
```

The package goes to `Builds/<name>.m2pak` in the project unless `--output` says otherwise. It exits with 0 when packed, 1 when the project is refused (the reason on stderr, e.g. C# errors with `path:line`) and 2 for bad arguments.

### What goes in

| In the package | From |
|---|---|
| `package.toml` | the manifest: format, version, the game's name, the engine version that packed it, the script language, the start scene, the project file's name |
| `project/<name>.m2project` | the project file |
| `project/Assets/**`, `project/Scenes/**` | everything in the project's `Assets/` and `Scenes/` folders, `.meta` files included |
| `cooked/**` | the engine's cooked shaders (the `cooked` mount next to the editor) |
| `cooked/shaders/<AssetId>.m2shader` | the project's [compute shaders](ComputeShaders.md), compiled when packing |
| `cooked/scripts/<AssetId>.dll`, `cooked/scripts/Meow2.Api.dll` | a C# project's scripts, compiled one assembly per script, and the API they were compiled against |

Left out: a C# project's `.cs` sources (their `.meta` files stay, so the scripts are still assets), shader sources (`.hlsl`, `.hlsli`), `Previews/`, `Builds/` (so a package never contains the last one) and anything else beside the two folders, files whose names start with `.` (`.DS_Store`) and leftovers of interrupted saves (`*.tmp`).

### What's refused

Nothing is written when the project has no script language, no start scene, a start scene that isn't in `Assets/` or `Scenes/`, **scripts in the other language** (listed in the error, so they can be rewritten or removed), or **C# or compute shaders that don't compile** (every error, with `path:line`). A C# project needs .NET to pack (`GamePackageDesc::dotnet`), one with compute shaders the shader compiler (`GamePackageDesc::shaders`).

### C# scripts are compiled when packing

In the editor, C# scripts are compiled from source by Roslyn whenever they're loaded. A packed game compiles nothing:

- `packGame` compiles each script into its own assembly with the same path its errors name at run time (`game/Assets/Scripts/Coin.cs`), stored as `cooked/scripts/<AssetId>.dll`, and stores the API assembly the scripts reference as `Meow2.Api.dll`. One assembly per script keeps the editor's rule that each script is compiled and loaded on its own, so the same script behaves the same in both (rather than one `GameScripts.dll` for all of them).
- The API assembly carries a hash of the API's description (an `AssemblyMetadata("Meow2.ApiHash", …)` attribute). The Player's .NET host loads it instead of compiling the API, and refuses one whose hash doesn't match its engine's: such a game must be packed again.
- The host reaches Roslyn only through one lazily created object, so a game that only loads compiled scripts never loads the compiler's assemblies. The Player says at exit whether it did, and the smoke test checks it didn't. An exported game doesn't ship it.

## Running a package

`Packaging::openGame(files, path, log)` opens a package to run it: it checks the package (every offset, size and path, through `Package::open`), its manifest, that the project file and the start scene are in it, that this build runs its script language and, for C#, that the compiled scripts' API is there. Only then does it mount the project at `game/` and the cooked folder at `cooked/` (read-only), and return the manifest, the start scene's virtual path, the compiled scripts' folder and the API assembly's bytes. A package packed by another engine version is logged. `findGamePackage(folder)` finds the one `.m2pak` in a folder (none and several are errors). `Meow2Player` uses both ([Game](Game.md)).

## One script language per project

A project's scripts are all in one language, Lua or C#, chosen when the project is made and never changed (owner decision 2026-12-13). It's saved in the project file:

```toml
# Meow2 project: Assets/ holds what's imported, Scenes/ the scenes.
format = "meow2-project"
version = 1
name = "Cat Game"
# Every script of the project is in this language; it can't be changed.
scriptLanguage = "lua"
startScene = "Scenes/Main.m2scene"
loadingScene = "Scenes/Loading.m2scene"   # optional: shown while other scenes load
```

The same file holds the project's input actions (`[[actions]]`, [Input](Input.md#controls-and-actions)), which ship in the package. A file with actions is version 2, so an older editor refuses it instead of dropping them; without any it stays version 1. Its [collision layers](Physics.md#layers-in-a-project) (`[[collisionLayers]]`) ship the same way and make it version 3.

- **File → New project…** asks for the language before making the project (`project.open` with `scriptLanguage`).
- **Older projects** (made before 0.14, no `scriptLanguage`) ask once when they're opened, in the editor's window; the answer is saved. Cancel leaves the project without a language and asks next time. Agents use `project.setScriptLanguage`.
- **`script.create`** makes scripts only in the project's language, and none until it's chosen.
- **Play** runs only scripts in the project's language (`ScriptSceneDeps::projectLanguage`); a script in the other one is listed as an error, not run, and never deleted. `project.info` lists them (`scriptsInOtherLanguage`).
- The engine still builds both languages for the editor; a game uses only its own, and a Lua game ships nothing of .NET.

## The format

Everything is little-endian, written byte by byte. Version 1:

```
offset 0    header, 64 bytes
              magic "M2PAK\x1A\r\n" (8) · version u32 · flags u32 · table offset u64 · table size u64
              entry count u32 · table CRC-32 u32 · file size u64 · reserved (16)
offset 64   the files' bytes, each starting on a 16-byte boundary
table       one 48-byte record per file, sorted by path, then the paths (UTF-8)
              data offset u64 · stored size u64 · size u64 · path offset u32 · path length u16
              compression u8 (0 stored, 1 zstd) · reserved u8 · CRC-32 of the stored bytes u32 · reserved (12)
```

- **The table comes last**, so the writer streams files out as they're ready and then writes the table and goes back to fill in the header. The package is written to `<name>.m2pak.tmp` and renamed when it's complete, so a failed pack never leaves half a package under the real name.
- **Opening checks everything** before trusting it: the signature, the version (a newer one says it's from a newer engine), the file size against the header's (a truncated download is caught at once), the table's CRC-32, that every path is valid, sorted and unique, and that every file lies between the header and the table. Each read then checks its file's CRC-32, so a damaged file fails only its own read.
- **Compression per file**, not over the whole package: any file can be read without unpacking the others. Formats that are compressed already (PNG, JPEG, OGG, MP3, FLAC) are stored as they are, and so is anything zstd doesn't shrink. zstd's frames record their size, which must match the table's.
- **Paths** follow the [file system's rules](FileSystem.md#path-rules): `/` between components, no `.`, `..`, `\` or `:`, so nothing in a package can name a path outside it.

### Using it from C++

```cpp
// Writing: prepare (compress) on any thread, add in one.
Meow2::Result<FileSystem::PackageWriter> writer = FileSystem::PackageWriter::create("game.m2pak");
writer->add("scenes/main.m2scene", bytes);                          // zstd, level 19
writer->add("sprites/cat.png", png, FileSystem::PackageCompression::None);
Meow2::Result<FileSystem::PackageSummary> summary = writer->finish();

// Reading: open once, mount, read by virtual path.
std::shared_ptr<const FileSystem::Package> package = FileSystem::Package::open("game.m2pak").value();
files.mountPackage("game", package, "project");                    // the package's project/ folder as game/
Meow2::Result<std::string> scene = files.readText("game/Scenes/Main.m2scene");
```

A package mount is read-only (`writeFile` is `AccessDenied`) and has no native paths (`nativePath` is `Unsupported`). `Package` is immutable after `open()` and each read opens its own stream, so jobs can read from one package at once. Mounts share the package through a `shared_ptr`.

## How it works

- **`PackageFormat.h`** (private) holds the layout, the CRC-32 (the table-driven IEEE one zip and PNG use) and the zstd calls. zstd's contexts allocate through the engine's tracker under `MemTag::Assets` (its `ZSTD_customMem` hooks).
- **`packGame`** reads the project file first and refuses an incomplete project before touching anything else, then collects the files, reads them in batches (at most 256 files or 64 MiB at a time, so a large project isn't held in memory at once), compresses each batch on the job system in parallel (`preparePackageFile` is pure and thread-safe; zstd's high levels are the slow part), and writes them in order.
- **Why zstd:** it unpacks at well over 1 GB/s whatever the level, so a slow, small level-19 pack costs nothing at load time. Alternatives: LZ4 unpacks a little faster but packs larger; zlib/deflate is slower to unpack and larger; Oodle is commercial.
- **Why one file with a table** rather than a zip: a zip's table is at the end too, but it carries decades of variants (Zip64, data descriptors, encodings) that a reader must handle or refuse. Our table holds exactly what the engine needs, every field fixed size, checked as a whole by one CRC.
- **Why compile C# when packing:** Roslyn and the API's source cost seconds at start-up and tens of megabytes; a game's scripts don't change after packing, so the player pays for neither. A compile error is found when packing, not by a player.
- **Export** (`GameExport`): `start()` checks everything and compiles the C# on the calling thread (the .NET host is the main thread's), then a thread of its own compresses, with its own job system at half the PC's threads, and copies. It builds in a hidden folder beside the target (`.<name>.exporting`) and renames that into place at the end, so a failed or cancelled export never damages the last good one.
- **Finding the player** (`findPlayer`): every `Meow2Player` contains a marker, `[meow2-player|<configuration>|<version>]`, that the editor reads from the file without starting it. Build folders beside the editor's are only searched in a source tree (where a `CMakeCache.txt` is).
- **.NET beside the game:** a .NET installation is only files: `host/fxr/<version>/hostfxr.dll` and `shared/Microsoft.NETCore.App/<version>/`. The export copies those two from the .NET 10 the editor runs on, and the player looks in its own `dotnet/` folder before the PC's ([Scripting](Scripting.md#c-scripts)). The host's `deps.json` isn't copied: it lists the C# compiler, and .NET refuses to start a host with listed files missing.
- **The C++ runtime:** optimised builds put Visual C++'s redistributable DLLs in `redist/` beside the executables, where the export takes them from. Debug DLLs may not be redistributed, so a Debug export has none.
- **The installer** (`Installer.h`): `installerSource` writes a WiX source file and `wix build` turns it into an `.msi`, a small database Windows Installer reads, with the files in a compressed cabinet inside. It's built from the staging folder, before the export is swapped in, so it never holds settings or logs a game wrote into the last export, and a failed or cancelled one leaves the last export and installer alone. WiX's files go into `.<name>.installer`, removed at the end.
- **How Windows knows it's an update:** an MSI has an *upgrade code*, the same for every version of a product: the `gameId`. `MajorUpgrade` removes the installed version and puts the new one in its place. Windows compares only the first three numbers of a version, which is why a game's has three.
- **Why per user:** installing into Program Files needs an administrator, and a game there can't write its settings and logs beside itself.
- **Why WiX** rather than Inno Setup or NSIS: an `.msi` is Windows' own format, so companies and Microsoft's tools can install, update and remove it silently (`msiexec /i game.msi /qn`). The cost is the tool's licence and that a setup wizard with pages would need another WiX package.
- **Running WiX** (`Core/ChildProcess.h`, private): started without a shell or window, its output read through a pipe, in a *job object*, so cancelling ends it and everything it started.
- **Not yet:** signing, an icon of the game's own and a setup wizard; memory-mapping the package (the 16-byte alignment is there for it), streaming a file in pieces, signing or encrypting a package, patches.

## Tests

| Test | What it checks |
|---|---|
| `Platform.PackageTest.RoundTrip` | files come back byte for byte; compressible ones are compressed, PNGs and empty files stored; sorted, aligned; reads on 8 threads |
| `Platform.PackageTest.ListsFolders` | folders listed like a directory: each name once, sorted, a file `x.txt` beside a folder `x` |
| `Platform.PackageTest.RejectsDamage` | bad signature, newer version, truncated or appended to, a damaged table; a damaged file fails only its own read |
| `Platform.PackageTest.WriterRefusesBadPaths` | bad paths, bad levels, duplicates, writing after `finish()`; an abandoned writer leaves no file |
| `Platform.PackageTest.MountsInTheFileSystem` | a package (or one folder of it) mounted, read, listed; no writes, no native paths; the mount keeps the package alive |
| `Packaging.ProjectFile.ReadsAndWrites` | name, language and start scene round-trip; old files without a language read; bad and newer ones refused |
| `Packaging.GamePackagerTest.PacksAProject` | what goes in and what's left out, the manifest, compressed and stored files, reading the start scene through a mount |
| `Packaging.GamePackagerTest.RefusesIncompleteProjects` | no language, no start scene, a missing one, scripts in the other language (all listed); nothing written |
| `Packaging.GamePackagerTest.CompilesCSharp` | C# scripts packed as assemblies without their sources; without .NET, or with a script that doesn't compile (`path:line`), nothing is written |
| `Packaging.GamePackageTest.OpensAndMounts` | a packed game opens; project at `game/`, shaders at `cooked/`, read-only; the one package in a folder found, several refused |
| `Packaging.GamePackageTest.RefusesBadPackages` | a missing file, not a package, no manifest, a damaged one, a missing start scene, uncompiled C#; nothing mounted |
| `Scripting.CSharpScriptTest.RunsPrecompiled` | a script compiled ahead runs from its assembly on a host given the packed API, its errors at `path:line`; a broken API is refused |
| `Scripting.LuaScriptTest.OnlyTheProjectLanguage` | a script in the other language is reported and runs nothing; language ids round-trip |
| `Editor.SceneDocumentTest.ScriptLanguageIsChosenOnce` | set once, saved, never changed; new and older projects; scripts in the other language listed |
| `Editor.SceneDocumentTest.PacksTheProject` | `project.setStartScene` and `project.pack`, refusals, paths kept inside the project |
| `Packaging.GameExportTest.ExportsALuaGame` | what the folder holds, and nothing of the editor, the debug layer or .NET; the package opens under the game's name |
| `Packaging.GameExportTest.ReplacesOnlyItsOwnExport` | exporting again, under another name too, keeps the game's settings and logs; a folder with other files is refused untouched |
| `Packaging.GameExportTest.RefusesBadInput` | bad names, folders over the project or the player, no player, no start scene; nothing written |
| `Packaging.GameExportTest.CancelLeavesNothing` | cancelling or destroying a running export leaves the last one as it was |
| `Packaging.GameExportTest.ShipsDotNetForCSharp` | a C# game gets the host and the runtime, not the compiler; a script that doesn't compile stops it |
| `Packaging.PlayerBuild.FindsTheBestPlayer` | Release before RelWithDebInfo before Debug, of the same version; warnings; only build trees are searched |
| `Packaging.GameExportTest.BuildsAnInstaller` | a real `.msi` (skipped without WiX), unpacked with `msiexec /a`: the same files, not what a game wrote; names with `&`, `[` and `$(`; nothing of WiX's left, also when cancelled |
| `Packaging.GameExportTest.RefusesABadInstaller` | a bad version, publisher or ID; nothing written |
| `Packaging.Installer.*` | names escaped for XML, WiX and Windows Installer; which versions are accepted |
| `Packaging.ProjectFile.KeepsGameDetails` | version, publisher and ID round-trip; bad ones refused |
| `Player.Export.InstallerNeedsGameId` | `Meow2Packer --installer` without a `gameId` says which line to add |
| `Scripting.DotNetRuntime.FindsTheOneBesideTheHostFirst` | a runtime beside the host wins over the PC's; the newest of the right major version |
| `Player.Export.*`, `Smoke.Player.RunsExported*` | the fixture games exported and started from their own folder; the C# one on the .NET beside it |
| `Editor.ExportTest.*` | `project.export` and its state, only inside the project; a missing player; the window exports, shows how it ended and shows errors |
| `Editor.MainWindowTest.AsksForTheScriptLanguageOnce` | the window asks an older project once; Cancel asks again next time |
