#include "analysis/parse/prefix_macros.hpp"

#include "analysis/grammars.hpp"
#include "analysis/parse/enum_macros.hpp"
#include "c_tokens.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <iterator>
#include <string>
#include <unordered_map>

namespace ulsp::analysis::parse {
namespace {

/// No type comes before one of these: a word that does is a macro.
constexpr auto kStarts = std::to_array<Text>(
    {"auto",     "bool",   "char",     "class",     "consteval", "constexpr", "constinit",
     "decltype", "double", "enum",     "explicit",  "extern",    "float",     "friend",
     "inline",   "int",    "long",     "namespace", "private",   "protected", "public",
     "register", "short",  "signed",   "static",    "struct",    "template",  "typedef",
     "typename", "union",  "unsigned", "using",     "virtual",   "void"});
static_assert(std::ranges::is_sorted(kStarts), "searched by halves");

/// A declaration goes on being at its start after these.
constexpr auto kPrefixes = std::to_array<Text>({"consteval", "constexpr", "constinit", "explicit",
                                                "extern", "friend", "inline", "static", "virtual"});
static_assert(std::ranges::is_sorted(kPrefixes), "searched by halves");

/// What the declaration of a function goes on with behind its parameters.
constexpr auto kSuffixes = std::to_array<Text>(
    {"const", "final", "noexcept", "override", "requires", "throw", "try", "volatile"});
static_assert(std::ranges::is_sorted(kSuffixes), "searched by halves");

template <std::size_t N>
bool among(const std::array<Text, N>& words, Text word) {
    return std::ranges::binary_search(words, word);
}

/// What a `{` opens.
enum class Block : std::uint8_t {
    declarations, // a namespace, a class, `extern "C"`
    body,         // of a function, a loop, ...
    value,        // `= {1, 2}`, an enum's names
};

class Scan {
public:
    explicit Scan(Text source) : source_(source), tokens_(source) {
        for (auto& token : read_) {
            token = tokens_.next();
        }
    }

    std::vector<MacroSpan> run() {
        for (; !ahead(0).text.empty(); step()) {
            const auto t = ahead(0);
            if (t.at.begin < passed_) {
                continue; // of a call the parser is not shown
            }
            if (t.first && block() != Block::value && parentheses_ == 0) {
                start(); // a directive ends whatever a macro before it was
            }
            if (at_start_ && parentheses_ == 0 && capitals(t) && ahead(1).text == "(") {
                if (in_class() && !around(t.text) && stands_alone(t, ahead(1).at.begin)) {
                    passed_ = call(ahead(1).at.begin).end;
                    out_.push_back({t.at.begin, passed_, MacroSpan::Kind::call});
                    continue; // the declaration still starts
                }
                if (quoted_head()) {
                    texts(ahead(1).at.begin);
                }
                headed_ = !in_class() && block() == Block::declarations;
            }
            if (typed_by_capitals()) {
                see(t);
                step();
                out_.push_back(ahead(0).at);
                continue;
            }
            if (capitals(t) && is_macro()) {
                out_.push_back(t.at);
                continue; // the declaration still starts
            }
            see(t);
        }
        return std::move(out_);
    }

private:
    struct Open {
        Block block;
        Text name; // of a class, or a namespace
        bool type; // a class
    };

    /// `( ... )`, and the two tokens behind it.
    struct Call {
        std::uint32_t end = 0; // 0: it does not close, or no arguments are in it
        Token after;
        Token then;
    };

    Block block() const { return open_.empty() ? Block::declarations : open_.back().block; }

    bool in_class() const { return !open_.empty() && open_.back().type; }

    /// The token `i` after the one looked at.
    const Token& ahead(std::size_t i) const { return read_[(at_ + i) % read_.size()]; }

    void step() {
        read_[at_] = tokens_.next();
        at_ = (at_ + 1) % read_.size();
    }

    void start() {
        at_start_ = block() != Block::value;
        key_ = {};
        name_ = {};
        called_ = false;
        based_ = false;
        headed_ = false;
    }

    /// Whether the token after ahead(0) is on another line.
    bool ends_line() const {
        const auto end = ahead(0).at.end;
        return source_.substr(end, ahead(1).at.begin - end).find('\n') != Text::npos;
    }

    /// `LIB_END` on a line of its own, outside classes, above `TEST(a, b) {` or `LIB_API int f();`.
    /// A type may be there, `BOOL` above `WINAPI f(int)`: few have a `_`.
    bool above_capitals() const {
        return !in_class() && block() == Block::declarations &&
               ahead(0).text.find('_') != Text::npos && capitals(ahead(1)) && ends_line();
    }

    /// Whether the name in capitals at ahead(0) is no part of the declaration's grammar.
    bool is_macro() {
        const auto& next = ahead(1);
        if (!key_.empty() && !called_ && !based_) { // `class API X {`, `struct API X : Y {`
            const auto after = ahead(2).text;
            return key_ != "namespace" && next.word && next.text != "final" &&
                   (after == "{" || after == "final" || after == "<" ||
                    (after == ":" && (key_ != "enum" || typed_enum())));
        }
        if (!at_start_) {
            return false;
        }
        if (next.text.empty() || next.first || next.text == "}") {
            // Alone: `FMT_END_NAMESPACE`. In a body it may be a statement.
            return block() == Block::declarations && (next.first || next.text.empty());
        }
        if (above_capitals()) {
            return true;
        }
        if (next.text == "{") { // `API_TRY { f(); }`: a statement, and what stands before it
            return block() == Block::body;
        }
        if (next.text == "~") { // `API ~X();`
            return ahead(2).word;
        }
        if (!next.word) {
            return false;
        }
        if (in_class() && capitals(next) && ahead(2).text == "(" && !around(next.text) &&
            stands_alone(next, ahead(2).at.begin)) {
            return true; // `Q_OBJECT` above `Q_PROPERTY(...)`
        }
        return among(kStarts, next.text) ||
               declares(next.text == "const" || next.text == "volatile" ? 2 : 1);
    }

    /// The one that opens at `at`.
    Call call(std::uint32_t at) const {
        auto rest = tokens_.from(at);
        int depth = 0;
        for (auto t = rest.next(); !t.text.empty(); t = rest.next()) {
            if (t.text == "{" || t.text == "}" || t.text == ";") {
                break; // so no text is read twice: what is asked about starts behind one
            }
            depth += t.text == "(" ? 1 : t.text == ")" ? -1 : 0;
            if (depth == 0) {
                Call out{.end = t.at.end, .after = rest.next(), .then = {}};
                out.then = rest.next();
                return out;
            }
        }
        return {};
    }

    /// `name(...)` in a class, its `(` at `open`, is no declaration and has no `;`:
    /// `Q_PROPERTY(int size READ size)`, `DEPRECATED("use g") void f();`. Of several in a
    /// row, what is behind the last says it of all.
    bool stands_alone(const Token& name, std::uint32_t open) {
        if (name.at.begin < row_end_) {
            return row_alone_;
        }
        row_end_ = name.at.begin + 1;
        auto c = call(open);
        while (c.end != 0 && capitals(c.after) && c.then.text == "(" && !around(c.after.text)) {
            row_end_ = c.after.at.begin + 1;
            c = call(c.then.at.begin);
        }
        const auto& after = c.after;
        const bool ends = after.text.empty() || after.first || after.text == "}" ||
                          after.text == "~" || around(after.text);
        const bool declares = after.word && !among(kSuffixes, after.text) &&
                              (among(kStarts, after.text) || c.then.word || c.then.text == "*" ||
                               c.then.text == "&" || c.then.text == "<" || c.then.text == "::");
        row_alone_ = c.end != 0 && (ends || declares);
        return row_alone_;
    }

    /// `TEST_CASE("reads a frame") {`, `SECTION("empty") {`, `TEST_CASE_FIXTURE(Fix, "x") {`:
    /// the head of a function, but for a text among its parameters.
    bool quoted_head() const {
        constexpr int longest = 32; // tokens of a type in front, `ns::Fix<int, 3>`
        auto rest = tokens_.from(ahead(1).at.end);
        auto t = rest.next();
        for (int i = 0, angles = 0; t.text != "\""; ++i, t = rest.next()) {
            if (t.text == "," && angles <= 0) {
                t = rest.next();
                break;
            }
            angles += t.text == "<" ? 1 : t.text == ">" ? -1 : 0;
            if (i == longest ||
                !(t.word || t.text == "::" || t.text == ">" || (angles > 0 && !ends(t.text)))) {
                return false;
            }
        }
        return t.text == "\"" && call(ahead(1).at.begin).after.text == "{";
    }

    /// No type goes on behind it.
    static bool ends(Text token) {
        return token.empty() || token == ";" || token == "{" || token == "}";
    }

    /// Of the arguments that open at `at`, those that name no type, each with a comma beside
    /// it: a list of the others is left.
    void texts(std::uint32_t at) {
        auto rest = tokens_.from(at);
        auto separator = rest.next(); // the `(`, then each `,`
        bool comma = false;           // in front of the item, where the parser still sees it
        for (int depth = 1; depth > 0;) {
            const auto before = separator.at.begin;
            MacroSpan item{separator.at.end, separator.at.end, MacroSpan::Kind::text};
            bool type = true;
            int angles = 0;
            for (separator = rest.next(); !separator.text.empty(); separator = rest.next()) {
                const auto word = separator.text;
                depth += word == "(" ? 1 : word == ")" ? -1 : 0;
                if (depth == 0 || (word == "," && depth == 1 && angles <= 0)) {
                    break;
                }
                angles += word == "<" ? 1 : word == ">" ? -1 : 0;
                type = type && (separator.word || angles > 0 || word == ">" || word == "::" ||
                                word == "*" || word == "&");
                item.end = separator.at.end;
            }
            const bool more = depth > 0;
            if (type) {
                comma = more;
                continue;
            }
            item.begin = comma ? before : item.begin;
            item.end = more && !comma ? separator.at.end : item.end;
            out_.push_back(item);
            comma = comma && more;
        }
    }

    /// `LONG WINAPI f(int)`: a type, and how the function is called after it. Before a
    /// constructor, `API INLINE X(int)`, both are macros, and `_INLINE_ AABB f(int)` starts
    /// with one: no type is called so.
    bool typed_by_capitals() const {
        return at_start_ && key_.empty() && capitals(ahead(0)) && !ahead(0).text.starts_with('_') &&
               capitals(ahead(1)) && ahead(2).word && ahead(3).text == "(" &&
               !around(ahead(2).text) && !above_capitals();
    }

    /// `enum API E : unsigned char {`, where `enum COLOR c : 2;` is a field of two bits.
    bool typed_enum() const {
        for (std::size_t i = 3; i < read_.size(); ++i) {
            const auto& t = ahead(i);
            if (!t.word && t.text != "::") {
                return i > 3 && t.text == "{";
            }
        }
        return true; // a longer type than any width is
    }

    /// A class of that name is open here.
    bool around(Text name) const { return classes_.contains(name); }

    /// From ahead(i) on, a type and what it declares: the word before is neither.
    bool declares(std::size_t i) const {
        const auto& name = ahead(i);
        if (!name.word) {
            return false;
        }
        if (i > 1 && among(kStarts, name.text)) { // `API const char* f();`
            return true;
        }
        const auto& after = ahead(i + 1);
        if (after.word || after.text == "*" || after.text == "&") {
            return !after.first; // `API Foo f`, `API Foo* f`
        }
        if (after.text == "<") { // `API vector<int> f`: a template's name is no declarator
            return true;
        }
        if (after.text == "(") { // `API X(int);` in `class X`; `API Foo (f)(int);`
            return (i == 1 && around(name.text)) ||
                   (ahead(i + 2).word && ahead(i + 3).text == ")" && ahead(i + 4).text == "(");
        }
        if (after.text != "::") {
            return false;
        }
        // `API X::X(int)`, `API ns::Foo f`; `BOOL X::ready()` has a type in front.
        const auto& second = ahead(i + 2);
        const auto& last = ahead(i + 3);
        return second.text == "~" || last.word || last.text == "*" || last.text == "&" ||
               last.text == "<" || (last.text == "(" && second.text == name.text);
    }

    void see(const Token& t) {
        if (t.text == "(") {
            ++parentheses_;
            called_ = true;
        } else if (t.text == ")") {
            parentheses_ -= parentheses_ > 0 ? 1 : 0;
            if (headed_ && parentheses_ == 0 && ends_line()) {
                start(); // `PRAGMA(push)` on a line of its own, and no `;`
            }
        } else if (t.text == "{") {
            open(t);
            return;
        } else if (t.text == "}") {
            if (!open_.empty()) {
                parentheses_ = held_.back();
                held_.pop_back();
                if (const auto named = classes_.find(open_.back().name);
                    named != classes_.end() && --named->second == 0) {
                    classes_.erase(named);
                }
                open_.pop_back();
            }
            if (parentheses_ == 0) {
                start();
            }
            previous_ = t.text;
            return;
        } else if (parentheses_ == 0) {
            top(t);
        }
        previous_ = t.text;
    }

    /// A token outside parentheses.
    void top(const Token& t) {
        if (t.text == ";" || (t.text == ":" && (previous_ == "public" || previous_ == "private" ||
                                                previous_ == "protected"))) {
            start();
        } else if (t.text == "template") {
            template_ = 0;
            in_template_ = true;
        } else if (in_template_) {
            template_ += t.text == "<" ? 1 : t.text == ">" ? -1 : 0;
            in_template_ = template_ > 0 || t.text != ">";
            at_start_ = !in_template_ && block() != Block::value;
        } else if (t.text == "class" || t.text == "struct" || t.text == "union" ||
                   t.text == "enum" || t.text == "namespace") {
            if (key_ != "enum") { // `enum class E {`
                key_ = t.text;
            }
            called_ = false; // `NO_WARNING(4251) class API X {`: that was no function's `(`
            at_start_ = false;
        } else if (t.text == ":" || t.text == "=") {
            based_ = true;
            at_start_ = false;
        } else {
            if (!key_.empty() && t.word && !based_ && t.text != "final") {
                name_ = t.text;
            }
            // `extern "C"` too.
            at_start_ = at_start_ &&
                        (among(kPrefixes, t.text) || (t.text == "\"" && previous_ == "extern"));
        }
    }

    void open(const Token& t) {
        auto block = Block::value;
        Text name;
        if (parentheses_ != 0) {
            block = previous_ == ")" || called_lambda() ? Block::body : Block::value;
        } else if (key_ == "enum") {
            block = Block::value;
        } else if (!key_.empty() && !called_ && previous_ != "=") {
            block = Block::declarations;
            name = name_;
        } else if (previous_ == "\"") { // `extern "C" {`
            block = Block::declarations;
        } else if (called_ || previous_ == ")" || previous_ == "else" || previous_ == "do" ||
                   previous_ == "try" || previous_ == ";" || previous_ == "{" || previous_ == "}" ||
                   previous_.empty()) {
            block = previous_ == "=" || previous_ == "," || previous_ == "return" ? Block::value
                                                                                  : Block::body;
        }
        open_.push_back(
            {.block = block, .name = name, .type = !name.empty() && key_ != "namespace"});
        if (!name.empty()) {
            ++classes_[name];
        }
        held_.push_back(parentheses_);
        parentheses_ = 0;
        start();
        previous_ = t.text;
    }

    /// `f([&] {`: a body inside parentheses.
    bool called_lambda() const { return previous_ == "]"; }

    Text source_;
    Tokens tokens_;
    std::array<Token, 8> read_; // from at_ on, round
    std::size_t at_ = 0;
    std::vector<MacroSpan> out_;
    std::vector<Open> open_;
    std::unordered_map<Text, std::uint32_t> classes_; // how many of a name are open
    std::vector<int> held_;                           // the open parentheses around each block
    std::uint32_t passed_ = 0;                        // the end of the call last left out
    // What stands_alone() last said, and of the calls up to where.
    std::uint32_t row_end_ = 0;
    bool row_alone_ = false;
    Text previous_;
    Text key_;  // `class`, `struct`, ... of the declaration
    Text name_; // the last word after it
    int parentheses_ = 0;
    int template_ = 0;
    bool in_template_ = false;
    bool at_start_ = true;
    bool called_ = false; // a `(` in the declaration
    bool based_ = false;  // past its `:` or `=`
    bool headed_ = false; // it starts with a call of a name in capitals
};

} // namespace

std::vector<MacroSpan> prefix_macros(std::string_view source) {
    return Scan(source).run();
}

std::vector<MacroSpan> unseen_macros(const TSLanguage* language, std::string_view source) {
    const auto is = [&](std::string_view id) {
        const auto* grammar = find_grammar(id);
        return grammar != nullptr && grammar->language == language;
    };
    const bool c = is("c") || is("cpp");
    if (!c && !is("objc")) {
        return {};
    }
    auto enums = enum_macros(source);
    if (!c) {
        return enums;
    }
    if (enums.empty()) {
        return prefix_macros(source);
    }
    // Read with the enums in place: the names in a body that no `enum` opens are statements.
    const auto prefixes = prefix_macros(without_macros(source, enums));
    std::vector<MacroSpan> out;
    out.reserve(enums.size() + prefixes.size());
    std::ranges::merge(enums, prefixes, std::back_inserter(out), {}, &MacroSpan::begin,
                       &MacroSpan::begin);
    return out;
}

std::string without_macros(std::string_view source, std::span<const MacroSpan> macros) {
    constexpr Text key = "enum";
    std::string out(source);
    for (const auto at : macros) {
        std::replace_if(
            out.begin() + at.begin, out.begin() + at.end, [](char c) { return c != '\n'; },
            ' '); // a call may take several lines
        if (at.kind == MacroSpan::Kind::enum_) {
            out.replace(at.begin, key.size(), key); // over a word that is longer
        }
    }
    return out;
}

} // namespace ulsp::analysis::parse
