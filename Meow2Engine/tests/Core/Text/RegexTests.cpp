/// @file
/// @brief Tests for Text::Regex: syntax, errors, captures, replace/split/findAll, linear time, UTF-8.

#include <Meow2/Core/Text/Regex.h>

#include <gtest/gtest.h>

#include <chrono>
#include <string>
#include <vector>

using Meow2::Text::Regex;
using Meow2::Text::RegexOptions;

namespace
{
Regex compiled(std::string_view pattern, RegexOptions options = {})
{
    auto regex = Regex::compile(pattern, options);
    EXPECT_TRUE(regex.has_value()) << pattern << ": " << (regex ? "" : regex.error().message);
    return regex ? *regex : *Regex::compile("");
}

/// @brief The first match's text, or "<none>".
std::string first(std::string_view pattern, std::string_view text, RegexOptions options = {})
{
    const auto match = compiled(pattern, options).search(text);
    return match ? std::string{match->text()} : std::string{"<none>"};
}
} // namespace

// T1: each case is what Perl and JavaScript find for the same pattern and text.
TEST(Regex, Syntax)
{
    struct Case
    {
        const char* pattern;
        const char* text;
        const char* expected;
    };
    const std::vector<Case> cases{
        {"abc", "xxabcxx", "abc"},
        {"a.c", "abc a\nc", "abc"},
        {"[a-c]+", "xxbcaxd", "bca"},
        {"[^a-c]+", "abcxyzab", "xyz"},
        {"[a-]+", "z-a-b", "-a-"},
        {"\\d+", "abc 2026 x", "2026"},
        {"\\D+", "12ab34", "ab"},
        {"\\w+", "  hello_world1 !", "hello_world1"},
        {"\\s+", "a \t\nb", " \t\n"},
        {"[\\d.]+", "v1.25b", "1.25"},
        {"[\\D]+", "12ab34", "ab"},
        {"^ab", "abab", "ab"},
        {"ab$", "abab", "ab"},
        {"\\bcat\\b", "concat cat", "cat"},
        {"\\Bcat", "concat cat", "cat"},
        {"colou?r", "the color", "color"},
        {"a{3}", "aaaaa", "aaa"},
        {"a{2,}", "aaaaa", "aaaaa"},
        {"a{2,3}", "aaaaa", "aaa"},
        {"a{2,3}?", "aaaaa", "aa"},
        {"x{,3}", "x{,3}", "x{,3}"}, // not a count: a literal '{'
        {"a{", "a{", "a{"},
        {"<.+>", "<a><b>", "<a><b>"},
        {"<.+?>", "<a><b>", "<a>"},
        {"cat|category", "category", "cat"}, // the leftmost alternative wins, not the longest
        {"category|cat", "category", "category"},
        {"(?:ab)+", "abababx", "ababab"},
        {"\\x41\\u0042\\u{43}", "ABC", "ABC"},
        {"\\.\\*\\+\\?\\(\\)\\[\\]\\{\\}\\|\\\\\\^\\$", ".*+?()[]{}|\\^$", ".*+?()[]{}|\\^$"},
        {"[\\]a]+", "x]a]y", "]a]"},
        {"\\t", "a\tb", "\t"},
        {"", "abc", ""},
        {"a*", "bbb", ""},
        {"x*", "", ""},
    };
    for (const Case& c : cases)
    {
        EXPECT_EQ(first(c.pattern, c.text), c.expected) << "pattern " << c.pattern;
    }
    EXPECT_EQ(first("abc", "xyz"), "<none>");
    EXPECT_EQ(first("^b", "ab"), "<none>");

    // Options.
    EXPECT_EQ(first("hello", "Say HeLLo", {.ignoreCase = true}), "HeLLo");
    EXPECT_EQ(first("[a-z]+", "ABC", {.ignoreCase = true}), "ABC");
    EXPECT_EQ(first("^b$", "a\nb\nc", {.multiline = true}), "b");
    EXPECT_EQ(first("^b$", "a\nb\nc"), "<none>");
    EXPECT_EQ(first("a.b", "a\nb", {.dotAll = true}), "a\nb");

    // Whole-text matching.
    const Regex digits = compiled("\\d+");
    EXPECT_TRUE(digits.matches("2026"));
    EXPECT_FALSE(digits.matches("2026a"));
    EXPECT_FALSE(digits.matches(""));
    EXPECT_TRUE(compiled("a|ab").matches("ab")) << "the whole text: the second alternative must be tried";
    EXPECT_TRUE(compiled("[^@\\s]+@[^@\\s]+\\.\\w+").matches("cat@meow2.dev"));
    EXPECT_TRUE(compiled("abc").test("xxabcxx"));

    // Searching from an offset still sees what comes before it.
    const auto later = compiled("\\bb").search("ab b", 1);
    ASSERT_TRUE(later.has_value());
    EXPECT_EQ(later->span().begin, 3U);
}

// T2: broken patterns are refused with a reason and the byte offset of the problem.
TEST(Regex, Errors)
{
    struct Case
    {
        const char* pattern;
        const char* message;
    };
    const std::vector<Case> cases{
        {"(ab", "missing ) at 0"},
        {"ab)", "unmatched ) at 2"},
        {"[a-", "missing ] at 0"},
        {"[z-a]", "range out of order at 1"},
        {"*a", "nothing to repeat at 0"},
        {"a**", "nothing to repeat at 2"},
        {"a{3,1}", "{m,n} with m above n at 1"},
        {"a{1001}", "count above 1000 at 1"},
        {"^*", "nothing to repeat at 1"},
        {"\\1", "backreferences aren't supported (they need backtracking) at 0"},
        {"(?=a)", "lookahead isn't supported (it needs backtracking) at 0"},
        {"(?<=a)", "lookbehind isn't supported (it needs backtracking) at 0"},
        {"(?<1a>x)", "bad group name at 0"},
        {"(?<n>a)(?<n>b)", "group name used twice at 7"},
        {"\\q", "unknown escape at 0"},
        {"\\x4", "bad \\x or \\u escape at 0"},
        {"ab\\", "\\ at the end at 2"},
    };
    for (const Case& c : cases)
    {
        const auto regex = Regex::compile(c.pattern);
        ASSERT_FALSE(regex.has_value()) << c.pattern;
        EXPECT_EQ(regex.error().message, c.message) << c.pattern;
        EXPECT_EQ(regex.error().code, Meow2::ErrorCode::InvalidArgument);
    }
    // A nested count that would grow past the program limit.
    const auto huge = Regex::compile("((a{1000}){1000}){1000}");
    ASSERT_FALSE(huge.has_value());
    EXPECT_NE(huge.error().message.find("pattern too large"), std::string::npos);
}

// T3: numbered and named groups, groups that don't take part, greedy and lazy captures.
TEST(Regex, Captures)
{
    const Regex date = compiled("(?<year>\\d{4})-(\\d\\d)-(?<day>\\d\\d)");
    EXPECT_EQ(date.captureCount(), 3U);
    EXPECT_EQ(date.groupIndex("day"), 3U);
    EXPECT_FALSE(date.groupIndex("month").has_value());
    const auto match = date.search("on 2026-12-12!");
    ASSERT_TRUE(match.has_value());
    EXPECT_EQ(match->group(0), "2026-12-12");
    EXPECT_EQ(match->group("year"), "2026");
    EXPECT_EQ(match->group(2), "12");
    EXPECT_EQ(match->group("day"), "12");
    EXPECT_EQ(match->groupSpan(1).begin, 3U);
    EXPECT_EQ(match->group(9), "");

    const auto optional = compiled("a(b)?c").search("ac");
    ASSERT_TRUE(optional.has_value());
    EXPECT_FALSE(optional->groupSpan(1).matched());

    const auto alternatives = compiled("(a)|(b)").search("b");
    ASSERT_TRUE(alternatives.has_value());
    EXPECT_FALSE(alternatives->groupSpan(1).matched());
    EXPECT_EQ(alternatives->group(2), "b");

    EXPECT_EQ(compiled("(a+)(a*)").search("aaaa")->group(1), "aaaa");
    EXPECT_EQ(compiled("(a+?)(a*)").search("aaaa")->group(1), "a");
    EXPECT_EQ(compiled("(\\w+)\\s(\\w+)").matchWhole("hello world")->group(2), "world");
    // The last iteration of a repeated group is the one kept, as in Perl.
    EXPECT_EQ(compiled("(?:(\\w)-)+").search("a-b-c-")->group(1), "c");
}

// T4: replace templates, findAll and split, including empty matches.
TEST(Regex, ReplaceSplitFindAll)
{
    const Regex date = compiled("(?<y>\\d{4})-(\\d\\d)");
    EXPECT_EQ(date.replace("2026-12 and 2027-01", "$2/${y}"), "12/2026 and 01/2027");
    EXPECT_EQ(date.replace("2026-12 and 2027-01", "[$&]", 1), "[2026-12] and 2027-01");
    EXPECT_EQ(date.replace("2026-12", "$$1 ${1} $9 ${nope} $x"), "$1 2026   $x");
    EXPECT_EQ(compiled("a*").replace("baaac", "-"), "-b--c-");
    EXPECT_EQ(compiled("x").replace("abc", "-"), "abc");

    const auto all = compiled("\\d+").findAll("a1b22c333");
    ASSERT_EQ(all.size(), 3U);
    EXPECT_EQ(all[2].text(), "333");
    EXPECT_EQ(compiled("\\d+").findAll("a1b22c333", 2).size(), 2U);
    EXPECT_EQ(compiled("").findAll("ab").size(), 3U) << "empty matches at 0, 1 and 2";
    EXPECT_EQ(compiled("").findAll("é").size(), 2U) << "an empty match steps a whole code point";

    const auto commas = compiled(",").split("a,b,,c,");
    ASSERT_EQ(commas.size(), 5U);
    EXPECT_EQ(commas[2], "");
    EXPECT_EQ(commas[3], "c");
    EXPECT_EQ(commas[4], "");
    const auto chars = compiled("").split("abc");
    ASSERT_EQ(chars.size(), 3U);
    EXPECT_EQ(chars[1], "b");
    const auto words = compiled("\\s*,\\s*").split("one , two,three", 2);
    ASSERT_EQ(words.size(), 2U);
    EXPECT_EQ(words[1], "two,three");
    EXPECT_EQ(compiled(",").split("").size(), 1U);
}

// T5: patterns that take exponential time in a backtracking engine finish quickly on long text.
TEST(Regex, LinearTime)
{
    const std::string text(100000, 'a');
    const auto start = std::chrono::steady_clock::now();
    EXPECT_FALSE(compiled("(a*)*b").test(text));
    EXPECT_FALSE(compiled("(a|aa)+$b").test(text));
    EXPECT_TRUE(compiled("(a|aa)+$").matches(text));
    EXPECT_FALSE(compiled("(x+x+)+y").test(std::string(5000, 'x')));
    EXPECT_TRUE(compiled("(?:a?){1000}a{1000}").matches(std::string(1000, 'a')))
        << "deep optional chains, no recursion";
    const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    EXPECT_LT(seconds, 10.0) << "a backtracking engine would never finish these";
}

// T6: '.' and classes take whole code points; case folding beyond ASCII.
TEST(Regex, Utf8)
{
    EXPECT_EQ(first("^.$", "é"), "é");
    EXPECT_EQ(first("^..$", "猫ね"), "猫ね");
    EXPECT_EQ(first("[à-ÿ]+", "caféé!"), "éé");
    EXPECT_EQ(first("[^a-z]", "abc猫"), "猫");
    EXPECT_EQ(first("\\u{1F431}", "cat 🐱"), "🐱");
    EXPECT_EQ(first("ÉCOLE", "école", {.ignoreCase = true}), "école");
    EXPECT_EQ(first("кот", "КОТ", {.ignoreCase = true}), "КОТ");
    EXPECT_EQ(first("\\s", "a　b"), "　");
    EXPECT_EQ(first(".", "\xff"), "\xff") << "an invalid byte is one character";
}

// A shorthand class can't start a range, so a '-' after it is a literal, as in JavaScript.
TEST(Regex, ShorthandThenDash)
{
    EXPECT_EQ(first("[\\d-z]+", "x1-z9y"), "1-z9");
}
