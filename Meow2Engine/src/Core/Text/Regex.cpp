/// @file
/// @brief Regex: a parser that builds a syntax tree, a compiler that turns it into a Pike VM program, and the VM.
///
/// The VM keeps one "thread" per program position that can still match, in priority order, and steps all of them
/// over the text one code point at a time. A position is visited at most once per step, so the work per step is
/// bounded by the program size whatever the pattern, which is what makes matching linear (Russ Cox, "Regular
/// Expression Matching: the Virtual Machine Approach").

#include <Meow2/Core/Text/Regex.h>
#include <Meow2/Core/Text/Utf8.h>

#include <algorithm>
#include <charconv>
#include <iterator>
#include <limits>
#include <utility>

namespace Meow2::Text
{
namespace
{
using Range = std::pair<char32_t, char32_t>;
constexpr char32_t c_maxCodepoint = 0x10FFFF;

/// @brief A set of code points as sorted, non-overlapping ranges.
struct CharClass
{
    std::vector<Range> ranges{};
    bool negated = false;

    void add(char32_t lo, char32_t hi)
    {
        ranges.emplace_back(lo, hi);
    }

    /// @brief Sorts and merges the ranges, so contains() can binary-search them.
    void normalise()
    {
        std::sort(ranges.begin(), ranges.end());
        std::vector<Range> merged;
        for (const Range& range : ranges)
        {
            if (!merged.empty() && range.first <= merged.back().second + 1)
            {
                merged.back().second = std::max(merged.back().second, range.second);
            }
            else
            {
                merged.push_back(range);
            }
        }
        ranges = std::move(merged);
    }

    [[nodiscard]] bool rawContains(char32_t c) const noexcept
    {
        const auto it = std::upper_bound(ranges.begin(), ranges.end(), c,
                                         [](char32_t value, const Range& range) { return value < range.first; });
        return it != ranges.begin() && c <= std::prev(it)->second;
    }

    /// @brief Whether @p c is in the set; ignoring case, either case of @p c counts.
    [[nodiscard]] bool contains(char32_t c, bool ignoreCase) const noexcept
    {
        bool inside = rawContains(c);
        if (!inside && ignoreCase)
        {
            inside = rawContains(toLower(c)) || rawContains(toUpper(c));
        }
        return inside != negated;
    }
};

void addDigits(CharClass& set)
{
    set.add(U'0', U'9');
}

void addWord(CharClass& set)
{
    set.add(U'0', U'9');
    set.add(U'A', U'Z');
    set.add(U'_', U'_');
    set.add(U'a', U'z');
}

void addSpaces(CharClass& set)
{
    // ECMAScript's \s: ASCII white space and the Unicode space separators.
    set.add(U'\t', U'\r');
    set.add(U' ', U' ');
    set.add(0xA0, 0xA0);
    set.add(0x1680, 0x1680);
    set.add(0x2000, 0x200A);
    set.add(0x2028, 0x2029);
    set.add(0x202F, 0x202F);
    set.add(0x205F, 0x205F);
    set.add(0x3000, 0x3000);
    set.add(0xFEFF, 0xFEFF);
}

/// @brief Adds everything outside @p set (normalised) to @p out: `[\D]` inside a class needs the complement itself.
void addComplement(const CharClass& set, CharClass& out)
{
    char32_t next = 0;
    for (const Range& range : set.ranges)
    {
        if (range.first > next)
        {
            out.add(next, range.first - 1);
        }
        next = range.second + 1;
    }
    if (next <= c_maxCodepoint)
    {
        out.add(next, c_maxCodepoint);
    }
}

bool isWordCharacter(char32_t c) noexcept
{
    return (c >= U'0' && c <= U'9') || (c >= U'A' && c <= U'Z') || (c >= U'a' && c <= U'z') || c == U'_';
}

/// @brief The kinds of syntax tree node.
enum class NodeKind : std::uint8_t
{
    Empty,
    Literal,
    Any,
    Class,
    TextBegin,
    TextEnd,
    WordBoundary,
    NotWordBoundary,
    Group,
    Concat,
    Alternate,
    Repeat,
};

/// @brief One syntax tree node; children are indices into the parser's node list.
struct Node
{
    NodeKind kind = NodeKind::Empty;
    char32_t literal = 0;         ///< Literal: the code point (folded when ignoring case).
    std::uint32_t classIndex = 0; ///< Class: index into the program's classes.
    int capture = -1;             ///< Group: its number, or -1 for (?:…).
    int min = 0;                  ///< Repeat: at least.
    int max = 0;                  ///< Repeat: at most; -1 for no limit.
    bool lazy = false;            ///< Repeat: prefers fewer.
    std::vector<std::uint32_t> children{};
};

/// @brief One VM instruction's operation.
enum class Op : std::uint8_t
{
    Char,            ///< Consumes code point x.
    Any,             ///< Consumes any code point.
    AnyButNewline,   ///< Consumes any code point but '\n'.
    Class,           ///< Consumes a code point in class x.
    Split,           ///< Continues at x, then (lower priority) at y.
    Jump,            ///< Continues at x.
    Save,            ///< Records the position in slot x.
    TextBegin,       ///< Only at the start of the text.
    TextEnd,         ///< Only at its end.
    LineBegin,       ///< At the start or after '\n'.
    LineEnd,         ///< At the end or before '\n'.
    WordBoundary,    ///< Between a word character and a non-word one.
    NotWordBoundary, ///< Not there.
    Match,           ///< A match.
};

/// @brief An instruction and its operands.
struct Instruction
{
    Op op = Op::Match;
    std::uint32_t x = 0;
    std::uint32_t y = 0;
};

bool isAssertion(Op op) noexcept
{
    return op >= Op::TextBegin && op <= Op::NotWordBoundary;
}
} // namespace

/// @brief The compiled form: instructions, character classes and group names.
struct Regex::Program
{
    std::string pattern{};
    RegexOptions options{};
    std::vector<Instruction> code{};
    std::vector<CharClass> classes{};
    std::size_t captures = 0; ///< Capturing groups, not counting group 0.
    std::shared_ptr<const std::vector<std::string>> names{};
};

namespace
{
/// @brief Recursive-descent parser over the pattern's code points, building the tree in one vector.
class Parser
{
public:
    Parser(std::string_view pattern, const RegexOptions& options, std::vector<CharClass>& classes)
        : m_pattern(pattern)
        , m_options(options)
        , m_classes(classes)
    {
    }

    /// @brief Parses the whole pattern.
    /// @return The root node, or an error.
    Result<std::uint32_t> parse()
    {
        Result<std::uint32_t> root = parseAlternation(0);
        if (root && !atEnd())
        {
            m_errorOffset = m_offset;
            return error("unmatched )");
        }
        return root;
    }

    std::vector<Node> nodes;                       ///< The tree.
    std::vector<std::string> names{std::string{}}; ///< By group number; group 0 has no name.

private:
    /// @brief An escape's meaning: one code point, or a shorthand class letter (d, D, w, W, s, S).
    struct Escape
    {
        char32_t codepoint = 0;
        char32_t shorthand = 0;
    };

    [[nodiscard]] Unexpected<Error> error(std::string_view message) const
    {
        return Unexpected<Error>{
            Error{ErrorCode::InvalidArgument, std::string{message} + " at " + std::to_string(m_errorOffset)}};
    }

    [[nodiscard]] bool atEnd() const noexcept
    {
        return m_offset >= m_pattern.size();
    }

    [[nodiscard]] char32_t peek() const noexcept
    {
        std::size_t offset = m_offset;
        return atEnd() ? 0 : decodeUtf8(m_pattern, offset);
    }

    char32_t next() noexcept
    {
        return decodeUtf8(m_pattern, m_offset);
    }

    bool accept(char32_t c) noexcept
    {
        if (!atEnd() && peek() == c)
        {
            (void)next();
            return true;
        }
        return false;
    }

    std::uint32_t add(Node node)
    {
        nodes.push_back(std::move(node));
        return static_cast<std::uint32_t>(nodes.size() - 1);
    }

    std::uint32_t addClass(CharClass set)
    {
        set.normalise();
        m_classes.push_back(std::move(set));
        return add({.kind = NodeKind::Class, .classIndex = static_cast<std::uint32_t>(m_classes.size() - 1)});
    }

    std::uint32_t literal(char32_t c)
    {
        return add({.kind = NodeKind::Literal, .literal = m_options.ignoreCase ? toLower(c) : c});
    }

    Result<std::uint32_t> parseAlternation(int depth)
    {
        if (depth > 200)
        {
            m_errorOffset = m_offset;
            return error("groups nested too deeply");
        }
        Node alternate{.kind = NodeKind::Alternate};
        while (true)
        {
            Result<std::uint32_t> branch = parseConcat(depth);
            if (!branch)
            {
                return branch;
            }
            alternate.children.push_back(*branch);
            if (!accept(U'|'))
            {
                break;
            }
        }
        if (alternate.children.size() == 1)
        {
            return alternate.children[0];
        }
        return add(std::move(alternate));
    }

    Result<std::uint32_t> parseConcat(int depth)
    {
        Node concat{.kind = NodeKind::Concat};
        while (!atEnd() && peek() != U'|' && peek() != U')')
        {
            Result<std::uint32_t> item = parseRepeat(depth);
            if (!item)
            {
                return item;
            }
            concat.children.push_back(*item);
        }
        if (concat.children.empty())
        {
            return add({.kind = NodeKind::Empty});
        }
        if (concat.children.size() == 1)
        {
            return concat.children[0];
        }
        return add(std::move(concat));
    }

    /// @brief Reads decimal digits into @p value (saturating); false when there are none.
    bool readNumber(int& value)
    {
        const std::size_t from = m_offset;
        while (!atEnd() && peek() >= U'0' && peek() <= U'9')
        {
            (void)next();
        }
        if (from == m_offset)
        {
            return false;
        }
        const std::string_view digits = m_pattern.substr(from, m_offset - from);
        value = std::numeric_limits<int>::max();
        if (digits.size() <= 6)
        {
            (void)std::from_chars(digits.data(), digits.data() + digits.size(), value);
        }
        return true;
    }

    /// @brief Reads `{m}`, `{m,}` or `{m,n}` here. Anything else leaves the position alone and returns false, and
    ///        the `{` is then a literal (as in ECMAScript without the `u` flag).
    bool readCount(int& min, int& max)
    {
        const std::size_t start = m_offset;
        if (!accept(U'{') || !readNumber(min))
        {
            m_offset = start;
            return false;
        }
        max = min;
        if (accept(U','))
        {
            max = -1;
            if (!atEnd() && peek() != U'}' && !readNumber(max))
            {
                m_offset = start;
                return false;
            }
        }
        if (!accept(U'}'))
        {
            m_offset = start;
            return false;
        }
        return true;
    }

    [[nodiscard]] bool atQuantifier()
    {
        if (atEnd())
        {
            return false;
        }
        const char32_t c = peek();
        if (c == U'*' || c == U'+' || c == U'?')
        {
            return true;
        }
        int min = 0;
        int max = 0;
        const std::size_t start = m_offset;
        const bool count = readCount(min, max);
        m_offset = start;
        return count;
    }

    Result<std::uint32_t> parseRepeat(int depth)
    {
        m_errorOffset = m_offset;
        if (atQuantifier())
        {
            return error("nothing to repeat");
        }
        Result<std::uint32_t> atom = parseAtom(depth);
        if (!atom)
        {
            return atom;
        }
        std::uint32_t result = *atom;
        bool repeated = false;
        while (!atEnd())
        {
            m_errorOffset = m_offset;
            int min = 0;
            int max = 0;
            const char32_t c = peek();
            if (c == U'*' || c == U'+' || c == U'?')
            {
                (void)next();
                min = c == U'+' ? 1 : 0;
                max = c == U'?' ? 1 : -1;
            }
            else if (!readCount(min, max))
            {
                break;
            }
            if (repeated)
            {
                return error("nothing to repeat"); // a** and a{2}{3}: ECMAScript refuses them too
            }
            if (min > Regex::c_maxRepeat || max > Regex::c_maxRepeat)
            {
                return error("count above " + std::to_string(Regex::c_maxRepeat));
            }
            if (max >= 0 && min > max)
            {
                return error("{m,n} with m above n");
            }
            const NodeKind kind = nodes[result].kind;
            if (kind == NodeKind::TextBegin || kind == NodeKind::TextEnd || kind == NodeKind::WordBoundary ||
                kind == NodeKind::NotWordBoundary)
            {
                return error("nothing to repeat"); // an anchor takes no characters
            }
            const bool lazy = accept(U'?');
            result = add({.kind = NodeKind::Repeat, .min = min, .max = max, .lazy = lazy, .children = {result}});
            repeated = true;
        }
        return result;
    }

    Result<std::uint32_t> parseAtom(int depth)
    {
        m_errorOffset = m_offset;
        const char32_t c = next();
        switch (c)
        {
            case U'.':
                return add({.kind = NodeKind::Any});
            case U'^':
                return add({.kind = NodeKind::TextBegin});
            case U'$':
                return add({.kind = NodeKind::TextEnd});
            case U'[':
                return parseClass();
            case U'(':
                return parseGroup(depth);
            case U'\\':
                return parseEscape();
            default:
                return literal(c);
        }
    }

    Result<std::uint32_t> parseGroup(int depth)
    {
        const std::size_t open = m_errorOffset;
        int capture = -1;
        if (accept(U'?'))
        {
            if (accept(U'<'))
            {
                if (peek() == U'=' || peek() == U'!')
                {
                    return error("lookbehind isn't supported (it needs backtracking)");
                }
                const std::size_t from = m_offset;
                while (!atEnd() && isWordCharacter(peek()))
                {
                    (void)next();
                }
                const std::string name{m_pattern.substr(from, m_offset - from)};
                if (name.empty() || (name[0] >= '0' && name[0] <= '9') || !accept(U'>'))
                {
                    return error("bad group name");
                }
                if (std::find(names.begin(), names.end(), name) != names.end())
                {
                    return error("group name used twice");
                }
                capture = static_cast<int>(names.size());
                names.push_back(name);
            }
            else if (peek() == U'=' || peek() == U'!')
            {
                return error("lookahead isn't supported (it needs backtracking)");
            }
            else if (!accept(U':'))
            {
                return error("unknown group (?");
            }
        }
        else
        {
            capture = static_cast<int>(names.size());
            names.emplace_back();
        }
        Result<std::uint32_t> inner = parseAlternation(depth + 1);
        if (!inner)
        {
            return inner;
        }
        if (!accept(U')'))
        {
            m_errorOffset = open;
            return error("missing )");
        }
        return add({.kind = NodeKind::Group, .capture = capture, .children = {*inner}});
    }

    static int hexDigit(char32_t c) noexcept
    {
        if (c >= U'0' && c <= U'9')
        {
            return static_cast<int>(c - U'0');
        }
        if (c >= U'a' && c <= U'f')
        {
            return static_cast<int>(c - U'a') + 10;
        }
        if (c >= U'A' && c <= U'F')
        {
            return static_cast<int>(c - U'A') + 10;
        }
        return -1;
    }

    /// @brief Reads @p count hex digits, or with count 0 a braced `{H…}` up to U+10FFFF.
    bool readHex(int count, char32_t& value)
    {
        value = 0;
        if (count == 0)
        {
            if (!accept(U'{'))
            {
                return false;
            }
            int digits = 0;
            while (!atEnd() && peek() != U'}')
            {
                const int digit = hexDigit(next());
                if (digit < 0 || ++digits > 6)
                {
                    return false;
                }
                value = (value << 4) | static_cast<char32_t>(digit);
            }
            return digits > 0 && accept(U'}') && value <= c_maxCodepoint;
        }
        for (int i = 0; i < count; ++i)
        {
            const int digit = atEnd() ? -1 : hexDigit(next());
            if (digit < 0)
            {
                return false;
            }
            value = (value << 4) | static_cast<char32_t>(digit);
        }
        return true;
    }

    /// @brief Reads an escape after its backslash; @p inClass makes `\b` a backspace, as in every regex dialect.
    Result<Escape> readEscape(bool inClass)
    {
        if (atEnd())
        {
            return error("\\ at the end");
        }
        const char32_t c = next();
        switch (c)
        {
            case U'd':
            case U'D':
            case U'w':
            case U'W':
            case U's':
            case U'S':
                return Escape{.shorthand = c};
            case U'n':
                return Escape{.codepoint = U'\n'};
            case U'r':
                return Escape{.codepoint = U'\r'};
            case U't':
                return Escape{.codepoint = U'\t'};
            case U'f':
                return Escape{.codepoint = U'\f'};
            case U'v':
                return Escape{.codepoint = U'\v'};
            case U'0':
                return Escape{.codepoint = 0};
            case U'b':
                if (inClass)
                {
                    return Escape{.codepoint = U'\b'};
                }
                break;
            case U'x':
            case U'u':
            {
                char32_t value = 0;
                const bool braced = c == U'u' && peek() == U'{';
                if (!readHex(c == U'x' ? 2 : (braced ? 0 : 4), value))
                {
                    return error("bad \\x or \\u escape");
                }
                return Escape{.codepoint = value};
            }
            default:
                break;
        }
        if (c >= U'1' && c <= U'9')
        {
            return error("backreferences aren't supported (they need backtracking)");
        }
        if ((c >= U'a' && c <= U'z') || (c >= U'A' && c <= U'Z'))
        {
            return error("unknown escape");
        }
        return Escape{.codepoint = c}; // punctuation and anything else stands for itself
    }

    static void addShorthand(char32_t shorthand, CharClass& out)
    {
        CharClass set;
        if (shorthand == U'd' || shorthand == U'D')
        {
            addDigits(set);
        }
        else if (shorthand == U'w' || shorthand == U'W')
        {
            addWord(set);
        }
        else
        {
            addSpaces(set);
        }
        set.normalise();
        if (shorthand == U'D' || shorthand == U'W' || shorthand == U'S')
        {
            addComplement(set, out);
        }
        else
        {
            out.ranges.insert(out.ranges.end(), set.ranges.begin(), set.ranges.end());
        }
    }

    Result<std::uint32_t> parseEscape()
    {
        if (accept(U'b'))
        {
            return add({.kind = NodeKind::WordBoundary});
        }
        if (accept(U'B'))
        {
            return add({.kind = NodeKind::NotWordBoundary});
        }
        Result<Escape> escape = readEscape(false);
        if (!escape)
        {
            return Unexpected<Error>{escape.error()};
        }
        if (escape->shorthand != 0)
        {
            CharClass set;
            addShorthand(escape->shorthand, set);
            return addClass(std::move(set));
        }
        return literal(escape->codepoint);
    }

    Result<Escape> classItem()
    {
        const char32_t c = next();
        if (c == U'\\')
        {
            return readEscape(true);
        }
        return Escape{.codepoint = c};
    }

    Result<std::uint32_t> parseClass()
    {
        const std::size_t open = m_errorOffset;
        CharClass set;
        set.negated = accept(U'^');
        bool first = true;
        while (true)
        {
            if (atEnd())
            {
                m_errorOffset = open;
                return error("missing ]");
            }
            if (peek() == U']' && !first)
            {
                (void)next();
                break;
            }
            first = false;
            m_errorOffset = m_offset;
            Result<Escape> low = classItem();
            if (!low)
            {
                return Unexpected<Error>{low.error()};
            }
            if (low->shorthand != 0)
            {
                addShorthand(low->shorthand, set);
                continue;
            }
            // A '-' makes a range unless it's the last thing before ']'.
            const std::size_t dash = m_offset;
            if (accept(U'-') && !atEnd() && peek() != U']')
            {
                Result<Escape> high = classItem();
                if (!high)
                {
                    return Unexpected<Error>{high.error()};
                }
                if (high->shorthand != 0)
                {
                    return error("a range can't end in a class like \\d");
                }
                if (high->codepoint < low->codepoint)
                {
                    return error("range out of order");
                }
                set.add(low->codepoint, high->codepoint);
                continue;
            }
            m_offset = dash;
            set.add(low->codepoint, low->codepoint);
        }
        // Ignoring case, CharClass::contains() also tries both cases of the text's character, so the class itself
        // stays as written.
        return addClass(std::move(set));
    }

    std::string_view m_pattern;
    const RegexOptions& m_options;
    std::vector<CharClass>& m_classes;
    std::size_t m_offset = 0;
    std::size_t m_errorOffset = 0;
};

/// @brief Turns the tree into instructions.
class Compiler
{
public:
    Compiler(const std::vector<Node>& nodes, Regex::Program& program)
        : m_nodes(nodes)
        , m_program(program)
    {
    }

    /// @brief Emits `save 0; root; save 1; match`.
    /// @return false when the program grew past Regex::c_maxProgramSize.
    bool emitAll(std::uint32_t root)
    {
        emit({Op::Save, 0, 0});
        emitNode(root);
        emit({Op::Save, 1, 0});
        emit({Op::Match, 0, 0});
        return !m_tooLarge;
    }

private:
    [[nodiscard]] std::uint32_t here() const noexcept
    {
        return static_cast<std::uint32_t>(m_program.code.size());
    }

    std::uint32_t emit(Instruction instruction)
    {
        if (m_program.code.size() >= Regex::c_maxProgramSize)
        {
            m_tooLarge = true;
            return here();
        }
        m_program.code.push_back(instruction);
        return here() - 1;
    }

    void patch(std::uint32_t at, std::uint32_t x, std::uint32_t y)
    {
        if (at < m_program.code.size())
        {
            m_program.code[at].x = x;
            m_program.code[at].y = y;
        }
    }

    /// @brief Points a split at the body first (greedy) or at the skip first (lazy).
    void patchSplit(std::uint32_t at, std::uint32_t body, std::uint32_t skip, bool lazy)
    {
        patch(at, lazy ? skip : body, lazy ? body : skip);
    }

    void emitNode(std::uint32_t index)
    {
        if (m_tooLarge)
        {
            return;
        }
        const Node& node = m_nodes[index];
        const RegexOptions& options = m_program.options;
        switch (node.kind)
        {
            case NodeKind::Empty:
                break;
            case NodeKind::Literal:
                emit({Op::Char, node.literal, 0});
                break;
            case NodeKind::Any:
                emit({options.dotAll ? Op::Any : Op::AnyButNewline, 0, 0});
                break;
            case NodeKind::Class:
                emit({Op::Class, node.classIndex, 0});
                break;
            case NodeKind::TextBegin:
                emit({options.multiline ? Op::LineBegin : Op::TextBegin, 0, 0});
                break;
            case NodeKind::TextEnd:
                emit({options.multiline ? Op::LineEnd : Op::TextEnd, 0, 0});
                break;
            case NodeKind::WordBoundary:
                emit({Op::WordBoundary, 0, 0});
                break;
            case NodeKind::NotWordBoundary:
                emit({Op::NotWordBoundary, 0, 0});
                break;
            case NodeKind::Group:
                if (node.capture < 0)
                {
                    emitNode(node.children[0]);
                    break;
                }
                emit({Op::Save, static_cast<std::uint32_t>(node.capture * 2), 0});
                emitNode(node.children[0]);
                emit({Op::Save, static_cast<std::uint32_t>((node.capture * 2) + 1), 0});
                break;
            case NodeKind::Concat:
                for (const std::uint32_t child : node.children)
                {
                    emitNode(child);
                }
                break;
            case NodeKind::Alternate:
            {
                // split L1, next; L1: a; jmp end; next: split L2, next2; …; last: z; end:
                std::vector<std::uint32_t> jumps;
                for (std::size_t i = 0; i + 1 < node.children.size(); ++i)
                {
                    const std::uint32_t split = emit({Op::Split, 0, 0});
                    emitNode(node.children[i]);
                    jumps.push_back(emit({Op::Jump, 0, 0}));
                    patch(split, split + 1, here());
                }
                emitNode(node.children.back());
                for (const std::uint32_t jump : jumps)
                {
                    patch(jump, here(), 0);
                }
                break;
            }
            case NodeKind::Repeat:
                emitRepeat(node);
                break;
        }
    }

    void emitRepeat(const Node& node)
    {
        const std::uint32_t child = node.children[0];
        for (int i = 0; i < node.min; ++i)
        {
            emitNode(child);
        }
        if (node.max < 0)
        {
            // loop: split body, end; body: x; jmp loop; end:
            const std::uint32_t loop = emit({Op::Split, 0, 0});
            emitNode(child);
            emit({Op::Jump, loop, 0});
            patchSplit(loop, loop + 1, here(), node.lazy);
            return;
        }
        // Skipping one optional copy skips the rest: x{2,4} is xx(?:x(?:x)?)?
        std::vector<std::uint32_t> splits;
        for (int i = node.min; i < node.max; ++i)
        {
            splits.push_back(emit({Op::Split, 0, 0}));
            emitNode(child);
        }
        for (const std::uint32_t split : splits)
        {
            patchSplit(split, split + 1, here(), node.lazy);
        }
    }

    const std::vector<Node>& m_nodes;
    Regex::Program& m_program;
    bool m_tooLarge = false;
};

/// @brief The threads at one text position, in priority order and without duplicates (a sparse set over program
///        positions), each with its capture slots.
class ThreadList
{
public:
    ThreadList(std::size_t programSize, std::size_t slotCount)
        : m_sparse(programSize, 0)
        , m_dense(programSize, 0)
        , m_slots(programSize * slotCount)
        , m_slotCount(slotCount)
    {
    }

    [[nodiscard]] bool contains(std::uint32_t pc) const noexcept
    {
        const std::uint32_t i = m_sparse[pc];
        return i < m_size && m_dense[i] == pc;
    }

    void insert(std::uint32_t pc) noexcept
    {
        m_sparse[pc] = m_size;
        m_dense[m_size++] = pc;
    }

    [[nodiscard]] std::size_t size() const noexcept
    {
        return m_size;
    }

    [[nodiscard]] std::uint32_t at(std::size_t i) const noexcept
    {
        return m_dense[i];
    }

    std::size_t* slots(std::uint32_t pc) noexcept
    {
        return m_slots.data() + (static_cast<std::size_t>(pc) * m_slotCount);
    }

    void clear() noexcept
    {
        m_size = 0;
    }

private:
    std::vector<std::uint32_t> m_sparse;
    std::vector<std::uint32_t> m_dense;
    std::vector<std::size_t> m_slots;
    std::size_t m_slotCount;
    std::uint32_t m_size = 0;
};

/// @brief One run of the Pike VM over a text.
class Machine
{
public:
    Machine(const Regex::Program& program, std::string_view text)
        : m_program(program)
        , m_text(text)
        , m_slotCount((program.captures + 1) * 2)
        , m_current(program.code.size(), m_slotCount)
        , m_next(program.code.size(), m_slotCount)
        , m_work(m_slotCount, std::string_view::npos)
    {
    }

    /// @brief Finds the preferred leftmost match from @p start.
    /// @param start     Byte offset to start at.
    /// @param anchored  Only a match starting at @p start counts.
    /// @param wholeText Only a match ending at the text's end counts.
    /// @return The capture slots of the match, or nothing.
    std::optional<std::vector<std::size_t>> run(std::size_t start, bool anchored, bool wholeText)
    {
        std::optional<std::vector<std::size_t>> best;
        std::size_t position = start;
        char32_t previous = position == 0 ? 0 : codepointBefore(position);
        while (true)
        {
            if (!best && (!anchored || position == start))
            {
                // A new attempt starting here, at the lowest priority: earlier starts always win.
                std::fill(m_work.begin(), m_work.end(), std::string_view::npos);
                addThread(m_current, 0, position, previous);
            }
            if (m_current.size() == 0)
            {
                break;
            }
            const bool atEnd = position >= m_text.size();
            std::size_t after = position;
            const char32_t c = atEnd ? 0 : decodeUtf8(m_text, after);
            for (std::size_t i = 0; i < m_current.size(); ++i)
            {
                const std::uint32_t pc = m_current.at(i);
                const Instruction& instruction = m_program.code[pc];
                std::size_t* slots = m_current.slots(pc);
                bool consumes = false;
                switch (instruction.op)
                {
                    case Op::Match:
                        if (wholeText && !atEnd)
                        {
                            continue;
                        }
                        best.emplace(slots, slots + m_slotCount);
                        // Lower-priority threads can't win any more; higher ones that already moved on still can.
                        i = m_current.size();
                        continue;
                    case Op::Char:
                        consumes = !atEnd && (m_program.options.ignoreCase ? toLower(c) : c) == instruction.x;
                        break;
                    case Op::Any:
                        consumes = !atEnd;
                        break;
                    case Op::AnyButNewline:
                        consumes = !atEnd && c != U'\n';
                        break;
                    case Op::Class:
                        consumes = !atEnd && m_program.classes[instruction.x].contains(c, m_program.options.ignoreCase);
                        break;
                    default:
                        break; // the closure only leaves consuming instructions and Match as threads
                }
                if (consumes)
                {
                    std::copy(slots, slots + m_slotCount, m_work.begin());
                    addThread(m_next, pc + 1, after, c);
                }
            }
            if (atEnd)
            {
                break;
            }
            std::swap(m_current, m_next);
            m_next.clear();
            previous = c;
            position = after;
        }
        return best;
    }

private:
    static constexpr std::uint32_t c_none = std::numeric_limits<std::uint32_t>::max(); ///< No slot to restore.

    /// @brief A step of the closure's explicit stack: continue at pc, or (restore) put a capture slot back.
    struct Job
    {
        std::uint32_t pc = 0;
        std::uint32_t restoreSlot = c_none;
        std::size_t restoreValue = 0;
    };

    [[nodiscard]] char32_t codepointBefore(std::size_t position) const noexcept
    {
        std::size_t from = previousUtf8(m_text, position);
        return decodeUtf8(m_text, from);
    }

    [[nodiscard]] bool holds(Op op, std::size_t position, char32_t previous) const noexcept
    {
        const bool atStart = position == 0;
        const bool atEnd = position >= m_text.size();
        switch (op)
        {
            case Op::TextBegin:
                return atStart;
            case Op::TextEnd:
                return atEnd;
            case Op::LineBegin:
                return atStart || previous == U'\n';
            case Op::LineEnd:
                return atEnd || m_text[position] == '\n';
            case Op::WordBoundary:
            case Op::NotWordBoundary:
            {
                std::size_t offset = position;
                const bool before = !atStart && isWordCharacter(previous);
                const bool after = !atEnd && isWordCharacter(decodeUtf8(m_text, offset));
                return (before != after) == (op == Op::WordBoundary);
            }
            default:
                return false;
        }
    }

    /// @brief Follows jumps, splits, saves and assertions from @p startPc (the "epsilon closure") and adds every
    ///        consuming instruction or Match it reaches to @p list, in priority order, with its path's captures.
    ///        An explicit stack: a long chain of optional items (`a?{1000}`) would recurse too deeply.
    void addThread(ThreadList& list, std::uint32_t startPc, std::size_t position, char32_t previous)
    {
        m_stack.clear();
        m_stack.push_back({.pc = startPc});
        while (!m_stack.empty())
        {
            const Job job = m_stack.back();
            m_stack.pop_back();
            if (job.restoreSlot != c_none)
            {
                m_work[job.restoreSlot] = job.restoreValue;
                continue;
            }
            std::uint32_t pc = job.pc;
            while (!list.contains(pc))
            {
                list.insert(pc);
                const Instruction& instruction = m_program.code[pc];
                if (instruction.op == Op::Jump)
                {
                    pc = instruction.x;
                }
                else if (instruction.op == Op::Split)
                {
                    m_stack.push_back({.pc = instruction.y}); // tried after x's whole closure
                    pc = instruction.x;
                }
                else if (instruction.op == Op::Save)
                {
                    m_stack.push_back({.restoreSlot = instruction.x, .restoreValue = m_work[instruction.x]});
                    m_work[instruction.x] = position;
                    ++pc;
                }
                else if (isAssertion(instruction.op))
                {
                    if (!holds(instruction.op, position, previous))
                    {
                        break;
                    }
                    ++pc;
                }
                else
                {
                    std::copy(m_work.begin(), m_work.end(), list.slots(pc));
                    break;
                }
            }
        }
    }

    const Regex::Program& m_program;
    std::string_view m_text;
    std::size_t m_slotCount;
    ThreadList m_current;
    ThreadList m_next;
    std::vector<std::size_t> m_work;
    std::vector<Job> m_stack;
};
} // namespace

// ---------------------------------------------------------------------------------------------------------------
// RegexMatch

RegexMatch::RegexMatch(std::string_view subject, std::vector<RegexSpan> groups,
                       std::shared_ptr<const std::vector<std::string>> names)
    : m_subject(subject)
    , m_groups(std::move(groups))
    , m_names(std::move(names))
{
}

std::string_view RegexMatch::group(std::size_t index) const noexcept
{
    const RegexSpan span = groupSpan(index);
    return span.matched() ? m_subject.substr(span.begin, span.end - span.begin) : std::string_view{};
}

std::string_view RegexMatch::group(std::string_view name) const noexcept
{
    if (m_names)
    {
        for (std::size_t i = 1; i < m_names->size(); ++i)
        {
            if ((*m_names)[i] == name)
            {
                return group(i);
            }
        }
    }
    return {};
}

RegexSpan RegexMatch::groupSpan(std::size_t index) const noexcept
{
    if (index >= m_groups.size() || m_groups[index].end == std::string_view::npos)
    {
        return {};
    }
    return m_groups[index];
}

// ---------------------------------------------------------------------------------------------------------------
// Regex

Regex::Regex(std::shared_ptr<const Program> program)
    : m_program(std::move(program))
{
}

Result<Regex> Regex::compile(std::string_view pattern, RegexOptions options)
{
    auto program = std::make_shared<Program>();
    program->pattern = std::string{pattern};
    program->options = options;
    Parser parser{program->pattern, program->options, program->classes};
    Result<std::uint32_t> root = parser.parse();
    if (!root)
    {
        return Unexpected<Error>{root.error()};
    }
    program->captures = parser.names.size() - 1;
    program->names = std::make_shared<const std::vector<std::string>>(std::move(parser.names));
    Compiler compiler{parser.nodes, *program};
    if (!compiler.emitAll(*root))
    {
        return fail(ErrorCode::InvalidArgument,
                    "pattern too large (more than " + std::to_string(c_maxProgramSize) + " instructions)");
    }
    return Regex{std::move(program)};
}

std::optional<RegexMatch> Regex::execute(std::string_view text, std::size_t start, bool anchored, bool wholeText) const
{
    if (start > text.size())
    {
        return std::nullopt;
    }
    Machine machine{*m_program, text};
    std::optional<std::vector<std::size_t>> slots = machine.run(start, anchored, wholeText);
    if (!slots)
    {
        return std::nullopt;
    }
    std::vector<RegexSpan> groups(slots->size() / 2);
    for (std::size_t i = 0; i < groups.size(); ++i)
    {
        groups[i] = {(*slots)[i * 2], (*slots)[(i * 2) + 1]};
        if (groups[i].begin == std::string_view::npos || groups[i].end == std::string_view::npos)
        {
            groups[i] = {};
        }
    }
    return RegexMatch{text, std::move(groups), m_program->names};
}

bool Regex::matches(std::string_view text) const
{
    return matchWhole(text).has_value();
}

std::optional<RegexMatch> Regex::matchWhole(std::string_view text) const
{
    return execute(text, 0, true, true);
}

std::optional<RegexMatch> Regex::search(std::string_view text, std::size_t start) const
{
    return execute(text, start, false, false);
}

std::vector<RegexMatch> Regex::findAll(std::string_view text, std::size_t maxCount) const
{
    std::vector<RegexMatch> matches;
    std::size_t start = 0;
    while (start <= text.size() && (maxCount == 0 || matches.size() < maxCount))
    {
        std::optional<RegexMatch> match = search(text, start);
        if (!match)
        {
            break;
        }
        const RegexSpan span = match->span();
        matches.push_back(std::move(*match));
        if (span.end > span.begin)
        {
            start = span.end;
        }
        else if (span.end < text.size())
        {
            start = span.end; // an empty match: move on one code point, so the search always ends
            (void)decodeUtf8(text, start);
        }
        else
        {
            break;
        }
    }
    return matches;
}

std::string Regex::replace(std::string_view text, std::string_view replacement, std::size_t maxCount) const
{
    std::string out;
    std::size_t copied = 0;
    for (const RegexMatch& match : findAll(text, maxCount))
    {
        const RegexSpan span = match.span();
        out.append(text.substr(copied, span.begin - copied));
        for (std::size_t i = 0; i < replacement.size(); ++i)
        {
            const char c = replacement[i];
            if (c != '$' || i + 1 >= replacement.size())
            {
                out.push_back(c);
                continue;
            }
            const char n = replacement[i + 1];
            if (n == '$')
            {
                out.push_back('$');
                ++i;
            }
            else if (n == '&')
            {
                out.append(match.text());
                ++i;
            }
            else if (n >= '0' && n <= '9')
            {
                out.append(match.group(static_cast<std::size_t>(n - '0')));
                ++i;
            }
            else if (n == '{')
            {
                const std::size_t close = replacement.find('}', i + 2);
                if (close == std::string_view::npos)
                {
                    out.push_back(c);
                    continue;
                }
                const std::string_view key = replacement.substr(i + 2, close - i - 2);
                std::size_t number = 0;
                const auto [end, error] = std::from_chars(key.data(), key.data() + key.size(), number);
                if (error == std::errc{} && end == key.data() + key.size())
                {
                    out.append(match.group(number));
                }
                else
                {
                    out.append(match.group(key));
                }
                i = close;
            }
            else
            {
                out.push_back(c);
            }
        }
        copied = span.end;
    }
    out.append(text.substr(copied));
    return out;
}

std::vector<std::string_view> Regex::split(std::string_view text, std::size_t maxParts) const
{
    // JavaScript's rule: a match that would end where the last part ended (an empty match there) doesn't split,
    // and neither does a match at the very end; everything after the last split is the last part.
    std::vector<std::string_view> parts;
    std::size_t last = 0;
    for (const RegexMatch& match : findAll(text))
    {
        if (maxParts != 0 && parts.size() + 1 >= maxParts)
        {
            break;
        }
        const RegexSpan span = match.span();
        if (span.begin >= text.size() || span.end == last)
        {
            continue;
        }
        parts.push_back(text.substr(last, span.begin - last));
        last = span.end;
    }
    parts.push_back(text.substr(last));
    return parts;
}

std::size_t Regex::captureCount() const noexcept
{
    return m_program->captures;
}

std::optional<std::size_t> Regex::groupIndex(std::string_view name) const noexcept
{
    const std::vector<std::string>& names = *m_program->names;
    for (std::size_t i = 1; i < names.size(); ++i)
    {
        if (names[i] == name)
        {
            return i;
        }
    }
    return std::nullopt;
}

const std::string& Regex::pattern() const noexcept
{
    return m_program->pattern;
}

const RegexOptions& Regex::options() const noexcept
{
    return m_program->options;
}

std::size_t Regex::programSize() const noexcept
{
    return m_program->code.size();
}
} // namespace Meow2::Text
