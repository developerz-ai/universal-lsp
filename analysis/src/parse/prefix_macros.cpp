#include "analysis/parse/prefix_macros.hpp"

#include "analysis/grammars.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <string>
#include <unordered_map>

namespace ulsp::analysis::parse {
namespace {

using Text = std::string_view;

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

template <std::size_t N>
bool among(const std::array<Text, N>& words, Text word) {
    return std::ranges::binary_search(words, word);
}

bool word_char(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' ||
           static_cast<unsigned char>(c) >= 0x80;
}

struct Token {
    MacroSpan at;
    Text text; // empty: the end of the text
    bool word = false;
    bool first = false; // after a directive: nothing before it is its line's
};

/// `FMT_API`: three characters or more, capitals, digits and `_`, a capital first.
bool capitals(const Token& t) {
    return t.word && t.text.size() >= 3 && t.text[0] >= 'A' && t.text[0] <= 'Z' &&
           std::ranges::all_of(t.text, [](char c) {
               return (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
           });
}

/// The tokens of C-family text: comments, directives and literals' insides left out.
class Tokens {
public:
    explicit Tokens(Text source) : source_(source) {}

    Token next() {
        bool directive = skip();
        const auto begin = at_;
        if (at_ >= source_.size()) {
            return {.at = {begin, begin}, .text = {}, .word = false, .first = directive};
        }
        const char c = source_[at_];
        const bool number = c >= '0' && c <= '9';
        if (number) {
            digits();
        } else if (word_char(c)) {
            while (at_ < source_.size() && word_char(source_[at_])) {
                ++at_;
            }
            if (at_ < source_.size() && source_[at_] == '"' && source_[at_ - 1] == 'R') {
                raw_string();
                return {.at = {begin, at_}, .text = "\"", .word = false, .first = directive};
            }
        } else if (c == '"' || c == '\'') {
            literal(c);
            return {.at = {begin, at_}, .text = "\"", .word = false, .first = directive};
        } else {
            at_ += source_.substr(at_).starts_with("::") ? 2U : 1U;
        }
        return {.at = {begin, at_},
                .text = source_.substr(begin, at_ - begin),
                .word = !number && word_char(c),
                .first = directive};
    }

private:
    /// To the next token; true when a directive was passed, or this is the start.
    bool skip() {
        bool directive = at_ == 0;
        while (at_ < source_.size()) {
            const auto rest = source_.substr(at_);
            if (rest[0] == '\n') {
                line_ = true;
                ++at_;
            } else if (rest[0] == ' ' || rest[0] == '\t' || rest[0] == '\r' || rest[0] == '\\') {
                ++at_;
            } else if (rest.starts_with("//")) {
                to_line_end();
            } else if (rest.starts_with("/*")) {
                const auto end = rest.find("*/", 2);
                at_ = end == Text::npos ? size() : at_ + static_cast<std::uint32_t>(end) + 2;
            } else if (rest[0] == '#' && line_) {
                to_line_end();
                directive = true;
            } else {
                break;
            }
        }
        line_ = false;
        return directive;
    }

    /// A number, `1'000` and `0x1.8p3` too.
    void digits() {
        while (at_ < source_.size() && (word_char(source_[at_]) || source_[at_] == '.' ||
                                        (source_[at_] == '\'' && at_ + 1 < source_.size() &&
                                         word_char(source_[at_ + 1])))) {
            ++at_;
        }
    }

    void to_line_end() {
        while (at_ < source_.size() && source_[at_] != '\n') {
            const auto rest = source_.substr(at_);
            if (rest.starts_with("/*")) { // a comment carries a directive on
                const auto end = rest.find("*/", 2);
                at_ = end == Text::npos ? size() : at_ + static_cast<std::uint32_t>(end) + 2;
                continue;
            }
            at_ += rest.starts_with("\\\n") ? 2U : rest.starts_with("\\\r\n") ? 3U : 1U;
        }
        at_ = std::min(at_, size());
    }

    void literal(char quote) {
        ++at_;
        while (at_ < source_.size() && source_[at_] != quote && source_[at_] != '\n') {
            at_ += source_[at_] == '\\' ? 2U : 1U;
        }
        at_ = std::min(at_ + 1, size());
    }

    void raw_string() {
        const auto open = source_.find('(', at_);
        if (open == Text::npos || open - at_ > 17) {
            literal('"');
            return;
        }
        const auto close = ")" + std::string(source_.substr(at_ + 1, open - at_ - 1)) + "\"";
        const auto end = source_.find(close, open);
        at_ = end == Text::npos ? size() : static_cast<std::uint32_t>(end + close.size());
    }

    std::uint32_t size() const { return static_cast<std::uint32_t>(source_.size()); }

    Text source_;
    std::uint32_t at_ = 0;
    bool line_ = true;
};

/// What a `{` opens.
enum class Block : std::uint8_t {
    declarations, // a namespace, a class, `extern "C"`
    body,         // of a function, a loop, ...
    value,        // `= {1, 2}`, an enum's names
};

class Scan {
public:
    explicit Scan(Text source) : tokens_(source) {
        for (auto& token : read_) {
            token = tokens_.next();
        }
    }

    std::vector<MacroSpan> run() {
        for (; !ahead(0).text.empty(); step()) {
            const auto t = ahead(0);
            if (t.first && block() != Block::value && parentheses_ == 0) {
                start(); // a directive ends whatever a macro before it was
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
        Text name; // of a class
    };

    Block block() const { return open_.empty() ? Block::declarations : open_.back().block; }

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
    }

    /// Whether the name in capitals at ahead(0) is no part of the declaration's grammar.
    bool is_macro() const {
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
        if (next.text == "{") { // `API_TRY { f(); }`: a statement, and what stands before it
            return block() == Block::body;
        }
        if (next.text == "~") { // `API ~X();`
            return ahead(2).word;
        }
        if (!next.word) {
            return false;
        }
        return among(kStarts, next.text) ||
               declares(next.text == "const" || next.text == "volatile" ? 2 : 1);
    }

    /// `LONG WINAPI f(int)`: a type, and how the function is called after it. Before a
    /// constructor, `API INLINE X(int)`, both are macros.
    bool typed_by_capitals() const {
        return at_start_ && key_.empty() && capitals(ahead(0)) && capitals(ahead(1)) &&
               ahead(2).word && ahead(3).text == "(" && !around(ahead(2).text);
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
        open_.push_back({.block = block, .name = name});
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

    Tokens tokens_;
    std::array<Token, 8> read_; // from at_ on, round
    std::size_t at_ = 0;
    std::vector<MacroSpan> out_;
    std::vector<Open> open_;
    std::unordered_map<Text, std::uint32_t> classes_; // how many of a name are open
    std::vector<int> held_;                           // the open parentheses around each block
    Text previous_;
    Text key_;  // `class`, `struct`, ... of the declaration
    Text name_; // the last word after it
    int parentheses_ = 0;
    int template_ = 0;
    bool in_template_ = false;
    bool at_start_ = true;
    bool called_ = false; // a `(` in the declaration
    bool based_ = false;  // past its `:` or `=`
};

} // namespace

std::vector<MacroSpan> prefix_macros(std::string_view source) {
    return Scan(source).run();
}

bool has_prefix_macros(const TSLanguage* language) {
    const auto is = [&](std::string_view id) {
        const auto* grammar = find_grammar(id);
        return grammar != nullptr && grammar->language == language;
    };
    return is("c") || is("cpp");
}

} // namespace ulsp::analysis::parse
