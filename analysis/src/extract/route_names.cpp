// How routes are spelled: methods, joined paths, and the words and paths
// `resources` stands for.
#include "routes.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <optional>
#include <string>
#include <utility>

namespace ulsp::analysis::extract::detail {
namespace {

std::string upper(std::string_view word) {
    std::string out(word);
    std::ranges::transform(out, out.begin(),
                           [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
    return out;
}

struct Served {
    std::string_view action;
    std::string_view method;
    std::string_view below; // under the collection's path; `:id` is the member's
};

constexpr std::array kRails{
    Served{"index", "GET", ""},          Served{"create", "POST", ""},
    Served{"new", "GET", "/new"},        Served{"edit", "GET", "/:id/edit"},
    Served{"show", "GET", "/:id"},       Served{"update", "PATCH|PUT", "/:id"},
    Served{"destroy", "DELETE", "/:id"},
};
constexpr std::array kPhoenix{
    Served{"index", "GET", ""},         Served{"create", "POST", ""},
    Served{"new", "GET", "/new"},       Served{"edit", "GET", "/:id/edit"},
    Served{"show", "GET", "/:id"},      Served{"update", "PATCH|PUT", "/:id"},
    Served{"delete", "DELETE", "/:id"},
};
constexpr std::array kLaravel{
    Served{"index", "GET", ""},          Served{"store", "POST", ""},
    Served{"create", "GET", "/create"},  Served{"edit", "GET", "/:id/edit"},
    Served{"show", "GET", "/:id"},       Served{"update", "PUT|PATCH", "/:id"},
    Served{"destroy", "DELETE", "/:id"},
};

bool listed(std::span<const std::string> words, std::string_view word) {
    return std::ranges::find(words, word) != words.end();
}

} // namespace

std::string http_method(std::string_view word) {
    const auto first = word.find_first_not_of("\"'`:");
    if (first == std::string_view::npos) {
        return "ANY";
    }
    const auto last = word.find_last_not_of("\"'`");
    auto name = upper(word.substr(first, last - first + 1));
    for (const std::string_view before : {"HTTP", "MAP", "METHOD"}) {
        if (name.size() > before.size() && name.starts_with(before)) {
            name.erase(0, before.size());
            break;
        }
    }
    if (constexpr std::string_view after = "MAPPING"; name.ends_with(after)) {
        name.resize(name.size() - after.size());
    }
    if (name == "DEL") { // Koa
        return "DELETE";
    }
    for (const std::string_view known :
         {"GET", "POST", "PUT", "PATCH", "DELETE", "HEAD", "OPTIONS", "TRACE", "CONNECT"}) {
        if (name == known) {
            return name;
        }
    }
    return "ANY";
}

std::string join_paths(std::string_view before, std::string_view path) {
    if (path.starts_with('^')) {
        return std::string(path);
    }
    while (before.ends_with('/')) {
        before.remove_suffix(1);
    }
    if (path.empty() || path == "/") { // `before` alone, from the root
        if (before.empty()) {
            return "/";
        }
        return before.starts_with('^') || before.starts_with('/') ? std::string(before)
                                                                  : "/" + std::string(before);
    }
    std::string out(before);
    if (!out.empty() && !out.starts_with('/')) {
        out.insert(0, 1, '/');
    }
    if (!path.starts_with('/')) {
        out += '/';
    }
    out += path;
    return out;
}

namespace {

/// Rails' own irregular words, as they end a word (`salesperson`), and its words
/// of one form (active_support/inflections.rb).
constexpr std::array<std::pair<std::string_view, std::string_view>, 6> kIrregular{{
    {"person", "people"},
    {"man", "men"},
    {"child", "children"},
    {"sex", "sexes"},
    {"move", "moves"},
    {"zombie", "zombies"},
}};
constexpr std::array<std::string_view, 10> kUncountable{"equipment", "information", "rice", "money",
                                                        "species",   "series",      "fish", "sheep",
                                                        "jeans",     "police"};

/// `word` as Rails' tables change it, from one form to the other; nullopt when
/// they do not.
std::optional<std::string> inflected(std::string_view word, bool to_plural) {
    for (const auto none : kUncountable) {
        if (word == none || word.ends_with("_" + std::string(none))) {
            return std::string(word);
        }
    }
    for (const auto& [one, many] : kIrregular) {
        const auto from = to_plural ? one : many;
        if (word.ends_with(from)) {
            return std::string(word.substr(0, word.size() - from.size())) +
                   std::string(to_plural ? many : one);
        }
    }
    return std::nullopt;
}

} // namespace

/// `admin/user_profiles` as `Admin::UserProfiles`.
std::string class_path(std::string_view name) {
    std::string out;
    bool start = true;
    for (const char c : name) {
        if (c == '/') {
            out += "::";
            start = true;
        } else if (c == '_') {
            start = true;
        } else {
            out += start ? static_cast<char>(std::toupper(static_cast<unsigned char>(c))) : c;
            start = false;
        }
    }
    return out;
}

std::string plural(std::string_view word) {
    if (auto out = inflected(word, true)) {
        return std::move(*out);
    }
    std::string out(word);
    const auto ends = [&](std::string_view with) { return word.ends_with(with); };
    if (ends("s") && !ends("ss")) {
        return out; // already one
    }
    const bool vowel = word.size() > 1 && std::string_view("aeiou").find(word[word.size() - 2]) !=
                                              std::string_view::npos;
    if (ends("y") && !vowel) {
        out.back() = 'i';
        return out + "es";
    }
    return out + (ends("ss") || ends("x") || ends("ch") || ends("sh") ? "es" : "s");
}

std::string singular(std::string_view word) {
    if (auto out = inflected(word, false)) {
        return std::move(*out);
    }
    if (word.ends_with("ies") && word.size() > 4) {
        return std::string(word.substr(0, word.size() - 3)) + "y";
    }
    for (const std::string_view ending : {"sses", "xes", "ches", "shes"}) {
        if (word.ends_with(ending)) {
            return std::string(word.substr(0, word.size() - 2));
        }
    }
    if (word.ends_with('s') && !word.ends_with("ss") && !word.ends_with("us") && word.size() > 1) {
        word.remove_suffix(1);
    }
    return std::string(word);
}

std::vector<ServedPath> resource_routes(std::string_view convention, std::string_view path,
                                        std::optional<std::string_view> member,
                                        std::optional<std::span<const std::string>> only,
                                        std::span<const std::string> except) {
    const bool laravel = convention.starts_with("laravel");
    const bool api = convention == "laravel.api";
    const std::span<const Served> all = laravel                   ? std::span(kLaravel)
                                        : convention == "phoenix" ? std::span(kPhoenix)
                                                                  : std::span(kRails);
    // Laravel names the parameter after the resource: `photos/{photo}`.
    auto last = std::string(path.substr(path.rfind('/') + 1));
    std::ranges::replace(last, '-', '_');
    const auto id = member    ? std::string(*member)
                    : laravel ? "/{" + singular(last) + "}"
                              : std::string("/:id");
    std::vector<ServedPath> out;
    for (const auto& s : all) {
        if ((only && !listed(*only, s.action)) || listed(except, s.action) ||
            (api && (s.action == "create" || s.action == "edit"))) {
            continue;
        }
        // The member's part goes in the action's own, not in what is before it.
        std::string below(s.below);
        if (const auto at = below.find("/:id"); at != std::string::npos) {
            below.replace(at, 4, id);
        }
        out.push_back({.method = std::string(s.method),
                       .path = join_paths(path, below),
                       .controller = {},
                       .action = std::string(s.action),
                       .exact = false});
    }
    return out;
}

} // namespace ulsp::analysis::extract::detail
