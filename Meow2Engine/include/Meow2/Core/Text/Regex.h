/// @file
/// @brief Regular expressions that always run in linear time: an RE2-style engine of our own.
///
/// Patterns come from scene files, input fields and scripts, so they're untrusted. A backtracking engine
/// (`std::regex`, PCRE) can take exponential time on patterns like `(a*)*b`; this one simulates every possible path
/// at once (a Pike VM over a Thompson NFA), so matching costs at most (text length × pattern size) steps, whatever
/// the pattern. In exchange it has no backreferences and no lookaround, which need backtracking.
///
/// Syntax (ECMAScript-like, over UTF-8 code points):
/// - literals; `.` (any code point but `\n`, or any with RegexOptions::dotAll); `\` escapes punctuation;
/// - classes `[abc]`, `[a-z]`, `[^…]`; `\d \D \w \W \s \S` (ASCII digits and word characters, Unicode spaces);
/// - `\n \r \t \f \v \0`, `\xHH`, `\uHHHH`, `\u{H…}`;
/// - anchors `^ $` (text, or lines with RegexOptions::multiline), `\b \B` (word boundary);
/// - groups `(…)`, non-capturing `(?:…)`, named `(?<name>…)`; alternation `a|b` (the leftmost that matches wins);
/// - quantifiers `* + ? {m} {m,} {m,n}` (at most 1000), lazy with a trailing `?`.
/// @see https://swtch.com/~rsc/regexp/regexp2.html for the technique.

#pragma once

#include <Meow2/Core/Result.h>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace Meow2::Text
{
/// @brief How a pattern matches. Plain data.
struct RegexOptions
{
    bool ignoreCase = false; ///< Letters match either case (Text::toLower()'s ranges: Latin, Greek, Cyrillic).
    bool multiline = false;  ///< `^` and `$` also match at the start and end of each line.
    bool dotAll = false;     ///< `.` also matches `\n`.
};

/// @brief Where a group matched: byte offsets into the searched text. Plain data.
struct RegexSpan
{
    std::size_t begin = std::string_view::npos; ///< First byte; npos when the group took no part in the match.
    std::size_t end = std::string_view::npos;   ///< One past the last byte.

    /// @brief Whether the group took part in the match.
    /// @return `true` when it has a position.
    [[nodiscard]] bool matched() const noexcept
    {
        return begin != std::string_view::npos;
    }
};

/// @brief One match: the whole match (group 0) and every capturing group, in the text it was found in.
///
/// @par Thread safety
/// Immutable after construction.
/// @par Lifetime
/// It views the searched text, which must outlive it.
class RegexMatch
{
public:
    /// @brief Makes a match over @p subject.
    /// @param subject The searched text.
    /// @param groups  Group 0 (the whole match) then each capturing group, in pattern order.
    /// @param names   The names of named groups, by group number (empty for unnamed ones).
    RegexMatch(std::string_view subject, std::vector<RegexSpan> groups,
               std::shared_ptr<const std::vector<std::string>> names);

    /// @brief The whole match's position.
    /// @return Group 0's span.
    [[nodiscard]] RegexSpan span() const noexcept
    {
        return m_groups[0];
    }

    /// @brief The matched text.
    /// @return Group 0's text.
    [[nodiscard]] std::string_view text() const noexcept
    {
        return group(0);
    }

    /// @brief The number of groups, group 0 included.
    /// @return 1 + the pattern's capturing groups.
    [[nodiscard]] std::size_t groupCount() const noexcept
    {
        return m_groups.size();
    }

    /// @brief A group's text.
    /// @param index The group number; 0 is the whole match.
    /// @return Its text; empty when it didn't take part or doesn't exist.
    [[nodiscard]] std::string_view group(std::size_t index) const noexcept;

    /// @brief A named group's text.
    /// @param name The group's name.
    /// @return Its text; empty when it didn't take part or there's no such name.
    [[nodiscard]] std::string_view group(std::string_view name) const noexcept;

    /// @brief A group's position.
    /// @param index The group number.
    /// @return Its span; unmatched (npos) when it didn't take part or doesn't exist.
    [[nodiscard]] RegexSpan groupSpan(std::size_t index) const noexcept;

private:
    std::string_view m_subject;
    std::vector<RegexSpan> m_groups;
    std::shared_ptr<const std::vector<std::string>> m_names;
};

/// @brief A compiled regular expression.
///
/// @par Thread safety
/// Immutable after compile(): any number of threads may match with one Regex at once (each call has its own
/// working memory).
class Regex
{
public:
    /// @brief The largest count a `{m,n}` quantifier may use.
    static constexpr int c_maxRepeat = 1000;
    /// @brief The most instructions a compiled pattern may have (a nested `{1000}` would otherwise grow without
    ///        bound).
    static constexpr std::size_t c_maxProgramSize = 100000;

    /// @brief Compiles a pattern.
    /// @param pattern UTF-8 pattern text.
    /// @param options How it matches.
    /// @return The regex, or `InvalidArgument` with a message that ends in the byte offset of the problem
    ///         (e.g. "missing ) at 4").
    [[nodiscard]] static Result<Regex> compile(std::string_view pattern, RegexOptions options = {});

    /// @brief Whether the whole of @p text matches (as if the pattern were `^(?:…)$`, without multi-line).
    /// @param text The text.
    /// @return `true` on a match of all of it.
    [[nodiscard]] bool matches(std::string_view text) const;

    /// @brief Whether the whole of @p text matches, with its groups.
    /// @param text The text.
    /// @return The match, or nothing.
    [[nodiscard]] std::optional<RegexMatch> matchWhole(std::string_view text) const;

    /// @brief Finds the first match at or after @p start: the leftmost one, and among those starting there the one
    ///        the pattern prefers (alternatives left to right, greedy or lazy as written).
    /// @param text  The text.
    /// @param start A byte offset to start at; `^`, `\b` and friends still see the text before it.
    /// @return The match, or nothing.
    [[nodiscard]] std::optional<RegexMatch> search(std::string_view text, std::size_t start = 0) const;

    /// @brief Whether @p text contains a match anywhere.
    /// @param text The text.
    /// @return `true` when search() finds one.
    [[nodiscard]] bool test(std::string_view text) const
    {
        return search(text).has_value();
    }

    /// @brief Every match that doesn't overlap the one before, left to right. After an empty match the search moves
    ///        on by one code point, so it always ends.
    /// @param text     The text.
    /// @param maxCount The most matches to return; 0 for all.
    /// @return The matches.
    [[nodiscard]] std::vector<RegexMatch> findAll(std::string_view text, std::size_t maxCount = 0) const;

    /// @brief Replaces matches with @p replacement, in which `$0`…`$9` and `${n}` insert a group, `${name}` a named
    ///        group, `$&` the whole match and `$$` a `$`; any other `$` is kept as it is.
    /// @param text        The text.
    /// @param replacement The replacement template.
    /// @param maxCount    The most matches to replace; 0 for all.
    /// @return The new text.
    [[nodiscard]] std::string replace(std::string_view text, std::string_view replacement,
                                      std::size_t maxCount = 0) const;

    /// @brief Splits @p text at the matches, as JavaScript's `split` does: empty fields between neighbouring matches
    ///        are kept, and an empty match splits between code points.
    /// @param text     The text.
    /// @param maxParts The most parts to return (the last one holds the rest); 0 for all.
    /// @return The parts, views into @p text.
    [[nodiscard]] std::vector<std::string_view> split(std::string_view text, std::size_t maxParts = 0) const;

    /// @brief The number of capturing groups (group 0 not counted).
    /// @return How many `(…)` and `(?<name>…)` groups the pattern has.
    [[nodiscard]] std::size_t captureCount() const noexcept;

    /// @brief The number of a named group.
    /// @param name The name.
    /// @return Its group number, or nothing.
    [[nodiscard]] std::optional<std::size_t> groupIndex(std::string_view name) const noexcept;

    /// @brief The pattern it was compiled from.
    /// @return The pattern text.
    [[nodiscard]] const std::string& pattern() const noexcept;

    /// @brief The options it was compiled with.
    /// @return The options.
    [[nodiscard]] const RegexOptions& options() const noexcept;

    /// @brief The compiled program's size, for tests and limits.
    /// @return Its number of instructions.
    [[nodiscard]] std::size_t programSize() const noexcept;

    /// @brief The compiled form (instructions and character classes). Defined in Regex.cpp.
    struct Program;

private:
    explicit Regex(std::shared_ptr<const Program> program);

    /// @brief Runs the machine once from @p start.
    [[nodiscard]] std::optional<RegexMatch> execute(std::string_view text, std::size_t start, bool anchored,
                                                    bool wholeText) const;

    std::shared_ptr<const Program> m_program; ///< Shared: copies of a Regex are cheap and immutable.
};
} // namespace Meow2::Text
