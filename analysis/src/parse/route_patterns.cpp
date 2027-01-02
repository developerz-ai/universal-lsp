#include "analysis/parse/route_patterns.hpp"

#include "query_scanner.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ulsp::analysis::parse {
namespace {

using detail::in_capture_name;
using detail::Scanner;

/// A blank of any of the languages: a form feed is one to Python and C.
bool is_space(char c) {
    return detail::is_space(c) || c == '\f' || c == '\v';
}

constexpr std::string_view kBlanks = " \t\r\n\f\v";

/// What a name is written in: ASCII letters, digits, `_`, and every byte of a
/// non-ASCII character (`@应用.get`), which only a name holds.
constexpr auto kWordChars = [] {
    std::array<bool, 256> out{};
    for (const char c : std::string_view("abcdefghijklmnopqrstuvwxyz"
                                         "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_")) {
        out.at(static_cast<unsigned char>(c)) = true;
    }
    for (std::size_t byte = 0x80; byte < out.size(); ++byte) {
        out.at(byte) = true;
    }
    return out;
}();

bool word_char(char c) {
    return kWordChars[static_cast<unsigned char>(c)];
}

/// Calls `each` with the parts of `text` between `separator`s, empty ones left out.
template <class F>
void split(std::string_view text, char separator, const F& each) {
    while (!text.empty()) {
        const auto end = std::min(text.find(separator), text.size());
        if (end != 0) {
            each(text.substr(0, end));
        }
        text.remove_prefix(std::min(end + 1, text.size()));
    }
}

/// The longest comment a tail looks past: what is read after each word stays
/// bounded, and the file is read once however many words a long comment follows.
constexpr std::size_t kLongestComment = 1024;

enum class Comment : std::uint8_t { none, skipped, too_long };

/// Past a comment of any of the languages that starts `rest`: `// x`, `/* x */`,
/// `# x`, `-- x`. What is no comment in one of them only lets more files
/// through; a comment taken for code would hide a route.
Comment skip_comment(std::string_view& rest) {
    const bool block = rest.starts_with("/*");
    if (!block && !rest.starts_with("//") && !rest.starts_with('#') && !rest.starts_with("--")) {
        return Comment::none;
    }
    const auto near = rest.substr(0, kLongestComment);
    const auto end = block ? near.find("*/", 2) : near.find('\n');
    if (block && end != std::string_view::npos &&
        near.substr(2, end - 2).find("/*") != std::string_view::npos) {
        return Comment::too_long; // Rust's nest: where this one ends is not read
    }
    if (end == std::string_view::npos) {
        if (near.size() == rest.size() && !block) {
            rest = {}; // a line comment that ends the text
            return Comment::skipped;
        }
        return Comment::too_long;
    }
    rest.remove_prefix(block ? end + 2 : end);
    return Comment::skipped;
}

void skip_blanks(std::string_view& rest) {
    while (!rest.empty() && is_space(rest.front())) {
        rest.remove_prefix(1);
    }
}

/// Past a line continuation that starts `rest` (`\` before a line's end).
bool skip_continuation(std::string_view& rest) {
    for (const std::string_view end : {"\\\n", "\\\r\n"}) {
        if (rest.starts_with(end)) {
            rest.remove_prefix(end.size());
            return true;
        }
    }
    return false;
}

/// A query string that starts `rest`, its escapes read; `rest` is left past it.
std::string read_string(std::string_view& rest) {
    std::string out;
    std::size_t i = 1;
    for (; i < rest.size() && rest[i] != '"'; ++i) {
        i += rest[i] == '\\' && i + 1 < rest.size() ? 1U : 0U;
        out += rest[i];
    }
    rest.remove_prefix(std::min(i + 1, rest.size()));
    return out;
}

/// What a pattern's own syntax says of routes: its captures and its
/// `(#set! route.text "...")`, not what a `;` comment or a string holds.
struct OfRoutes {
    bool makes = false; // captures what finds a route by itself
    bool adds = false;  // captures some other `@route.*`
    bool other = false; // captures a fact that is no route's (`@reference.call`)
    std::optional<std::string> text;
};

OfRoutes read_pattern(std::string_view rest) {
    OfRoutes out;
    while (!rest.empty()) {
        const char c = rest.front();
        if (c == '"') {
            (void)read_string(rest);
        } else if (c == ';') {
            rest.remove_prefix(std::min(rest.find('\n'), rest.size()));
        } else if (c == '@') {
            rest.remove_prefix(1);
            std::size_t end = 0;
            while (end < rest.size() && in_capture_name(rest[end])) {
                ++end;
            }
            const auto name = rest.substr(0, end);
            out.makes = out.makes || name == "definition.route" || name == "route.rails";
            out.adds = out.adds || name.starts_with("route.");
            out.other = out.other || (!name.starts_with("route.") && !name.starts_with('_') &&
                                      name != "definition.route");
            rest.remove_prefix(end);
        } else if (c == '#' && rest.starts_with("#set!")) {
            rest.remove_prefix(5);
            skip_blanks(rest);
            if (rest.starts_with("route.text") && rest.size() > 10 && is_space(rest[10])) {
                rest.remove_prefix(10);
                skip_blanks(rest);
                if (rest.starts_with('"')) {
                    out.text = read_string(rest);
                }
            }
        } else {
            rest.remove_prefix(1);
        }
    }
    return out;
}

} // namespace

void RouteText::need(std::string_view spec) {
    const auto end = std::min(spec.find(' '), spec.size());
    std::vector<std::string> tails;
    split(spec.substr(end), ' ', [&](std::string_view tail) { tails.emplace_back(tail); });
    split(spec.substr(0, end), '|', [&](std::string_view word) {
        Word w;
        if (word.starts_with("@.")) {
            w.place = Place::decorator;
        } else if (word.starts_with('!')) {
            w.place = Place::no_member;
        } else if (word.starts_with('~')) {
            w.place = Place::ending;
        } else if (!word_char(word.front())) {
            w.place = Place::after;
            w.before = word.front();
        }
        while (!word.empty() && !word_char(word.front())) {
            word.remove_prefix(1);
        }
        if (word.empty()) {
            return;
        }
        w.text = word;
        w.tails = tails;
        words_.at(static_cast<unsigned char>(word.back())).push_back(std::move(w));
    });
}

bool RouteText::stands(std::string_view source, std::size_t start, const Word& word,
                       bool decorated) {
    const auto before = start == 0 ? '\0' : source[start - 1];
    switch (word.place) {
    case Place::after: { // `@ GET`, `#[ /* x */ get(`: blanks and comments may stand between
        if (start == 0) {
            return false;
        }
        auto at = source.find_last_not_of(kBlanks, start - 1);
        // Back over block comments, each read in a window: one longer is not
        // read, and the file may hold a route.
        while (at != std::string_view::npos && at >= 1 && source[at] == '/' &&
               source[at - 1] == '*') {
            const auto from = at > kLongestComment ? at - kLongestComment : 0;
            const auto inside = source.substr(from, at - 1 - from);
            const auto open = inside.rfind("/*");
            const auto around = open == std::string_view::npos || open == 0
                                    ? std::string_view::npos
                                    : inside.rfind("/*", open - 1);
            // None in the window, one with a `*/` inside (Rust nests them:
            // `/* a /* b */ c */`), or one in another (`/* of src/*.rs */`): where it
            // opens is not sure. Let it through.
            if (open == std::string_view::npos ||
                inside.find("*/", open + 2) != std::string_view::npos ||
                (around != std::string_view::npos && inside.find("*/", around + 2) >= open)) {
                return true;
            }
            at = from + open == 0 ? std::string_view::npos
                                  : source.find_last_not_of(kBlanks, from + open - 1);
        }
        return at != std::string_view::npos && source[at] == word.before;
    }
    case Place::no_member:
        return before != '.';
    case Place::decorator:
        return decorated;
    case Place::anywhere:
    case Place::ending:
        break;
    }
    return true;
}

bool RouteText::follows(std::string_view source, std::size_t at, const Word& word) {
    const auto holds = [&](std::string_view tail) {
        auto rest = source.substr(at);
        for (const char c : tail) {
            skip_blanks(rest);
            // `'/*'` is a path: a comment is skipped only where `c` is not.
            while (!rest.starts_with(c)) {
                if (skip_continuation(rest)) { // `@app.get \` and `('/x')` on the next line
                    skip_blanks(rest);
                    continue;
                }
                const auto comment = skip_comment(rest);
                if (comment == Comment::too_long) {
                    return true; // what follows it is not read: the file may hold one
                }
                if (comment == Comment::none) {
                    break;
                }
                skip_blanks(rest);
            }
            // `router?.get`, `$r?->get`: a member reached null-safe is that member.
            if (c != '?' && rest.starts_with('?') && rest.substr(1).starts_with(c)) {
                rest.remove_prefix(1);
            }
            if (!rest.starts_with(c)) {
                return false;
            }
            rest.remove_prefix(1);
        }
        return true;
    };
    return word.tails.empty() || std::ranges::any_of(word.tails, holds);
}

bool RouteText::found_in(std::string_view source) const {
    if (always_) {
        return true;
    }
    // Where the scan is in a decorator's chain, `@ app . get`: kept going
    // forwards, so a long chain is read once, not again from each of its words.
    enum class Chain : std::uint8_t { none, at, word, dot };
    auto chain = Chain::none;
    for (std::size_t at = 0; at < source.size();) {
        if (!word_char(source[at])) {
            const char c = source[at++];
            if (c == '@') {
                chain = Chain::at;
            } else if (c == '.') {
                chain = chain == Chain::word ? Chain::dot : Chain::none;
            } else if (c == '\\' && source.substr(at).starts_with('\n')) {
                ++at; // a line continued
            } else if (c == '\\' && source.substr(at).starts_with("\r\n")) {
                at += 2;
            } else if (c != ' ' && c != '\t' && c != '\f' && c != '\v') {
                chain = Chain::none;
            }
            continue;
        }
        const bool decorated = chain == Chain::dot;
        chain = chain == Chain::at || chain == Chain::dot ? Chain::word : Chain::none;
        const auto start = at;
        while (at < source.size() && word_char(source[at])) {
            ++at;
        }
        const auto& words = words_[static_cast<unsigned char>(source[at - 1])];
        if (words.empty()) {
            continue;
        }
        const auto word = source.substr(start, at - start);
        for (const auto& w : words) {
            const bool named = w.place == Place::ending ? word.ends_with(w.text) : word == w.text;
            if (named && stands(source, start, w, decorated) && follows(source, at, w)) {
                return true;
            }
        }
    }
    return false;
}

RouteSplit split_route_patterns(std::string_view query) {
    RouteSplit out;
    Scanner scanner(query);
    while (scanner.skip_trivia()) {
        const auto pattern = scanner.pattern();
        if (pattern.empty()) {
            return {.rest = std::string(query), .routes = {}, .text = {}};
        }
        // What only adds to a route finds none by itself.
        const auto of = read_pattern(pattern);
        if (of.other) { // run on every file: its other facts may be in any
            out.rest += pattern;
            out.rest += '\n';
            continue;
        }
        if (of.makes) {
            if (of.text) {
                out.text.need(*of.text);
            } else {
                out.text.need_all();
            }
        }
        auto& part = of.makes || of.adds ? out.routes : out.rest;
        part += pattern;
        part += '\n';
    }
    if (out.routes.empty()) {
        return {.rest = std::string(query), .routes = {}, .text = {}};
    }
    return out;
}

} // namespace ulsp::analysis::parse
