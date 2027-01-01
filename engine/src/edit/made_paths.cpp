#include "edit/made_paths.hpp"

#include "edit/text_places.hpp"

#include <algorithm>

namespace ulsp::edit::detail {
namespace {

bool is_quote(char c) {
    return c == '"' || c == '\'' || c == '`';
}

/// What `language` puts between two strings to join them.
std::string_view joiner(std::string_view language) {
    return language == "lua" ? ".." : language == "php" ? "." : "+";
}

/// Whether something is put in at the start of `rest`, the rest of a string: `${name}`, `#{name}`,
/// `{name}`, `%s`, and `*` of a pattern.
bool opens(std::string_view rest, std::string_view language) {
    if (rest.starts_with('*')) {
        return true;
    }
    if (language == "python") {
        return rest.starts_with('{') || rest.starts_with("%s") || rest.starts_with("%(");
    }
    if (language == "ruby") {
        return rest.starts_with("#{") || rest.starts_with("%s");
    }
    if (language == "php") {
        return rest.starts_with("{$") || rest.starts_with("${") ||
               (rest.starts_with('$') && rest.size() > 1 && word_char(rest[1]));
    }
    return rest.starts_with("${");
}

/// The quote that ends the string which begins at `at`; `at`: none does, as of an apostrophe.
std::size_t end_of_string(std::string_view text, std::size_t at) {
    for (auto i = at + 1; i < text.size(); ++i) {
        if (text[i] == text[at]) {
            return i;
        }
        i += text[i] == '\\' ? 1U : 0U;
    }
    return at;
}

/// Where what is put in at the start of `rest` ends.
std::size_t closes(std::string_view rest) {
    if (rest.starts_with('*')) {
        return 1;
    }
    if (rest.starts_with("%s")) {
        return 2;
    }
    if (rest.starts_with('$') && !rest.starts_with("${")) {
        std::size_t end = 1;
        while (end < rest.size() && word_char(rest[end])) {
            ++end;
        }
        return end;
    }
    if (rest.starts_with("%(")) {
        const auto end = rest.find(")s");
        return end == std::string_view::npos ? end : end + 2;
    }
    constexpr std::string_view signs = "{}\"'`";
    std::size_t open = 0; // `${pick({name: key})}`
    for (auto at = rest.find_first_of(signs); at != std::string_view::npos;
         at = rest.find_first_of(signs, at + 1)) {
        if (is_quote(rest[at])) { // `${pick("}")}`
            at = end_of_string(rest, at);
            continue;
        }
        open = rest[at] == '{' ? open + 1 : open - 1;
        if (open == 0) {
            return at + 1;
        }
    }
    return std::string_view::npos;
}

} // namespace

std::optional<MadePath> next_made_path(std::string_view text, std::string_view language,
                                       std::size_t at) {
    const bool modules = language == "python" || language == "lua";
    const auto next = [&](std::size_t from) {
        return modules ? text.find_first_of("/.", from) : text.find('/', from);
    };
    for (at = next(at); at != std::string_view::npos && at + 1 < text.size(); at = next(at + 1)) {
        const auto rest = text.substr(at + 1);
        const bool joined = is_quote(rest.front());
        if (!joined && !opens(rest, language)) {
            continue;
        }
        auto begin = at;
        while (begin != 0 && path_char(text[begin - 1])) {
            --begin;
        }
        const bool from_start = begin != 0 && is_quote(text[begin - 1]);
        if (!from_start && (begin == 0 || text[begin - 1] != '}' || text[begin] != '/')) {
            continue;
        }
        MadePath out{begin, text.substr(begin, at + 1 - begin), text[at] == '.', {}};
        out.directory.remove_prefix(out.directory.starts_with('/') ? 1 : 0);
        if (out.directory.empty() ||
            (out.dotted && std::ranges::none_of(out.directory, word_char))) {
            continue; // `"/" + name`, `"." + ending`
        }
        if (joined) {
            const auto quote = rest.front();
            const auto then = rest.substr(1, 80);
            const auto blank = then.find_first_not_of(" \t\r\n");
            const bool begins_so = !from_start || text[begin - 1] == quote;
            if (blank == std::string_view::npos || !begins_so ||
                !(then.substr(blank).starts_with(joiner(language)) ||
                  (language == "python" && then[blank] == '%'))) {
                continue;
            }
            return out;
        }
        constexpr std::size_t longest = 400; // a bundle is one line
        auto line = rest.substr(0, longest);
        const auto close = closes(line); // what is put in may go over lines
        line = line.substr(0, line.find('\n', close));
        const auto end =
            close == std::string_view::npos ? close : line.find_first_of("\"'`", close);
        if (end == std::string_view::npos) {
            continue;
        }
        out.behind = line.substr(close, end - close);
        return out;
    }
    return std::nullopt;
}

} // namespace ulsp::edit::detail
