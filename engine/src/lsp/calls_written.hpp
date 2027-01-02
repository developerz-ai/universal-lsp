// Where the index has a call written: what a call of a node runs, by which names, and the places of
// them in the text that was indexed. Both ends of a call ask it (calls.cpp, callees.cpp).
#ifndef ULSP_ENGINE_SRC_LSP_CALLS_WRITTEN_HPP
#define ULSP_ENGINE_SRC_LSP_CALLS_WRITTEN_HPP

#include "engine/index/reference_sites.hpp"
#include "index/file_refs.hpp"
#include "lsp/ends.hpp"

#include <cstdint>
#include <map>
#include <optional>
#include <stop_token>
#include <string_view>
#include <utility>
#include <vector>

namespace ulsp::lsp::detail {

/// What a call of a node runs, and the names it is written by: its own, and for a constructor
/// those of the types it makes.
struct Called {
    std::vector<std::uint32_t> nodes;
    std::map<std::string_view, std::uint32_t> names; // each with a node that has it
};

Called called(const indexer::IndexSnapshot& snap, std::uint32_t node, indexer::FileRefs& read);

/// Where indexed code calls what `used` is, by the names of it.
struct Written {
    std::vector<std::pair<indexer::ReferenceSite, std::string_view>> sites;
    bool reads = false; // none of them is a call by how it stands there
};

/// Where `source`, a definition or the top level of a file, does by what was indexed: where that
/// is proven, or for want of any such place where it may be.
Written written(const indexer::IndexSnapshot& snap, std::uint32_t source, const Called& used,
                indexer::EdgeProof edge, indexer::FileRefs& read);

/// What `written` says in `text`, that of the file as it was indexed; nothing where it is gone.
std::vector<analysis::extract::Span> spans(const Written& written,
                                           const std::optional<Places::Text>& text);

/// The definition of an indexed file that is `node`, or what the file runs outside of any.
Symbol end_of(Service& service, const Symbol& of, std::uint32_t node, bool certain,
              const std::stop_token& stop);

} // namespace ulsp::lsp::detail

#endif // ULSP_ENGINE_SRC_LSP_CALLS_WRITTEN_HPP
