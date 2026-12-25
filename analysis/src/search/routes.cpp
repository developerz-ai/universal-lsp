// A route asked for as whoever calls it writes it: `POST /queues/mail/pause` is the server's
// `POST /queues/:name/pause`. The server may be mounted below a prefix the caller has and the
// route has not, or the other way round.
#include "analysis/graph/vocabulary.hpp"
#include "analysis/search/symbol_search.hpp"

#include <algorithm>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace ulsp::analysis::search {
namespace {

using Segments = std::vector<std::string_view>;

Segments segments(std::string_view path) {
    Segments out;
    while (!path.empty()) {
        const auto slash = std::min(path.find('/'), path.size());
        if (slash != 0) {
            out.push_back(path.substr(0, slash));
        }
        path.remove_prefix(std::min(slash + 1, path.size()));
    }
    return out;
}

/// `:id`, `{id}`, `<int:id>`, `[id]`, `*`: any segment.
bool parameter(std::string_view segment) {
    return std::string_view(":{<[*").find(segment.front()) != std::string_view::npos;
}

/// How many segments are alike, a word or a parameter in both, where the two are one path segment
/// by segment, and in half of them by what they say.
std::optional<std::size_t> alike(std::span<const std::string_view> a,
                                 std::span<const std::string_view> b) {
    std::size_t said = 0;
    std::size_t parameters = 0;
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (parameter(a[i]) && parameter(b[i])) {
            ++parameters;
        } else if (a[i] == b[i]) {
            ++said;
        } else if (!parameter(a[i]) && !parameter(b[i])) {
            return std::nullopt;
        }
    }
    return said * 2 >= a.size() ? std::optional(said + parameters) : std::nullopt;
}

/// How much of a route's path is the one asked for, the best last.
enum class Fit : std::uint8_t { none, within, end, whole };

/// How a route's methods, `GET`, `PUT|PATCH` or `ANY`, have the one asked for, the best last.
enum class Serves : std::uint8_t { no, any, named };

/// How well a route is the one asked for; the first that differs decides.
struct Closeness {
    Fit fit = Fit::none;
    Serves serves = Serves::no;
    std::size_t alike = 0; // `/users/new` is that route before it is `/users/:id`

    auto operator<=>(const Closeness&) const = default;
};

Closeness fit(std::span<const std::string_view> asked, std::span<const std::string_view> route) {
    const auto as = [](Fit how, std::optional<std::size_t> segments) {
        return segments ? Closeness{.fit = how, .alike = *segments} : Closeness{};
    };
    if (asked.size() == route.size()) {
        return as(Fit::whole, alike(asked, route));
    }
    if (asked.empty()) { // `/` ends nothing but itself
        return {};
    }
    if (asked.size() > route.size()) { // below a prefix, and not `/pause` of all that ends so
        return route.size() * 2 > asked.size()
                   ? as(Fit::end, alike(asked.last(route.size()), route))
                   : Closeness{};
    }
    if (const auto end = alike(asked, route.last(asked.size()))) {
        return as(Fit::end, end);
    }
    for (std::size_t at = 0; at + asked.size() < route.size(); ++at) {
        if (const auto within = alike(asked, route.subspan(at, asked.size()))) {
            return as(Fit::within, within);
        }
    }
    return {};
}

Serves serves(std::string_view methods, std::string_view asked) {
    if (asked.empty()) {
        return Serves::no;
    }
    if (methods == asked) {
        return Serves::named;
    }
    for (std::size_t at = 0; at < methods.size();) {
        const auto end = std::min(methods.find('|', at), methods.size());
        if (methods.substr(at, end - at) == asked) {
            return Serves::named;
        }
        at = end + 1;
    }
    return methods == "ANY" ? Serves::any : Serves::no;
}

/// `path` is written as a file's: `src/config.ts`, not `/feed.xml/:id` or `queues/pause`.
bool of_a_file(std::string_view path) {
    return !path.starts_with('/') && path.substr(path.rfind('/') + 1).find('.') != path.npos;
}

} // namespace

std::vector<SymbolSearch::Joined> SymbolSearch::routes(const ParsedQuery& query,
                                                       const RankedLower& lower) const {
    const auto asked = segments(query.path);
    const bool rooted = query.path.starts_with('/');
    // `/` alone is a route after a method, `GET /`; in a sentence it is `read / write`.
    if ((asked.empty() && query.method.empty()) || (asked.size() == 1 && !rooted) ||
        of_a_file(query.path)) {
        return {};
    }
    Closeness best;
    std::vector<index::Row> rows;
    for (index::Row r = 0; r < table_.size(); ++r) {
        if (table_.kind[r] != graph::NodeKind::route || !table_.live(r)) {
            continue;
        }
        const auto name = table_.name(r); // `GET /queues`
        const auto space = std::min(name.find(' '), name.size());
        const auto path = segments(name.substr(std::min(space + 1, name.size())));
        Closeness found = fit(asked, path);
        found.serves = serves(name.substr(0, space), query.method);
        if (found.fit == Fit::none || found < best) {
            continue;
        }
        if (found > best) {
            rows.clear();
            best = found;
        }
        rows.push_back(r);
    }
    best_first(query, rows, lower);
    std::vector<Joined> out;
    out.reserve(rows.size());
    for (const auto r : rows) {
        out.push_back({r, best.fit == Fit::whole || query.names.empty()});
    }
    return out;
}

} // namespace ulsp::analysis::search
