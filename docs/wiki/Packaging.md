# Packaging

A game ships as **one package file** (`.m2pak`): a header, every file's bytes, and a table that says where each file starts and ends (owner decision 2026-12-13). Files are compressed with **zstd** one by one and unpacked in memory when they're read, so nothing is ever extracted to disk. The [file system](FileSystem.md) mounts a package like a folder, so code that reads files doesn't know the difference.

This page covers M13 PR 1 (the format, packing a project, the project's one script language) and PR 2 (C# compiled when packing, `Meow2Packer`, opening a package to run it). `Meow2Player`, which runs packages, is on the [Game](Game.md) page. The editor's export command comes next ([milestones.md](../../milestones.md) M13).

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
```

The package goes to `Builds/<name>.m2pak` in the project unless `--output` says otherwise. It exits with 0 when packed, 1 when the project is refused (the reason on stderr, e.g. C# errors with `path:line`) and 2 for bad arguments.

### What goes in

| In the package | From |
|---|---|
| `package.toml` | the manifest: format, version, the game's name, the engine version that packed it, the script language, the start scene, the project file's name |
| `project/<name>.m2project` | the project file |
| `project/Assets/**`, `project/Scenes/**` | everything in the project's `Assets/` and `Scenes/` folders, `.meta` files included |
| `cooked/**` | the engine's cooked shaders (the `cooked` mount next to the editor) |
| `cooked/scripts/<AssetId>.dll`, `cooked/scripts/Meow2.Api.dll` | a C# project's scripts, compiled one assembly per script, and the API they were compiled against |

Left out: a C# project's `.cs` sources (their `.meta` files stay, so the scripts are still assets), `Previews/`, `Builds/` (so a package never contains the last one) and anything else beside the two folders, files whose names start with `.` (`.DS_Store`) and leftovers of interrupted saves (`*.tmp`).

### What's refused

Nothing is written when the project has no script language, no start scene, a start scene that isn't in `Assets/` or `Scenes/`, **scripts in the other language** (listed in the error, so they can be rewritten or removed), or **C# that doesn't compile** (every error, with `path:line`). A C# project needs .NET to pack (`GamePackageDesc::dotnet`).

### C# scripts are compiled when packing

In the editor, C# scripts are compiled from source by Roslyn whenever they're loaded. A packed game compiles nothing:

- `packGame` compiles each script into its own assembly with the same path its errors name at run time (`game/Assets/Scripts/Coin.cs`), stored as `cooked/scripts/<AssetId>.dll`, and stores the API assembly the scripts reference as `Meow2.Api.dll`. One assembly per script keeps the editor's rule that each script is compiled and loaded on its own, so the same script behaves the same in both (rather than one `GameScripts.dll` for all of them).
- The API assembly carries a hash of the API's description (an `AssemblyMetadata("Meow2.ApiHash", …)` attribute). The Player's .NET host loads it instead of compiling the API, and refuses one whose hash doesn't match its engine's: such a game must be packed again.
- The host reaches Roslyn only through one lazily created object, so a game that only loads compiled scripts never loads the compiler's assemblies. The Player says at exit whether it did, and the smoke test checks it didn't. (The shipped `dotnet/` folder still holds Roslyn: trimming it is the export PR's job.)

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
```

- **File → New project…** asks for the language before making the project (`project.open` with `scriptLanguage`).
- **Older projects** (made before 0.14, no `scriptLanguage`) ask once when they're opened, in the editor's window; the answer is saved. Cancel leaves the project without a language and asks next time. Agents use `project.setScriptLanguage`.
- **`script.create`** makes scripts only in the project's language, and none until it's chosen.
- **Play** runs only scripts in the project's language (`ScriptSceneDeps::projectLanguage`); a script in the other one is listed as an error, not run, and never deleted. `project.info` lists them (`scriptsInOtherLanguage`).
- The engine still builds both languages for the editor; a game will need only its own (PR 2 and 3).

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
- **Not yet:** memory-mapping the package (the 16-byte alignment is there for it), streaming a file in pieces, signing or encrypting a package, patches.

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
| `Editor.MainWindowTest.AsksForTheScriptLanguageOnce` | the window asks an older project once; Cancel asks again next time |
