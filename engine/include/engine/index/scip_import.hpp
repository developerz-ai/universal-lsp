// `ulsp import --scip <file>` (plan 101 slice 21, F11): read a precise SCIP
// index a compiler-backed indexer produced for this workspace and measure the
// graph against it — which of its references our graph proves, which only a
// candidate or heuristic edge covers (the SCIP index decides those), and
// which we miss. Read-only: the graph is never rewritten from outside input.
#ifndef ULSP_ENGINE_INDEX_SCIP_IMPORT_HPP
#define ULSP_ENGINE_INDEX_SCIP_IMPORT_HPP

#include "engine/index/index_snapshot.hpp"

#include <cstddef>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::indexer {

struct ScipComparison {
    std::size_t documents = 0;
    /// Documents whose relative_path is an indexed file unchanged since indexing
    /// (positions in a drifted file would be compared against the wrong lines).
    std::size_t documents_indexed = 0;
    /// Documents whose embedded source (Document.text) differs from the file
    /// ulsp indexed: skipped, the SCIP index is of another revision.
    std::size_t documents_stale = 0;
    /// Indexed documents without embedded source for revision verification.
    std::size_t documents_unverified = 0;
    std::size_t definitions = 0;
    /// Source-verified definitions whose name range matches ours.
    std::size_t definitions_matched = 0;
    /// Name ranges that line up, without embedded source to verify the definition.
    std::size_t definitions_positional = 0;
    /// Reference occurrences — each one, two calls are two — of a symbol SCIP
    /// defines in an indexed document, from another definition (or a file's
    /// top level). A target our index has no definition for counts as missing.
    std::size_t references = 0;
    /// Reference or definition document has no source revision evidence. Split by
    /// what the positions alone say into the three counts below: matches of position,
    /// never proof, because the SCIP index may be of another revision.
    std::size_t unverified = 0;
    std::size_t positional_confirmed = 0;
    std::size_t positional_settled = 0;
    std::size_t positional_missing = 0;
    /// Our graph has a certain edge from the enclosing source to the target.
    std::size_t confirmed = 0;
    /// Only an uncertain edge (candidate, heuristic): SCIP settles it.
    std::size_t settled = 0;
    std::size_t missing = 0;
    /// `path:line source -> target`, at most 20 each.
    std::vector<std::string> settled_examples;
    std::vector<std::string> missing_examples;
};

/// Throws proto::ProtobufError (a core::Error) for bytes that are not a
/// protobuf message.
ScipComparison compare_scip(const IndexSnapshot& snap, const std::filesystem::path& root,
                            std::string_view scip);

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_INDEX_SCIP_IMPORT_HPP
