#include "analysis/parse/route_patterns.hpp"

#include "pattern_scanner.hpp"

#include <algorithm>
#include <array>
#include <optional>

namespace ulsp::analysis::parse {
namespace {

constexpr auto kWordChars = [] {
    std::array<bool, 256> out{};
    for (const char c : std::string_view("abcdefghijklmnopqrstuvwxyz"
                                         "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_")) {
        out.at(static_cast<unsigned char>(c)) = true;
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

/// The value `pattern` sets for `route.text`, its escapes read.
std::optional<std::string> needed_text(std::string_view pattern) {
    constexpr std::string_view key = "#set! route.text \"";
    const auto at = pattern.find(key);
    if (at == std::string_view::npos) {
        return std::nullopt;
    }
    std::string out;
    for (auto i = at + key.size(); i < pattern.size() && pattern[i] != '"'; ++i) {
        i += pattern[i] == '\\' && i + 1 < pattern.size() ? 1U : 0U;
        out += pattern[i];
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

bool RouteText::stands(std::string_view source, std::size_t start, const Word& word) {
    const auto before = start == 0 ? '\0' : source[start - 1];
    switch (word.place) {
    case Place::after: { // `@ GET`, `#[ get(`: blanks may stand between
        const auto at = source.find_last_not_of(" \t\r\n", start == 0 ? 0 : start - 1);
        return start != 0 && at != std::string_view::npos && source[at] == word.before;
    }
    case Place::no_member:
        return before != '.';
    case Place::decorator: {
        auto at = start;
        while (at != 0 && (word_char(source[at - 1]) || source[at - 1] == '.')) {
            --at;
        }
        return before == '.' && at != 0 && source[at - 1] == '@';
    }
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
                const auto comment = skip_comment(rest);
                if (comment == Comment::too_long) {
                    return true; // what follows it is not read: the file may hold one
                }
                if (comment == Comment::none) {
                    break;
                }
                skip_blanks(rest);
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
    for (std::size_t at = 0; at < source.size();) {
        if (!word_char(source[at])) {
            ++at;
            continue;
        }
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
            if (named && stands(source, start, w) && follows(source, at, w)) {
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
        const bool makes = pattern.find("@definition.route") != std::string_view::npos ||
                           pattern.find("@route.rails") != std::string_view::npos;
        const bool of_route = makes || pattern.find("@route.") != std::string_view::npos;
        if (makes) {
            if (const auto text = needed_text(pattern)) {
                out.text.need(*text);
            } else {
                out.text.need_all();
            }
        }
        auto& part = of_route ? out.routes : out.rest;
        part += pattern;
        part += '\n';
    }
    if (out.routes.empty()) {
        return {.rest = std::string(query), .routes = {}, .text = {}};
    }
    return out;
}

} // namespace ulsp::analysis::parse
