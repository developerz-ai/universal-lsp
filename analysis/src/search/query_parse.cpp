#include "analysis/search/query_parse.hpp"

#include "cpp_query_name.hpp"

#include <algorithm>
#include <array>
#include <span>

namespace ulsp::analysis::search {
namespace {

bool lower(char c) {
    return c >= 'a' && c <= 'z';
}

bool upper(char c) {
    return c >= 'A' && c <= 'Z';
}

bool digit(char c) {
    return c >= '0' && c <= '9';
}

bool alnum(char c) {
    return lower(c) || upper(c) || digit(c);
}

char to_lower(char c) {
    return upper(c) ? static_cast<char>(c - 'A' + 'a') : c;
}

// Words a question is made of that never name code.
constexpr std::array kStopwords{
    std::string_view{"a"},       std::string_view{"an"},     std::string_view{"and"},
    std::string_view{"are"},     std::string_view{"be"},     std::string_view{"by"},
    std::string_view{"can"},     std::string_view{"do"},     std::string_view{"does"},
    std::string_view{"find"},    std::string_view{"for"},    std::string_view{"from"},
    std::string_view{"how"},     std::string_view{"i"},      std::string_view{"in"},
    std::string_view{"is"},      std::string_view{"it"},     std::string_view{"me"},
    std::string_view{"of"},      std::string_view{"on"},     std::string_view{"or"},
    std::string_view{"show"},    std::string_view{"that"},   std::string_view{"the"},
    std::string_view{"this"},    std::string_view{"to"},     std::string_view{"what"},
    std::string_view{"when"},    std::string_view{"where"},  std::string_view{"which"},
    std::string_view{"who"},     std::string_view{"why"},    std::string_view{"with"},
    std::string_view{"we"},      std::string_view{"code"},   std::string_view{"there"},
    std::string_view{"thing"},   std::string_view{"happen"}, std::string_view{"implemented"},
    std::string_view{"happens"}, std::string_view{"things"}, std::string_view{"at"},
    std::string_view{"as"},      std::string_view{"if"},     std::string_view{"into"},
    std::string_view{"while"},   std::string_view{"they"},   std::string_view{"them"},
    std::string_view{"their"},   std::string_view{"its"},    std::string_view{"then"},
    std::string_view{"than"},    std::string_view{"was"},    std::string_view{"has"},
    std::string_view{"have"},    std::string_view{"our"},    std::string_view{"you"},
    std::string_view{"your"},    std::string_view{"some"},   std::string_view{"another"},
};

bool stopword(std::string_view w) {
    return std::ranges::find(kStopwords, w) != kStopwords.end();
}

bool has_extension(std::string_view token) {
    const auto dot = token.rfind('.');
    if (dot == std::string_view::npos || dot + 1 >= token.size()) {
        return false;
    }
    const auto ext = token.substr(dot + 1);
    constexpr std::array kExt{
        std::string_view{"ts"},     std::string_view{"tsx"},  std::string_view{"js"},
        std::string_view{"jsx"},    std::string_view{"py"},   std::string_view{"rb"},
        std::string_view{"rs"},     std::string_view{"go"},   std::string_view{"java"},
        std::string_view{"kt"},     std::string_view{"c"},    std::string_view{"h"},
        std::string_view{"cc"},     std::string_view{"cpp"},  std::string_view{"hpp"},
        std::string_view{"lua"},    std::string_view{"md"},   std::string_view{"json"},
        std::string_view{"yaml"},   std::string_view{"yml"},  std::string_view{"toml"},
        std::string_view{"php"},    std::string_view{"cs"},   std::string_view{"swift"},
        std::string_view{"scala"},  std::string_view{"sh"},   std::string_view{"sql"},
        std::string_view{"ex"},     std::string_view{"dart"}, std::string_view{"vue"},
        std::string_view{"svelte"}, std::string_view{"mjs"},  std::string_view{"cjs"},
        std::string_view{"html"},   std::string_view{"css"},  std::string_view{"proto"}};
    return std::ranges::find(kExt, ext) != kExt.end();
}

/// `function` of `which function opens it`: what is looked for, not what it is about.
bool kind_asked_for(std::string_view before, std::string_view word) {
    constexpr std::array<std::string_view, 11> kinds{"function", "method", "class",   "struct",
                                                     "type",     "file",   "module",  "interface",
                                                     "constant", "field",  "variable"};
    return (before == "which" || before == "what") && std::ranges::find(kinds, word) != kinds.end();
}

/// `POST`, and as a route's name has it: `PUT|PATCH`, `ANY`.
bool http_method(std::string_view token) {
    constexpr std::array<std::string_view, 10> methods{
        "GET", "POST", "PUT", "PATCH", "DELETE", "HEAD", "OPTIONS", "TRACE", "CONNECT", "ANY"};
    const auto end = std::min(token.find('|'), token.size());
    return std::ranges::find(methods, token.substr(0, end)) != methods.end() &&
           (end == token.size() || http_method(token.substr(end + 1)));
}

/// `(Node` and `Workers)` of a remark in brackets, without them; `run()` and Go's
/// `(*Store).Get` are written so.
std::string_view without_brackets(std::string_view token) {
    while (token.size() > 1 && token.front() == '(' && token[1] != '*') {
        token.remove_prefix(1);
    }
    while (token.ends_with(')') &&
           std::ranges::count(token, ')') > std::ranges::count(token, '(')) {
        token.remove_suffix(1);
    }
    return token;
}

void add_terms(std::string_view text, std::vector<std::string>& terms) {
    for (const auto& w : split_identifier(text)) {
        if (!stopword(w)) {
            terms.push_back(stem(w));
        }
    }
}

// A qualified token: `App.run`, `Store::get`, `App\User`, `Foo#bar`, `a->b`.
void add_qualified(std::string_view token, ParsedQuery& q) {
    std::string norm;
    for (std::size_t i = 0; i < token.size(); ++i) {
        const char c = token[i];
        const bool arrow = c == '-' && i + 1 < token.size() && token[i + 1] == '>';
        if (c == ':' || c == '#' || c == '\\' || arrow) {
            if (!norm.empty() && norm.back() != '.') {
                norm += '.';
            }
            if (arrow) {
                ++i;
            }
        } else if (c == '.') {
            if (!norm.empty() && norm.back() != '.') {
                norm += '.';
            }
        } else if (c != '(' && c != ')') {
            norm += c;
        }
    }
    while (!norm.empty() && norm.back() == '.') {
        norm.pop_back();
    }
    if (norm.empty()) {
        return;
    }
    if (norm.find('.') != std::string::npos) {
        q.qualified.push_back(norm);
    }
    q.names.push_back(norm.substr(norm.rfind('.') + 1));
}

/// The names `runs`, words that stand beside each other, spell when joined; `spoken`: every
/// word of a query that has nothing but words, stopwords too (`is hidden`).
std::vector<ParsedQuery::Joined> joined_names(const std::vector<std::vector<std::string>>& runs,
                                              const std::vector<std::string>& spoken) {
    constexpr std::size_t most_words = 5; // of one name
    constexpr std::size_t longest_run = 12;
    std::vector<ParsedQuery::Joined> out;
    const auto add = [&out](std::span<const std::string> words, bool whole) {
        std::string name;
        for (const auto& word : words) {
            name += word;
        }
        if (std::ranges::find(out, name, &ParsedQuery::Joined::name) == out.end()) {
            out.push_back({std::move(name), whole});
        }
    };
    if (spoken.size() >= 2 && spoken.size() <= most_words) {
        add(spoken, true);
    }
    for (std::size_t size = most_words; size >= 2; --size) {
        for (const auto& run : runs) {
            const auto words = std::span(run).first(std::min(run.size(), longest_run));
            for (std::size_t at = 0; at + size <= words.size(); ++at) {
                add(words.subspan(at, size), runs.size() == 1 && size == run.size());
            }
        }
    }
    return out;
}

} // namespace

std::optional<CppSpecialName> cpp_special_name(std::string_view text) {
    auto name = text;
    std::string_view file;
    const auto colon = text.find_first_of(": \t\r\n,?\"`'()[]{}!");
    if (colon != text.npos && text[colon] == ':') {
        const auto prefix = text.substr(0, colon);
        if (prefix.substr(prefix.rfind('/') + 1).find('.') != prefix.npos) {
            file = prefix;
            name.remove_prefix(colon + 1);
        }
    }
    const auto start = name.starts_with("::") ? 2U : 0U;
    auto leaf = name.substr(start);
    for (auto word = cpp_query::cpp_word(leaf);
         !word.empty() && leaf.substr(word.size()).starts_with("::");
         word = cpp_query::cpp_word(leaf)) {
        leaf.remove_prefix(word.size() + 2);
    }
    const auto end = cpp_query::special_leaf_end(leaf);
    if (end == 0 || !cpp_query::special_boundary(leaf.substr(end))) {
        return std::nullopt;
    }
    const auto offset = name.size() - leaf.size();
    const auto owner =
        offset == start ? std::string_view{} : name.substr(start, offset - start - 2);
    return CppSpecialName{text.substr(0, text.size() - leaf.size() + end), file, owner,
                          leaf.substr(0, end)};
}

std::vector<std::string> split_identifier(std::string_view s) {
    std::vector<std::string> out;
    std::string cur;
    auto flush = [&] {
        if (!cur.empty()) {
            out.push_back(std::move(cur));
            cur.clear();
        }
    };
    for (std::size_t i = 0; i < s.size(); ++i) {
        const char c = s[i];
        if (!alnum(c)) {
            flush();
            continue;
        }
        if (!cur.empty()) {
            const char prev = s[i - 1];
            const bool camel = upper(c) && lower(prev);
            const bool acronym_end = upper(c) && upper(prev) && i + 1 < s.size() && lower(s[i + 1]);
            const bool digits = digit(c) != digit(prev);
            if (camel || acronym_end || digits) {
                flush();
            }
        }
        cur += to_lower(c);
    }
    flush();
    return out;
}

std::string stem(std::string_view w) {
    std::string s(w);
    for (const std::string_view suffix : {"ing", "ed", "es", "s"}) {
        if (s.size() > suffix.size() + 2 && s.ends_with(suffix) && !s.ends_with("ss")) {
            s.resize(s.size() - suffix.size());
            break;
        }
    }
    // handle/handled, parse/parses, entry/entries meet in one form.
    if (s.size() > 3 && s.back() == 'e') {
        s.pop_back();
    }
    if (s.size() > 3 && s.back() == 'y') {
        s.back() = 'i';
    }
    return s;
}

std::string normalize(std::string_view identifier) {
    std::string out;
    out.reserve(identifier.size());
    for (const char c : identifier) {
        if (alnum(c)) {
            out += to_lower(c);
        }
    }
    return out;
}

ParsedQuery parse_query(std::string_view query) {
    ParsedQuery q;
    std::vector<std::string_view> tokens;
    std::size_t i = 0;
    while (i < query.size()) {
        while (i < query.size() &&
               (query[i] == ' ' || query[i] == '\t' || query[i] == '\n' || query[i] == ',' ||
                query[i] == '?' || query[i] == '"' || query[i] == '`' || query[i] == '\'')) {
            ++i;
        }
        const auto start = i;
        const auto candidate = query.substr(start);
        if (const auto special = cpp_special_name(candidate)) {
            i += special->spelling.size();
            tokens.push_back(special->spelling);
            continue;
        }
        while (i < query.size() && query[i] != ' ' && query[i] != '\t' && query[i] != '\n' &&
               query[i] != ',' && query[i] != '?' && query[i] != '"' && query[i] != '`' &&
               query[i] != '\'') {
            ++i;
        }
        if (i > start) {
            tokens.push_back(query.substr(start, i - start));
        }
    }
    // `find`, `has then`: too short for a question, so they are what is looked for.
    const bool names_only =
        tokens.size() < 3 && std::ranges::all_of(tokens, [](std::string_view token) {
            return stopword(normalize(token));
        });
    // `empty?`, `save!`: one word is a name, and the mark is part of it. After others it ends
    // the sentence.
    const bool one_word = tokens.size() == 1;
    if (one_word) {
        auto& token = tokens.front();
        const auto after = static_cast<std::size_t>(token.data() - query.data()) + token.size();
        if (token.back() != '.' && !cpp_special_name(token) &&
            query.substr(after).starts_with('?')) {
            token = query.substr(after - token.size(), token.size() + 1);
        }
    }
    std::size_t plain_words = 0;
    std::vector<std::vector<std::string>> runs(1);
    std::vector<std::string> spoken;
    bool words_only = true;
    for (std::size_t at = 0; at < tokens.size(); ++at) {
        auto token = tokens[at];
        if (http_method(token) && at + 1 < tokens.size() && tokens[at + 1].starts_with('/')) {
            q.method = std::string(token);
            continue;
        }
        while (!token.empty() && (token.back() == '.' || (token.back() == '!' && !one_word &&
                                                          !cpp_special_name(token).has_value()))) {
            token.remove_suffix(1);
        }
        token = without_brackets(token);
        if (token.empty()) {
            continue;
        }
        if (const auto special = cpp_special_name(token); special && special->spelling == token) {
            words_only = false;
            runs.emplace_back();
            q.names.emplace_back(special->leaf);
            if (!special->file.empty()) {
                q.path = special->file;
                token.remove_prefix(special->file.size() + 1);
            }
            if (token != special->leaf) {
                q.qualified.emplace_back(token);
            }
            add_terms(special->spelling, q.terms);
            continue;
        }
        // `path/file.ts:Class.method` or `file.ts:42`.
        if (const auto colon = token.find(':');
            colon != std::string_view::npos && has_extension(token.substr(0, colon))) {
            q.path = std::string(token.substr(0, colon));
            words_only = false;
            add_terms(q.path, q.terms);
            token.remove_prefix(colon + 1);
            if (token.empty() || std::ranges::all_of(token, digit)) {
                continue;
            }
        }
        if (token.find('/') != std::string_view::npos || has_extension(token)) {
            q.path = std::string(token);
            words_only = false;
            runs.emplace_back();
            add_terms(token, q.terms);
            continue;
        }
        const bool code_shaped = token.find_first_of(".:#_()>\\") != std::string_view::npos ||
                                 std::ranges::any_of(token.substr(1), upper) ||
                                 std::ranges::any_of(token, digit);
        const std::string low = normalize(token);
        if (!code_shaped) {
            spoken.push_back(low);
        }
        const bool kind =
            at != 0 && at + 1 < tokens.size() && kind_asked_for(normalize(tokens[at - 1]), low);
        if (!code_shaped && !names_only && (stopword(low) || kind)) {
            ++plain_words;
            runs.emplace_back();
            continue;
        }
        if (code_shaped) {
            words_only = false;
            runs.emplace_back();
            add_qualified(token, q);
        } else {
            ++plain_words;
            runs.back().push_back(low);
            q.names.emplace_back(token);
            q.words.emplace_back(token);
        }
        add_terms(token, q.terms);
    }
    std::erase_if(runs, [](const auto& run) { return run.empty(); });
    q.joined = joined_names(runs, words_only ? spoken : std::vector<std::string>{});
    q.tests =
        std::ranges::any_of(q.terms, [](const auto& term) { return term.starts_with("test"); });
    q.question = plain_words >= 3 || (!one_word && query.find('?') != std::string_view::npos);
    return q;
}

} // namespace ulsp::analysis::search
