#include "cpp_macro_bodies.hpp"

#include "text_scan.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace ulsp::analysis::extract::detail {
namespace {

using Text = std::string_view;

/// Words that name nothing, and the macros every compiler has.
constexpr auto kReserved = std::to_array<Text>({"_Alignas",
                                                "_Alignof",
                                                "_Atomic",
                                                "_Bool",
                                                "_Generic",
                                                "_Noreturn",
                                                "_Static_assert",
                                                "_Thread_local",
                                                "__FILE__",
                                                "__LINE__",
                                                "__VA_ARGS__",
                                                "__VA_OPT__",
                                                "__attribute__",
                                                "__extension__",
                                                "__func__",
                                                "__typeof__",
                                                "alignas",
                                                "alignof",
                                                "asm",
                                                "auto",
                                                "bool",
                                                "break",
                                                "case",
                                                "catch",
                                                "char",
                                                "class",
                                                "co_await",
                                                "co_return",
                                                "co_yield",
                                                "const",
                                                "const_cast",
                                                "consteval",
                                                "constexpr",
                                                "constinit",
                                                "continue",
                                                "decltype",
                                                "default",
                                                "defined",
                                                "delete",
                                                "do",
                                                "double",
                                                "dynamic_cast",
                                                "else",
                                                "enum",
                                                "explicit",
                                                "extern",
                                                "false",
                                                "final",
                                                "float",
                                                "for",
                                                "friend",
                                                "goto",
                                                "if",
                                                "inline",
                                                "int",
                                                "long",
                                                "mutable",
                                                "namespace",
                                                "new",
                                                "noexcept",
                                                "nullptr",
                                                "operator",
                                                "override",
                                                "private",
                                                "protected",
                                                "public",
                                                "register",
                                                "reinterpret_cast",
                                                "requires",
                                                "restrict",
                                                "return",
                                                "short",
                                                "signed",
                                                "sizeof",
                                                "static",
                                                "static_assert",
                                                "static_cast",
                                                "struct",
                                                "switch",
                                                "template",
                                                "this",
                                                "thread_local",
                                                "throw",
                                                "true",
                                                "try",
                                                "typedef",
                                                "typeid",
                                                "typename",
                                                "typeof",
                                                "union",
                                                "unsigned",
                                                "using",
                                                "virtual",
                                                "void",
                                                "volatile",
                                                "wchar_t",
                                                "while"});
static_assert(std::ranges::is_sorted(kReserved), "searched by halves");

/// After one of these a name is used; after any other word it is declared.
constexpr auto kBeforeUse =
    std::to_array<Text>({"case", "co_await", "co_return", "co_yield", "delete", "do", "else",
                         "goto", "new", "return", "sizeof", "throw", "typeid"});
static_assert(std::ranges::is_sorted(kBeforeUse), "searched by halves");

bool reserved(Text word) {
    return std::ranges::binary_search(kReserved, word);
}

struct Token {
    Span at;
    Text text;
    bool name = false;
};

/// The start of what follows `at` that is no blank, comment or joined line.
std::uint32_t skip_blank(Text source, std::uint32_t at, std::uint32_t end) {
    while (at < end) {
        const auto rest = source.substr(at, end - at);
        if (space(source[at]) || (source[at] == '\\' && rest.size() > 1 && space(source[at + 1]))) {
            ++at;
        } else if (rest.starts_with("//")) {
            return end;
        } else if (rest.starts_with("/*")) {
            const auto close = rest.find("*/", 2);
            at = close == Text::npos ? end : at + static_cast<std::uint32_t>(close) + 2;
        } else {
            break;
        }
    }
    return at;
}

/// The end of the string or character literal that opens at `at`.
std::uint32_t literal_end(Text source, std::uint32_t at, std::uint32_t end) {
    const char quote = source[at++];
    while (at < end && source[at] != quote) {
        at += source[at] == '\\' ? 2U : 1U;
    }
    return std::min(at + 1, end);
}

std::vector<Token> tokens(Text source, Span body) {
    std::vector<Token> out;
    constexpr std::array<Text, 5> pairs{"::", "->", "##", "==", ".*"};
    for (auto at = skip_blank(source, body.begin, body.end); at < body.end;
         at = skip_blank(source, at, body.end)) {
        const auto begin = at;
        const char c = source[at];
        const bool number = c >= '0' && c <= '9';
        if (ident(c)) {
            while (at < body.end && (ident(source[at]) || (number && source[at] == '\'') ||
                                     (number && source[at] == '.'))) {
                ++at;
            }
        } else if (c == '"' || c == '\'') {
            at = literal_end(source, at, body.end);
        } else {
            const auto two = source.substr(at, std::min<std::uint32_t>(2, body.end - at));
            at += std::ranges::find(pairs, two) != pairs.end() ? 2U : 1U;
        }
        out.push_back({.at = {begin, at},
                       .text = source.substr(begin, at - begin),
                       .name = ident(c) && !number});
    }
    return out;
}

class Body {
public:
    Body(std::vector<Token> tokens, std::span<const Text> parameters, bool variadic)
        : tokens_(std::move(tokens)), arguments_(parameters.size()), variadic_(variadic) {
        for (std::uint32_t k = 0; k < parameters.size(); ++k) {
            parameters_.emplace(parameters[k], k);
        }
    }

    MacroBody read() {
        for (std::size_t i = 0; i < tokens_.size(); ++i) {
            const auto& t = tokens_[i];
            if (t.text == "(") {
                calls_.push_back({callee(i), 0});
            } else if (t.text == ")" && !calls_.empty()) {
                calls_.pop_back();
            } else if (t.text == "," && !calls_.empty()) {
                auto& index = calls_.back().index;
                index = index == UINT8_MAX ? index : static_cast<std::uint8_t>(index + 1);
            } else if (const auto k = parameters_.find(t.text); k != parameters_.end()) {
                argument(i, arguments_[k->second]);
            } else if (t.name && !reserved(t.text)) {
                use(i);
            }
        }
        makes();
        spaces();
        return std::move(out_);
    }

private:
    /// Parentheses that are open, and what is called with them: empty for none, or for
    /// what is no macro (`o.f(`, `a::f(`, a parameter).
    struct Call {
        Text callee;
        std::uint8_t index;
    };

    /// How the body uses one of its parameters.
    struct Argument {
        bool itself = false;
        bool global = false;
        bool other = false;
        bool declared = false;
        std::vector<Call> handed;
    };

    Text text(std::size_t i) const { return i < tokens_.size() ? tokens_[i].text : Text{}; }

    Text before(std::size_t i, std::size_t steps = 1) const {
        return i >= steps ? tokens_[i - steps].text : Text{};
    }

    bool parameter(Text word) const { return parameters_.contains(word); }

    Text callee(std::size_t open) const {
        if (open == 0 || !tokens_[open - 1].name || reserved(tokens_[open - 1].text) ||
            parameter(tokens_[open - 1].text)) {
            return {};
        }
        const auto access = before(open, 2);
        return access == "." || access == "->" || access == "::" ? Text{} : tokens_[open - 1].text;
    }

    /// The token starts an argument of something called by its bare name.
    bool given(std::size_t i) const {
        return !calls_.empty() && !calls_.back().callee.empty() &&
               (before(i) == "(" || before(i) == ",");
    }

    void argument(std::size_t i, Argument& out) const {
        const auto last = before(i);
        const auto next = text(i + 1);
        const bool range = last == "." && before(i, 2) == "."; // `case a ... b:`
        const bool member = !calls_.empty() && calls_.back().index == 1 &&
                            calls_.back().callee.ends_with("offsetof");
        if (pasted(i) || label(i) || tag(i) || (last == "." && !range) || last == "->" || member) {
            out.other = true;
        } else if (last == "::") {
            const bool path = i >= 2 && (tokens_[i - 2].name || before(i, 2) == ">");
            out.global = out.global || !path;
            out.other = out.other || path;
        } else if (declares(i)) {
            out.declared = true;
        } else if (given(i) && (next == "," || next == ")")) {
            out.handed.push_back(calls_.back());
        } else {
            out.itself = true;
        }
    }

    void makes() {
        for (std::uint32_t k = 0; k < std::min<std::size_t>(arguments_.size(), kMacroArguments);
             ++k) {
            const auto& argument = arguments_[k];
            const auto made = argument.declared          ? MacroArgument::other
                              : argument.itself          ? MacroArgument::itself
                              : !argument.handed.empty() ? MacroArgument::handed
                              : argument.other           ? MacroArgument::other
                              : argument.global          ? MacroArgument::global
                                                         : MacroArgument::itself;
            const bool rest = variadic_ && k + 1 == arguments_.size();
            for (auto slot = k; slot < (rest ? kMacroArguments : k + 1); ++slot) {
                out_.makes |= static_cast<std::uint32_t>(made) << (2U * slot);
            }
            for (const auto& to : argument.handed) {
                if (made == MacroArgument::handed) {
                    out_.handed.push_back({static_cast<std::uint8_t>(k), to.callee, to.index});
                }
            }
        }
    }

    /// MacroBody::opens and closes.
    void spaces() {
        const auto braces = [&](Text b) { return std::ranges::count(tokens_, b, &Token::text); };
        const auto left = braces("{") - braces("}");
        out_.closes = left < 0;
        for (std::size_t i = 0; left > 0;) {
            const bool transparent = text(i) == "inline";
            i += transparent ? 1U : 0U;
            if (text(i) != "namespace" || (transparent && out_.opens.empty())) {
                return;
            }
            const auto had = out_.opens.size();
            do { // `namespace lib::inline v1`
                i += text(i + 1) == "inline" ? 2U : 1U;
                if (i >= tokens_.size() || !tokens_[i].name || reserved(text(i)) ||
                    parameter(text(i))) {
                    out_.opens.resize(had);
                    return;
                }
                out_.opens.push_back(text(i));
                ++i;
            } while (text(i) == "::");
            if (text(i) != "{") { // `namespace JOIN(lib, 1) {`, `namespace a = b;`
                out_.opens.resize(had);
                return;
            }
            ++i;
        }
    }

    /// `#x` and `a ## b`: the name is a piece of another, or of a string.
    bool pasted(std::size_t i) const {
        return before(i) == "#" || before(i) == "##" || text(i + 1) == "##";
    }

    /// `goto x` and `x:`: a function's own.
    bool label(std::size_t i) const {
        return before(i) == "goto" || (text(i + 1) == ":" && starts_statement(i));
    }

    /// The `x` of `struct x`: whatever else is called that is not meant.
    bool tag(std::size_t i) const {
        const auto word = before(i);
        return (word == "struct" || word == "union" || word == "enum" || word == "class") &&
               text(i + 1) != "::";
    }

    bool starts_statement(std::size_t i) const {
        const auto last = before(i);
        return last.empty() || last == ";" || last == "{" || last == "}";
    }

    /// `int i`, `T tmp`, `T *p =`: the body's own name.
    bool declares(std::size_t i) const {
        const auto next = text(i + 1);
        const bool ends = next == "=" || next == ";" || next == "," || next == "[" || next == ":";
        auto at = i;
        while (at > 0 && (before(at) == "*" || before(at) == "&")) {
            --at;
        }
        if (at == 0 || !tokens_[at - 1].name || !ends) {
            return false;
        }
        const auto word = tokens_[at - 1].text;
        if (std::ranges::binary_search(kBeforeUse, word)) {
            return false;
        }
        // `a * b;` multiplies unless a statement starts with it.
        const auto start = before(at, 2);
        return at == i || start.empty() || start == ";" || start == "{" || start == "(" ||
               start == "const" || start == "struct";
    }

    void use(std::size_t i) {
        const auto word = tokens_[i].text;
        if (pasted(i) || label(i)) {
            return;
        }
        MacroUse out{.at = tokens_[i].at, .context = context(i)};
        const auto access = before(i);
        if (access == "." || access == "->") {
            out.receiver = "?";
        } else if (access == "::") {
            if (!path(i, out.receiver)) {
                return;
            }
            out.path = true;
        } else {
            if (declares(i)) {
                declared_.insert(word);
            }
            if (declared_.contains(word)) {
                return;
            }
            if (text(i + 1) == "::") {
                return; // the scope of what follows
            }
        }
        if (const auto tag = before(i); tag == "struct" || tag == "union" || tag == "enum") {
            out.receiver = tag;
            out.path = true;
        }
        if (out.receiver.empty() && given(i)) {
            out.given_to = calls_.back().callee;
            out.index = calls_.back().index;
        }
        out_.uses.push_back(std::move(out));
    }

    RefContext context(std::size_t i) const {
        const auto next = text(i + 1);
        const auto word = before(i);
        if (word == "struct" || word == "union" || word == "enum" || word == "class" ||
            word == "typename") {
            return RefContext::type;
        }
        if (next == "(") {
            return RefContext::call;
        }
        constexpr Text assigning = "+-*/%&|^";
        const bool compound = next.size() == 1 && assigning.find(next) != Text::npos &&
                              text(i + 2) == "=" &&
                              tokens_[i + 1].at.end == tokens_[i + 2].at.begin;
        return next == "=" || compound ? RefContext::write : RefContext::read;
    }

    /// The scope in front of `::` at i-1, `a::b` or `::`; false when an argument
    /// or something else than names is in it, and for one nobody writes.
    bool path(std::size_t i, std::string& scope) const {
        constexpr std::size_t longest = 64; // tokens
        auto first = i - 1;                 // the `::`
        while (first > 0 && tokens_[first - 1].name && !reserved(tokens_[first - 1].text)) {
            if (parameter(tokens_[first - 1].text) || pasted(first - 1) || i - first > longest) {
                return false;
            }
            --first;
            if (first == 0 || tokens_[first - 1].text != "::") {
                break;
            }
            --first;
        }
        const bool global = tokens_[first].text == "::";
        if (global && first > 0 && before(first) == ">") {
            return false; // `T<int>::f`
        }
        for (auto t = first; t + 1 < i; ++t) {
            scope += tokens_[t].text;
        }
        if (global && first + 1 == i) {
            scope = "::";
        }
        return true;
    }

    std::vector<Token> tokens_;
    std::unordered_map<Text, std::uint32_t> parameters_;
    std::vector<Argument> arguments_; // one per parameter
    bool variadic_;
    std::vector<Call> calls_;
    std::unordered_set<Text> declared_;
    MacroBody out_;
};

} // namespace

std::uint32_t directive_end(std::string_view source, std::uint32_t at) {
    const auto size = static_cast<std::uint32_t>(source.size());
    while (at < size && source[at] != '\n') {
        const auto rest = source.substr(at);
        if (rest.starts_with("\\\n")) {
            at += 2;
        } else if (rest.starts_with("\\\r\n")) {
            at += 3;
        } else if (rest.starts_with("/*")) {
            const auto close = rest.find("*/", 2);
            at =
                close == std::string_view::npos ? size : at + static_cast<std::uint32_t>(close) + 2;
        } else if (rest.starts_with("//")) {
            ++at; // to the end of the line: what follows opens no comment
            while (at < size && source[at] != '\n' && !source.substr(at).starts_with("\\\n")) {
                ++at;
            }
        } else if (source[at] == '"' || source[at] == '\'') {
            const auto line =
                static_cast<std::uint32_t>(std::min<std::size_t>(source.find('\n', at), size));
            const auto end = literal_end(source, at, size);
            at = end > line && source[line - 1] != '\\' ? line : end; // an apostrophe in prose
        } else {
            ++at;
        }
    }
    return std::min(at, size);
}

MacroBody macro_body(std::string_view source, Span body,
                     std::span<const std::string_view> parameters, bool variadic) {
    return Body(tokens(source, body), parameters, variadic).read();
}

} // namespace ulsp::analysis::extract::detail
