// Elixir's `defdelegate open(n), to: Shop.Till`: who calls it runs the function of that module that
// is called so and takes as many. One of the two renamed alone leaves a call of nothing, and no
// edge says so. With `as: :open` each has a name of its own.
#ifndef ULSP_ENGINE_SRC_INDEX_DELEGATES_HPP
#define ULSP_ENGINE_SRC_INDEX_DELEGATES_HPP

#include "engine/index/index_snapshot.hpp"
#include "engine/index/name_uses.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::indexer {

/// What a delegate says of the function that it calls: `Shop.Till` and `:open` of `defdelegate
/// low(n), to: Shop.Till, as: :open`. Both are empty of the text of another definition, and `as` of
/// one that does not say it.
struct Delegated {
    std::string_view to;
    std::string_view as;
};

Delegated delegated(std::string_view definition);

class Delegates {
public:
    /// Both must outlive it.
    Delegates(const IndexSnapshot& snap, const NameScan& scan) : snap_(snap), scan_(scan) {}

    /// The functions that `node` hands its calls on to by its own name, and those that do so to it.
    std::vector<QueryEdge> of(std::uint32_t node) const;

    /// The module that `node` hands them on to, by its whole name, where the index has no such
    /// function of it; "" for any other.
    std::string outside(std::uint32_t node) const;

private:
    using Row = analysis::index::Row;

    /// The whole name of what stands behind the `to:` of a delegate; nothing of another function,
    /// nor of one that says `as:`.
    std::optional<std::string> to(Row row) const;
    /// The functions of module `module` that are called as the delegate `row` is and take what that
    /// passes: `open(n, m \\ 1)` is `open/1` too.
    std::vector<Row> taking(Row row, Row module) const;
    std::vector<Row> targets(Row row) const;

    const IndexSnapshot& snap_;
    const NameScan& scan_;
};

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_SRC_INDEX_DELEGATES_HPP
