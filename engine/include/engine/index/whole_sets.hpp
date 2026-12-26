// A reference that can mean N definitions has an edge to each, and none of the N is certain
// (ADR 0010). Asked about all N together it is no guess: whichever it means is one of them. The
// callers of an overloaded method and of a C++ `const` twin are such, and those of a function
// whose clauses are a definition each (Elixir, Erlang, Haskell).
//
// It holds of a reference proven to mean one of its candidates (graph::means_one_of) alone:
// `x.size()` of an `x` whose type nobody knows may mean the `size` of a library.
//
// A use that is proven so is given as its certain kind, with `candidates` still N: that is how
// an answer knows to say why.
#ifndef ULSP_ENGINE_INDEX_WHOLE_SETS_HPP
#define ULSP_ENGINE_INDEX_WHOLE_SETS_HPP

#include "engine/index/index_snapshot.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <span>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace ulsp::indexer {

/// The certain edges of a walk that a set proves (above) for as long as the set grows: it is
/// everything the walk has reached.
class WholeSets {
public:
    /// `holds(node)`: the walk has reached it. `snap` must outlive this.
    WholeSets(const IndexSnapshot& snap, std::function<bool(std::uint32_t)> holds)
        : snap_(snap), holds_(std::move(holds)) {}

    /// `uses`, what uses `node` (UsesWalk), which the walk is at: those the set proves become
    /// certain, and those of nodes before it that waited for this one are added.
    void settle(std::uint32_t node, std::vector<QueryEdge>& uses);

private:
    /// What the references of `user` to one name can mean, that have as many candidates each.
    /// Which of them has which the edges do not tell, so the set has to hold them all.
    struct Meant {
        std::uint32_t user = 0;
        std::uint16_t candidates = 0;
        std::vector<analysis::graph::EdgeKind> kinds; // certain ones, of its edges
        std::vector<std::uint32_t> targets;
    };

    void read(std::uint32_t user);
    /// Adds to `proven` what `meant` proves, or lets it wait for a target that is not reached.
    void ask(std::size_t meant, std::vector<QueryEdge>& proven);

    const IndexSnapshot& snap_;
    std::function<bool(std::uint32_t)> holds_;
    std::vector<Meant> meant_;
    std::unordered_set<std::uint32_t> read_;                              // users
    std::unordered_map<std::uint32_t, std::vector<std::size_t>> waiting_; // by the target missing
};

/// `uses`, those of one of `nodes` or of each: what they prove together is certain.
void settle_together(const IndexSnapshot& snap, std::span<const std::uint32_t> nodes,
                     std::vector<QueryEdge>& uses);

/// Those of `nodes` that have no use proven by all of them together, and of a symbol with several
/// places (by_symbol) all or none. For a claim about each that nothing uses it, in an answer
/// about them all.
std::vector<std::uint32_t> unproven_together(const IndexSnapshot& snap,
                                             std::span<const std::uint32_t> nodes);

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_INDEX_WHOLE_SETS_HPP
