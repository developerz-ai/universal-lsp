// What a name that names nothing was probably meant to be.
#include "analysis/index/beside_code.hpp"
#include "analysis/search/query_parse.hpp"
#include "engine/core/nearest.hpp"
#include "engine/index/queries.hpp"

#include <algorithm>
#include <map>
#include <ranges>
#include <tuple>

namespace ulsp::indexer {
namespace {

namespace symbol_flags = analysis::index::symbol_flags;

/// How many slips a name of this many letters and digits is forgiven. One of two letters is
/// a slip away from every other.
std::size_t forgiven(std::size_t length) {
    return length < 3 ? 0 : length < 6 ? 1 : 2;
}

/// `Stroe.opne`: the name, and what it is said to be in.
struct Spelled {
    std::string name;
    std::string holder;
};

Spelled spelled(std::string_view spec) {
    constexpr std::string_view separators = ".:#\\/";
    const auto last = [&](std::string_view text) {
        const auto end = text.find_last_not_of(separators);
        text = text.substr(0, end == std::string_view::npos ? 0 : end + 1);
        const auto at = text.find_last_of(separators);
        return at == std::string_view::npos ? text : text.substr(at + 1);
    };
    const auto name = last(spec);
    const auto before = spec.substr(0, static_cast<std::size_t>(name.data() - spec.data()));
    return {analysis::search::normalize(name), analysis::search::normalize(last(before))};
}

/// The nearest symbols so far, the best one of each qualified name.
class Nearest {
public:
    explicit Nearest(const IndexSnapshot& snap) : snap_(snap) {}

    void look_for(const Spelled& asked) {
        const auto& t = snap_.symbols();
        snap_.near_names(asked.name, forgiven(asked.name.size()), [&](Row row, std::size_t edits) {
            if (!asked.holder.empty()) {
                const Row in = t.parent[row];
                const auto holder = in == analysis::index::SymbolTable::kNoRow
                                        ? std::string()
                                        : analysis::search::normalize(t.name(in));
                edits += core::edit_distance(asked.holder, holder);
            }
            const bool aside =
                (t.flags[row] & (symbol_flags::test | symbol_flags::vendored)) != 0 ||
                analysis::index::beside_code(t, row);
            const Rank rank{edits, aside, -t.pr_score[row], row};
            const auto [it, added] = best_.try_emplace(t.qualified_name(row), rank);
            if (!added) {
                it->second = std::min(it->second, rank);
            }
        });
    }

    std::vector<Row> first(std::size_t limit) const {
        std::vector<Rank> all;
        all.reserve(best_.size());
        for (const auto& [name, rank] : best_) {
            all.push_back(rank);
        }
        std::ranges::sort(all);
        std::vector<Row> out;
        for (const auto& rank : all | std::views::take(limit)) {
            out.push_back(std::get<Row>(rank));
        }
        return out;
    }

    bool empty() const noexcept { return best_.empty(); }

private:
    using Rank = std::tuple<std::size_t, bool, float, Row>;

    const IndexSnapshot& snap_;
    std::map<std::string_view, Rank> best_;
};

} // namespace

std::vector<Row> nearest_symbols(const IndexSnapshot& snap, std::string_view spec,
                                 std::size_t limit) {
    if (spec.starts_with('#')) {
        return {}; // a handle is no spelling of anything
    }
    Nearest nearest(snap);
    nearest.look_for(spelled(spec));
    if (nearest.empty() && spec.find(' ') != std::string_view::npos) {
        // Several names: those nothing here has. More of them are prose.
        constexpr std::size_t names = 8;
        const auto& search = snap.search();
        for (const auto& word : search.unknown(search.read(spec)).words | std::views::take(names)) {
            nearest.look_for(spelled(word));
        }
    }
    if (!nearest.empty()) {
        return nearest.first(limit);
    }
    std::vector<Row> out;
    for (const auto& hit : search(snap, spec, limit)) {
        out.push_back(hit.row);
    }
    return out;
}

} // namespace ulsp::indexer
