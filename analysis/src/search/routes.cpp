// A route asked for as whoever calls it writes it: `POST /queues/mail/pause` is the server's
// `POST /queues/:name/pause`. The server may be mounted below a prefix the caller has and the
// route has not, or the other way round.
#include "analysis/graph/vocabulary.hpp"
#include "analysis/search/symbol_search.hpp"

#include <algorithm>
#include <cstdint>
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

/// Segment by segment one path, and in half of them by what they say.
bool same(std::span<const std::string_view> a, std::span<const std::string_view> b) {
    std::size_t said = 0;
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (a[i] == b[i] && !parameter(a[i])) {
            ++said;
        } else if (!parameter(a[i]) && !parameter(b[i])) {
            return false;
        }
    }
    return said * 2 >= a.size();
}

/// How much of a route's path is the one asked for, the best last.
enum class Fit : std::uint8_t { none, within, end, whole };

Fit fit(std::span<const std::string_view> asked, std::span<const std::string_view> route) {
    if (asked.size() == route.size()) {
        return same(asked, route) ? Fit::whole : Fit::none;
    }
    if (asked.size() > route.size()) { // below a prefix, and not `/pause` of all that ends so
        return route.size() * 2 > asked.size() && same(asked.last(route.size()), route) ? Fit::end
                                                                                        : Fit::none;
    }
    if (same(asked, route.last(asked.size()))) {
        return Fit::end;
    }
    for (std::size_t at = 0; at + asked.size() < route.size(); ++at) {
        if (same(asked, route.subspan(at, asked.size()))) {
            return Fit::within;
        }
    }
    return Fit::none;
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
    if (asked.empty() || (asked.size() == 1 && !rooted) || of_a_file(query.path)) {
        return {};
    }
    Fit best = Fit::none;
    bool by_method = false; // the best are of the method asked for
    std::vector<index::Row> rows;
    for (index::Row r = 0; r < table_.size(); ++r) {
        if (table_.kind[r] != graph::NodeKind::route || !table_.live(r)) {
            continue;
        }
        const auto name = table_.name(r); // `GET /queues`
        const auto space = std::min(name.find(' '), name.size());
        const auto path = segments(name.substr(std::min(space + 1, name.size())));
        const Fit found = fit(asked, path);
        const bool method = name.substr(0, space) == query.method;
        if (found == Fit::none || std::pair(found, method) < std::pair(best, by_method)) {
            continue;
        }
        if (std::pair(found, method) > std::pair(best, by_method)) {
            rows.clear();
            best = found;
            by_method = method;
        }
        rows.push_back(r);
    }
    best_first(query, rows, lower);
    std::vector<Joined> out;
    for (const auto r : rows) {
        out.push_back({r, best == Fit::whole || query.names.empty()});
    }
    return out;
}

} // namespace ulsp::analysis::search
