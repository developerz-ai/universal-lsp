// Exports of one snapshot (plan 101 slice 21, F11/F12): the graph for ad-hoc
// human or agent analysis in other tools. Exports only — never a source of
// truth and never on a query path (spec §2). Deterministic: the same index
// exports the same bytes.
//
//   jsonl    one JSON object per line: every live node, then every edge
//   graphml  GraphML 1.0 (yEd, Gephi, NetworkX)
//   scip     a SCIP index (Sourcegraph's protobuf format, scip.proto): one
//            document per indexed source file, a definition occurrence per
//            symbol and a reference occurrence per proven reference site
#ifndef ULSP_ENGINE_INDEX_EXPORT_HPP
#define ULSP_ENGINE_INDEX_EXPORT_HPP

#include "engine/index/index_snapshot.hpp"

#include <filesystem>
#include <ostream>
#include <string>

namespace ulsp::indexer {

struct ExportCounts {
    std::size_t nodes = 0;
    std::size_t edges = 0;
};

ExportCounts export_jsonl(const IndexSnapshot& snap, std::ostream& out);

ExportCounts export_graphml(const IndexSnapshot& snap, std::ostream& out);

/// `root` is the workspace (source is read to turn byte offsets into
/// line/column ranges, UTF-8 code units). `nodes` counts documents, `edges`
/// occurrences.
ExportCounts export_scip(const IndexSnapshot& snap, const std::filesystem::path& root,
                         std::ostream& out);

/// The SCIP symbol string ulsp writes for a row: `ulsp . . . <descriptors>`,
/// the file path as a namespace and each qualified-name part as a term or
/// type (scip.proto's grammar, names backquoted when not simple).
std::string scip_symbol(const IndexSnapshot& snap, analysis::index::Row row);

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_INDEX_EXPORT_HPP
