// What the resolver proved of a single reference, to who asks about one symbol. An edge is of a
// scope and a symbol, and says for itself what a reference means where all of the name in that
// scope mean the same; where they do not the index keeps it of each (ResolvedTables::proven_refs).
#ifndef ULSP_ENGINE_SRC_INDEX_SINGLE_REFS_HPP
#define ULSP_ENGINE_SRC_INDEX_SINGLE_REFS_HPP

#include "engine/index/index_snapshot.hpp"

#include <cstdint>
#include <functional>
#include <span>
#include <string_view>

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
    /// No part of the subject by its full name, no constructor of it and no case of a template.
    bool unrelated(std::uint32_t node) const;

    const IndexSnapshot& snap_;
    std::string_view qualified_;
    std::function<bool(std::uint32_t node)> ours_;
};

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_SRC_INDEX_SINGLE_REFS_HPP
