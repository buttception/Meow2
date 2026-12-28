# Reporting bugs

For problems found while making a game with Meow2. They're reported **in the engine's repository**, fixed there, and reach the game in the next release ([Releases](Releases.md)).

Open **[New issue](https://github.com/buttception/Meow2/issues/new/choose)** and pick **Bug** or **Missing feature**.

## Is it the engine or the game?

Try it in an empty project. If it happens there too, it's the engine, and that small project is the best report there is. If you can't tell, report it anyway and say so.

## What to include

| What | Where to find it |
|---|---|
| Version | the first lines of the log: `Meow2Editor started: engine 1.0.0+g1a2b3c4`. The part after `+g` is the exact commit |
| Log | `logs/Meow2<App>_<date>_<time>.log` next to the `.exe` ([Logging](Logging.md)); an exported game writes its own next to itself |
| Crash dump | the `.dmp` beside that log ([CrashDumps](CrashDumps.md)). It can only be read with the `.pdb` files of the same build, which every release zip contains |
| Wrong picture | a screenshot, the graphics card, and whether it also happens with the other graphics API |
| Script error | the script and the error with its line number |

**The repository is public.** A crash dump holds pieces of the program's memory, and a log holds folder names, often with your user name. Leave out what shouldn't be seen, and say that you have it.

## From an agent working on the game

`gh issue create` doesn't use the forms, so give the same answers as headings:

```
gh issue create --repo buttception/Meow2 --label bug --title "<what goes wrong, in one line>" --body-file report.md
```

```
## What happens, and what should happen instead
## Steps to make it happen
## Where, and how bad is it        (editor / Play / exported game; blocks the game / crash / workaround / small)
## Version and system              (from the log; graphics card and API)
## Log
```

Look through the open issues first (`gh issue list --repo buttception/Meow2 --search "<words>"`). Don't work around an engine bug in the game without reporting it, and leave a comment with the issue's address at the workaround, so it can be removed later.

## What happens next

1. The bug is made to happen here, as a test that fails.
2. It's fixed on `main`, with that test, in a PR that closes the issue. Bugs that block the game go first.
3. When enough is fixed, or something blocks the game, a new version is released.
4. The game moves to that version and removes its workaround.

See also: [Releases](Releases.md), AGENTS.md §2.8.
