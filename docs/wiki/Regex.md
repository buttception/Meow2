# Regex

Regular expressions for strings, in the engine (`Meow2/Core/Text/Regex.h`), the game UI's input fields and scripts. The engine's own, written so that **matching always takes linear time**: patterns come from scene files, players and scripts, and a pattern must never be able to hang the game.

## Quick start

```cpp
#include <Meow2/Core/Text/Regex.h>

using Meow2::Text::Regex;

const Meow2::Result<Regex> email = Regex::compile(R"((?<user>[\w.+-]+)@([\w-]+(?:\.[\w-]+)+))");
if (!email)
{
    // email.error().message: what's wrong and at which character, e.g. "unclosed group at 0"
}
if (const auto match = email->matchWhole("ann@example.com"))
{
    match->group("user"); // "ann"
    match->group(2);      // "example.com"
}
email->replace("a@b.com, c@d.com", "${user} at $2"); // "a at b.com, c at d.com"
```

```lua
-- In a script (Lua; C#: Regex.Test, Regex.Match, ...)
if regex.test("^\\d{4}$", pin) then ... end
local m = regex.match("(\\w+)@(\\w+)", text)       -- { whole, group 1, group 2 }, or {} when none
local words = regex.findAll("[a-z]+", text, "i")   -- flags: i (ignore case), m (multiline), s (dot matches \n)
local cleaned = regex.replace("\\s+", text, " ")
local parts = regex.split("\\s*,\\s*", "a , b,c")  -- { "a", "b", "c" }
```

In a `UiInputField`, `characterPattern` is a regex every typed character must match and `validPattern` one the whole text is checked against (its `valid` field). In the editor, `regex.test` tries a pattern over MCP before you put it in a field ([GameUi](GameUi.md#editor-and-mcp)).

## Syntax

ECMAScript-like, over UTF-8 code points (so `.` is one character, not one byte):

| Syntax | Meaning |
|---|---|
| `abc`, `\.` | Literals; `\` escapes punctuation |
| `.` | Any character but `\n` (any at all with the `s` flag) |
| `[abc]`, `[a-z]`, `[^…]` | Classes, ranges, negation |
| `\d \D \w \W \s \S` | ASCII digits, ASCII word characters (`[A-Za-z0-9_]`), Unicode spaces, and their opposites |
| `\n \r \t \f \v \0`, `\xHH`, `\uHHHH`, `\u{H…}` | Control characters and code points |
| `^ $` | Start and end of the text (of each line with the `m` flag) |
| `\b \B` | A word boundary, and not one |
| `(…)`, `(?:…)`, `(?<name>…)` | A capturing, non-capturing and named group |
| `a\|b` | Either; the leftmost alternative that matches wins |
| `* + ? {m} {m,} {m,n}` | Repeats (at most 1000); a trailing `?` makes them lazy |

With `i` (`RegexOptions::ignoreCase`), letters match either case, for Latin, Greek and Cyrillic.

**Not supported:** backreferences (`\1`) and lookaround (`(?=…)`, `(?<=…)`), because both need backtracking (below), and Unicode property classes (`\p{L}`). A pattern using them doesn't compile, and the error says where.

## The API

| Function | Returns |
|---|---|
| `Regex::compile(pattern, options)` | `Result<Regex>`: the compiled pattern, or an error naming the problem and its position |
| `matches(text)` | Whether the whole text matches |
| `matchWhole(text)` | The match of the whole text, with its groups, or none |
| `search(text, start)` / `test(text)` | The first match at or after `start` / whether there is one |
| `findAll(text, maxCount)` | Every match, left to right, not overlapping (an empty match moves on one character) |
| `replace(text, replacement, maxCount)` | The text with matches replaced: `$0`–`$9`, `${n}`, `${name}`, `$&` (the match), `$$` (a `$`) |
| `split(text, maxParts)` | The pieces between matches |

A `RegexMatch` holds the searched text as a view: `text()`, `span()` (byte offsets), `group(i)`, `group(name)`, `groupSpan(i)` (`matched()` is false for a group that took no part). A compiled `Regex` is immutable and cheap to copy (it shares its program), so it can be used from any thread.

`Meow2/Core/Text/Utf8.h` has the UTF-8 helpers the regex and the input field share: `decodeUtf8`, `previousUtf8`, `appendUtf8`, `utf8Length`, `toLower`, `toUpper`.

## How it works

A regex is a small machine. `compile` parses the pattern into a tree, then turns the tree into a **program** of a few instructions: *match this character or class*, *split* (try two paths), *jump*, *save* (a group starts or ends here), *assert* (`^`, `$`, `\b`) and *match*. That program is a Thompson NFA: a graph where, at a split, the machine may be in both places at once.

There are two ways to run it:

- **Backtracking** (`std::regex`, PCRE, .NET, JavaScript): follow one path; on a dead end, go back to the last split and try the other. Simple, and it allows backreferences, but a pattern like `(a*)*b` on `aaaaaaaaaaaaaaaaaaaaaaaaaaaac` has to try every way of dividing the `a`s between the two stars before it gives up: 2ⁿ paths, so 30 characters already take seconds. This is "catastrophic backtracking", and it has taken down real services (it's called ReDoS when someone does it on purpose).
- **Simulating every path at once** (Thompson's construction, RE2, Rust's `regex`, Go's `regexp`), which this engine does: keep the list of *every* instruction the machine could be at, and step them all forward together, one input character at a time. Two paths that reach the same instruction are merged, so the list is never longer than the program. The work is at most *text length × program size*, whatever the pattern and the text. `Core.Regex.LinearTime` runs `(a*)*b` on a long string of `a`s to check it.

To also report **groups**, each path in the list carries its own group positions (a **Pike VM**, after Rob Pike). The paths are kept in priority order, so when two meet the one that would have been tried first by a backtracker keeps its place: matches and groups come out exactly as Perl's leftmost-first rules say (`a|ab` on `ab` matches `a`), and lazy repeats work by putting their "stop" branch first.

Repeats with counts (`a{2,5}`) are copied out into the program, so their size counts; that's why counts are capped at 1000 and a program at a fixed number of instructions (`Regex::c_maxRepeat`, `c_maxProgramSize`). With `i`, literals are stored lower-cased and each character is lower-cased as it's read.

### Why our own

- `std::regex` backtracks (so does every standard library's), is slow, works on bytes rather than UTF-8 characters, and behaves differently on MSVC and libstdc++, which breaks the same-everywhere rule scripts follow.
- RE2 or Rust's `regex` would be new dependencies (RE2 pulls in Abseil); the subset a game needs is a few hundred lines.
- Lua's own patterns aren't regexes (no alternation) and exist only in Lua; .NET's `Regex` backtracks and exists only in C#. One engine behind `scriptApi()` gives both languages the same matches.

## Tests

| Test | What it checks |
|---|---|
| `Core.Regex.Syntax` | Literals, classes, escapes, anchors, boundaries, repeats and laziness, alternation order |
| `Core.Regex.Errors` | Every malformed pattern refused with its position: unclosed groups and classes, bad ranges and escapes, backreferences, lookaround, too many repeats |
| `Core.Regex.Captures` | Group positions, named groups, groups that took no part, the last iteration of a repeated group |
| `Core.Regex.ReplaceSplitFindAll` | Replacement syntax, empty matches, limits |
| `Core.Regex.LinearTime` | Patterns that are exponential for a backtracker finish in linear time |
| `Core.Regex.Utf8`, `Core.Regex.ShorthandThenDash` | Matching by code point, case folding beyond ASCII; `[\w-]` |
| `Core.Utf8.DecodeEncode`, `Core.Utf8.CaseMapping` | The UTF-8 helpers, invalid bytes, case ranges |

## Further reading

- Russ Cox, [Regular Expression Matching Can Be Simple And Fast](https://swtch.com/~rsc/regexp/regexp1.html) and [Regular Expression Matching: the Virtual Machine Approach](https://swtch.com/~rsc/regexp/regexp2.html): the technique this engine follows.
- [RE2 syntax](https://github.com/google/re2/wiki/Syntax): the same trade-off, in Google's engine.
