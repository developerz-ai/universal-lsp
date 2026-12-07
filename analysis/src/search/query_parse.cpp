#include "analysis/search/query_parse.hpp"

#include <algorithm>
#include <array>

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
    std::string_view{"a"},     std::string_view{"an"},     std::string_view{"and"},
    std::string_view{"are"},   std::string_view{"be"},     std::string_view{"by"},
    std::string_view{"can"},   std::string_view{"do"},     std::string_view{"does"},
    std::string_view{"find"},  std::string_view{"for"},    std::string_view{"from"},
    std::string_view{"how"},   std::string_view{"i"},      std::string_view{"in"},
    std::string_view{"is"},    std::string_view{"it"},     std::string_view{"me"},
    std::string_view{"of"},    std::string_view{"on"},     std::string_view{"or"},
    std::string_view{"show"},  std::string_view{"that"},   std::string_view{"the"},
    std::string_view{"this"},  std::string_view{"to"},     std::string_view{"what"},
    std::string_view{"when"},  std::string_view{"where"},  std::string_view{"which"},
    std::string_view{"who"},   std::string_view{"why"},    std::string_view{"with"},
    std::string_view{"we"},    std::string_view{"code"},   std::string_view{"there"},
    std::string_view{"thing"}, std::string_view{"happen"}, std::string_view{"implemented"},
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
        std::string_view{"ts"},  std::string_view{"tsx"}, std::string_view{"js"},
        std::string_view{"jsx"}, std::string_view{"py"},  std::string_view{"rb"},
        std::string_view{"rs"},  std::string_view{"go"},  std::string_view{"java"},
        std::string_view{"kt"},  std::string_view{"c"},   std::string_view{"h"},
        std::string_view{"cc"},  std::string_view{"cpp"}, std::string_view{"hpp"},
        std::string_view{"lua"}, std::string_view{"md"},  std::string_view{"json"}};
    return std::ranges::find(kExt, ext) != kExt.end();
}

void add_terms(std::string_view text, std::vector<std::string>& terms) {
    for (const auto& w : split_identifier(text)) {
        if (!stopword(w)) {
            terms.push_back(stem(w));
        }
    }
}

// A qualified token: `App.run`, `Store::get`, `Foo#bar`, `a->b`.
void add_qualified(std::string_view token, ParsedQuery& q) {
    std::string norm;
    for (std::size_t i = 0; i < token.size(); ++i) {
        const char c = token[i];
        if (c == ':' || c == '#' || (c == '-' && i + 1 < token.size() && token[i + 1] == '>')) {
            if (!norm.empty() && norm.back() != '.') {
                norm += '.';
            }
            if (c == '-') {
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

} // namespace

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
        while (i < query.size() && query[i] != ' ' && query[i] != '\t' && query[i] != '\n' &&
               query[i] != ',' && query[i] != '?' && query[i] != '"' && query[i] != '`' &&
               query[i] != '\'') {
            ++i;
        }
        if (i > start) {
            tokens.push_back(query.substr(start, i - start));
        }
    }
    std::size_t plain_words = 0;
    for (auto token : tokens) {
        while (!token.empty() && (token.back() == '.' || token.back() == '!')) {
            token.remove_suffix(1);
        }
        if (token.empty()) {
            continue;
        }
        // `path/file.ts:Class.method` or `file.ts:42`.
        if (const auto colon = token.find(':');
            colon != std::string_view::npos && has_extension(token.substr(0, colon))) {
            q.path = std::string(token.substr(0, colon));
            add_terms(q.path, q.terms);
            token.remove_prefix(colon + 1);
            if (token.empty() || std::ranges::all_of(token, digit)) {
                continue;
            }
        }
        if (token.find('/') != std::string_view::npos || has_extension(token)) {
            q.path = std::string(token);
            add_terms(token, q.terms);
            continue;
        }
        const bool code_shaped = token.find_first_of(".:#_()>") != std::string_view::npos ||
                                 std::ranges::any_of(token.substr(1), upper) ||
                                 std::ranges::any_of(token, digit);
        const std::string low = normalize(token);
        if (!code_shaped && stopword(low)) {
            ++plain_words;
            continue;
        }
        if (code_shaped) {
            add_qualified(token, q);
        } else {
            ++plain_words;
            q.names.emplace_back(token);
        }
        add_terms(token, q.terms);
    }
    q.question = plain_words >= 3 || query.find('?') != std::string_view::npos;
    return q;
}

} // namespace ulsp::analysis::search
