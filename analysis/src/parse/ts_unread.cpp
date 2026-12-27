#include "analysis/parse/ts_unread.hpp"

#include "ts_tokens.hpp"

#include <algorithm>
#include <cstddef>
#include <optional>

namespace ulsp::analysis::parse {
namespace {

constexpr std::string_view kUsing = "using";
constexpr std::string_view kAwait = "await";

/// Past the blanks before `at`, on its line.
std::size_t before_blanks(std::string_view text, std::size_t at) {
    while (at > 0 && (text[at - 1] == ' ' || text[at - 1] == '\t')) {
        --at;
    }
    return at;
}

/// Whether a statement can start at `at`, or the head of a `for`: a line does, or what stands
/// before it on its line ends one or opens a block.
bool starts_there(std::string_view text, std::size_t at) {
    const auto end = before_blanks(text, at);
    return end == 0 || std::string_view("\n\r;:{}()").find(text[end - 1]) != std::string_view::npos;
}

/// ` file = open()`, ` file: File = open()`, ` file of files` behind the word that ends at `at`.
bool declares(std::string_view text, std::size_t at) {
    const auto name = text.find_first_not_of(" \t", at);
    if (name == std::string_view::npos || name == at || (text[name] >= '0' && text[name] <= '9')) {
        return false;
    }
    const auto end = word_end(text, name);
    const auto after = text.find_first_not_of(" \t\r\n", end);
    if (end == name || after == std::string_view::npos) {
        return false;
    }
    const auto rest = text.substr(after);
    return rest.starts_with(':') || (rest.starts_with("of") && word_end(rest, 0) == 2) ||
           (rest.starts_with('=') && !rest.starts_with("==") && !rest.starts_with("=>"));
}

/// Past the blanks at `at`.
std::size_t after_blanks(std::string_view text, std::size_t at) {
    return std::min(text.find_first_not_of(" \t\r\n", at), text.size());
}

/// Past `("./a").B.Item` at `at`, just behind an `import`; none for anything else.
std::optional<std::size_t> after_import_type(std::string_view text, std::size_t at) {
    if (at >= text.size() || text[at] != '(') {
        return std::nullopt;
    }
    const auto open = after_blanks(text, at + 1);
    if (open == text.size() || (text[open] != '"' && text[open] != '\'')) {
        return std::nullopt;
    }
    const auto close = text.find_first_of("\"'\n", open + 1);
    if (close == std::string_view::npos || text[close] != text[open]) {
        return std::nullopt;
    }
    auto end = after_blanks(text, close + 1);
    if (end == text.size() || text[end] != ')') {
        return std::nullopt;
    }
    ++end;
    while (end < text.size() && text[end] == '.') {
        end = word_end(text, end + 1);
    }
    return end;
}

/// Finds the members `<T>(x: T): T` that only the end of a line divides from the member before
/// them. It reads the code of a file once, from its start: nothing less tells a template from what
/// it quotes. A `{` holds members in the types of an `interface` or a `type`. Anywhere else such a
/// line may be of a value, `ok ? f` and `<T>(x) : y` behind it, and is left alone.
class Signatures {
public:
    explicit Signatures(std::string_view text) : text_(text) {}

    std::vector<MacroSpan> find() {
        for (bool more = next(); more;) {
            const bool alias = token_ == "type";
            if (before_ == "." || (!alias && token_ != "interface")) {
                more = next();
                continue;
            }
            if (head(alias)) {
                types(alias);
            }
            more = !token_.empty();
        }
        if (lost_) { // a template without an end: which text was code, nobody knows
            out_.clear();
        }
        // One may stand in the parameters of another.
        std::ranges::sort(out_, {}, &MacroSpan::begin);
        return std::move(out_);
    }

private:
    /// Goes to the next token: a word, a string, a template, or one other byte.
    bool next() {
        before_ = token_;
        last_ = at_;
        token_ = {};
        fresh_ = false;
        while (at_ < text_.size()) {
            const auto begin = at_;
            at_ = one_of(" \t\r\n", text_[at_]) ? at_ + 1 : past_comment(text_, at_);
            if (at_ == begin) {
                break;
            }
            fresh_ = fresh_ || text_.substr(begin, at_ - begin).find('\n') != kNowhere;
        }
        begin_ = at_;
        at_ = at_ < text_.size() ? past_token() : at_;
        lost_ = lost_ || at_ == kNowhere;
        if (lost_ || begin_ == text_.size()) {
            return false;
        }
        token_ = text_.substr(begin_, at_ - begin_);
        behind_.took(text_, begin_, at_);
        return true;
    }

    std::size_t past_token() const {
        const char c = text_[at_];
        return word_byte(c)                        ? word_end(text_, at_)
               : one_of("'\"", c)                  ? past_string(text_, at_)
               : c == '`'                          ? past_template(text_, at_)
               : c == '/' && behind_.wants_value() ? past_expression(text_, at_)
                                                   : at_ + 1;
    }

    bool after_arrow() const { return before_ == ">" && last_ > 1 && text_[last_ - 2] == '='; }

    /// From `interface` or `type` to the `{` or the `=` its types stand behind. Both are names
    /// too: then false, at the first token that shows it.
    bool head(bool alias) {
        if (!next() || fresh_ || !word_byte(token_.front())) {
            return false;
        }
        while (next()) {
            if (token_ == "<") {
                if (!past_parameters()) {
                    return false;
                }
            } else if (token_ == (alias ? "=" : "{")) {
                return true;
            } else if (alias || (!word_byte(token_.front()) && token_ != "." && token_ != ",")) {
                return false;
            }
        }
        return false;
    }

    /// From the `<` of `Box<T = {}>` to its `>`.
    bool past_parameters() {
        for (std::size_t open = 1; next();) {
            open += token_ == "<" ? 1U : 0U;
            open -= token_ == ">" && before_ != "=" ? 1U : 0U;
            if (open == 0) {
                return true;
            }
        }
        return false;
    }

    /// Whether the token is on a line of its own, behind something a type can end with: not behind
    /// `(a) =>`, `x:` or `A |`.
    bool divided() const {
        return fresh_ && !before_.empty() && !after_arrow() &&
               (word_byte(before_.back()) || one_of(")]}>'\"`", before_.back()));
    }

    struct Open {
        char close;
        // Of a `{`:
        bool typed = false;        // the member there has its `:`, and so may be at its end
        std::size_t signature = 0; // where a `<` stands that may begin one; 0 for none
        bool parameters = false;   // its `(` was there too
    };

    /// Whether a signature begins at that `<`, asked at each token behind a bracket that closed.
    /// It is `<T>`, then `(x: T)`, and no `=>`: `<T>(x: T) => T` is a type, which goes on with the
    /// member before where that ends with `extends`.
    void decide(Open& in) {
        if (!in.parameters && token_ == "(") {
            in.parameters = true;
            return;
        }
        if (in.parameters && text_.substr(begin_, 2) != "=>") {
            out_.push_back({.begin = static_cast<std::uint32_t>(in.signature - 1),
                            .end = static_cast<std::uint32_t>(in.signature),
                            .kind = MacroSpan::Kind::semicolon});
        }
        in.signature = 0;
    }

    /// Reads the types behind head(), and stops at the token behind them.
    void types(bool alias) {
        const auto found = static_cast<std::ptrdiff_t>(out_.size());
        std::vector<Open> open;
        for (bool more = !alias || next(); more; more = next()) {
            const char c = token_.front();
            if (alias && open.empty() &&
                (one_of(";,)]}", c) || (divided() && !one_of("|&?:=.", c)))) {
                return;
            }
            if (!open.empty() && open.back().signature != 0) {
                decide(open.back());
            }
            if (!open.empty() && open.back().typed && open.back().close == '}' && divided() &&
                (word_byte(c) || one_of("'\"([<", c))) {
                open.back().typed = false; // another member
                if (c == '<' && one_of(" \t", text_[begin_ - 1])) {
                    open.back().signature = begin_;
                    open.back().parameters = false;
                }
            }
            if (const auto pair = std::string_view("{([<").find(c); pair != kNowhere) {
                open.push_back({.close = "})]>"[pair]});
            } else if (one_of("})]>", c) && !(c == '>' && before_ == "=")) {
                if (open.empty() || open.back().close != c) {
                    break; // no code that is understood
                }
                open.pop_back();
                if (open.empty() && !alias) {
                    next();
                    return;
                }
            } else if (!open.empty() && one_of(":;,", c)) {
                open.back().typed = c == ':';
            }
        }
        if (!open.empty() || !token_.empty()) {
            out_.erase(out_.begin() + found, out_.end());
            token_ = {};
        }
    }

    std::string_view text_;
    std::string_view token_;  // empty: at the end
    std::string_view before_; // the token before it
    Behind behind_;           // of the tokens so far
    std::size_t begin_ = 0;   // of the token
    std::size_t at_ = 0;      // behind it
    std::size_t last_ = 0;    // behind the token before it
    bool fresh_ = false;      // a line ended between the two
    bool lost_ = false;
    std::vector<MacroSpan> out_;
};

/// Whether a line of `text` begins as `<T>(` or `<T extends` do, and `<p>` or `<Till size=` do
/// not: a file without one is not read again.
bool may_have_signatures(std::string_view text) {
    for (auto at = text.find('<'); at != kNowhere; at = text.find('<', at + 1)) {
        const auto indent = before_blanks(text, at);
        if (indent == at || indent == 0 || text[indent - 1] != '\n') {
            continue;
        }
        const auto name = after_blanks(text, at + 1);
        const auto end = word_end(text, name);
        const auto rest = text.substr(after_blanks(text, end));
        if (end != name &&
            (rest.starts_with(',') || rest.starts_with('=') || rest.starts_with("extends") ||
             text.substr(name, end - name) == "const" ||
             (rest.starts_with('>') && rest.substr(after_blanks(rest, 1)).starts_with('(')))) {
            return true;
        }
    }
    return false;
}

} // namespace

std::vector<MacroSpan> ts_generic_signatures(std::string_view source) {
    return may_have_signatures(source) ? Signatures(source).find() : std::vector<MacroSpan>{};
}

std::vector<MacroSpan> ts_import_arrays(std::string_view source) {
    constexpr std::string_view import = "import";
    std::vector<MacroSpan> out;
    for (auto at = source.find(import); at != std::string_view::npos;
         at = source.find(import, at + import.size())) {
        const auto type = after_import_type(source, at + import.size());
        if (!type || (at > 0 && word_byte(source[at - 1]))) {
            continue;
        }
        for (auto open = after_blanks(source, *type); source.substr(open).starts_with('[');) {
            const auto close = after_blanks(source, open + 1);
            if (!source.substr(close).starts_with(']')) {
                break; // `import("./a").Item["name"]`
            }
            for (const auto bracket : {open, close}) {
                out.push_back({.begin = static_cast<std::uint32_t>(bracket),
                               .end = static_cast<std::uint32_t>(bracket + 1),
                               .kind = MacroSpan::Kind::text});
            }
            open = after_blanks(source, close + 1);
        }
    }
    return out;
}

std::vector<MacroSpan> ts_unread(std::string_view source) {
    auto out = ts_using_declarations(source);
    for (const auto& more : {ts_import_arrays(source), ts_generic_signatures(source)}) {
        out.insert(out.end(), more.begin(), more.end());
    }
    std::ranges::sort(out, {}, &MacroSpan::begin);
    return out;
}

std::vector<MacroSpan> ts_using_declarations(std::string_view source) {
    std::vector<MacroSpan> out;
    const auto add = [&](std::size_t begin, std::string_view word, MacroSpan::Kind kind) {
        out.push_back({.begin = static_cast<std::uint32_t>(begin),
                       .end = static_cast<std::uint32_t>(begin + word.size()),
                       .kind = kind});
    };
    for (auto at = source.find(kUsing); at != std::string_view::npos;
         at = source.find(kUsing, at + kUsing.size())) {
        if ((at > 0 && word_byte(source[at - 1])) || !declares(source, at + kUsing.size())) {
            continue;
        }
        const auto before = before_blanks(source, at);
        const bool awaited = before < at && source.substr(0, before).ends_with(kAwait);
        if (!starts_there(source, awaited ? before - kAwait.size() : at)) {
            continue;
        }
        if (awaited) {
            add(before - kAwait.size(), kAwait, MacroSpan::Kind::text);
        }
        add(at, kUsing, MacroSpan::Kind::const_);
    }
    return out;
}

} // namespace ulsp::analysis::parse
