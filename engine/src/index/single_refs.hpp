// What the resolver proved of a single reference, to who asks about one symbol. An edge is of a
// scope and a symbol, and says for itself what a reference means where all of the name in that
// scope mean the same; where they do not the index keeps it of each (ResolvedTables::proven_refs).
#ifndef ULSP_ENGINE_SRC_INDEX_SINGLE_REFS_HPP
#define ULSP_ENGINE_SRC_INDEX_SINGLE_REFS_HPP

#include "analysis/support/strings.hpp"
#include "engine/index/index_snapshot.hpp"

#include <cstdint>
#include <functional>
#include <map>
#include <span>
#include <string_view>
#include <vector>

namespace ulsp::indexer {

/// The rows kept of reference `ref` of source file `file`: none where the edges of its scope say
/// what it means, one of no node where nothing is proven of it.
std::span<const ProvenRef> proven_ref(const IndexSnapshot& snap, std::uint32_t file,
                                      std::uint32_t ref);

enum class RefMeaning : std::uint8_t {
    of_edge, // what the edge of its scope says
    subject,
    one_of,  // one of several definitions, of which the subject is one
    open,    // nothing is proven, or a definition that may be of the subject
    another, // another symbol
};

class SingleRefs {
public:
    /// About the definition `node` and all that `ours` is true of. `snap` must outlive it.
    SingleRefs(const IndexSnapshot& snap, std::uint32_t node,
               std::function<bool(std::uint32_t node)> ours);

    RefMeaning of(std::uint32_t file, std::uint32_t ref) const;

private:
    using Row = analysis::index::Row;

    /// No part of the subject, no constructor of it and no case of a template. A name says none
    /// of it: two modules may each have a `Stats.attempts`.
    bool unrelated(std::uint32_t node) const;
    bool may_be_ours(Row row) const;

    const IndexSnapshot& snap_;
    Row own_ = analysis::index::SymbolTable::kNoRow;
    std::function<bool(std::uint32_t node)> ours_;
    /// By node: ten thousand uses in one function mean the same few.
    mutable analysis::FlatMap<std::uint32_t, bool> unrelated_;
};

/// Whether `called` is Ruby's setter by `name`: `total=`, which `till.total = 1` calls.
bool setter(std::string_view called, std::string_view name) noexcept;

/// What the references of `file` that write `name` are proven to mean, by node.
class ProvenOf {
public:
    ProvenOf(const IndexSnapshot& snap, std::uint32_t file, std::string_view name)
        : snap_(snap), file_(file), name_(name) {}

    /// Of reference `ref`, which stands in definition `scope`: one of these, by what the index
    /// keeps of it alone, and else by the edges of the scope. None: nothing is proven.
    const std::vector<std::uint32_t>& of(std::uint32_t ref, std::uint32_t scope);

private:
    std::vector<std::uint32_t> by_edges(std::uint32_t scope) const;

    const IndexSnapshot& snap_;
    std::uint32_t file_;
    std::string_view name_;
    std::map<std::uint32_t, std::vector<std::uint32_t>> by_scope_;
    std::vector<std::uint32_t> alone_;
};

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_SRC_INDEX_SINGLE_REFS_HPP
