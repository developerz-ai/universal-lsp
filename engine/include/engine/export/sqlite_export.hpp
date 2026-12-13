// `ulsp export --sqlite <file>` (plan 101 slice 21, F12): the graph as a
// SQLite database for ad-hoc SQL by a human or an agent. An EXPORT: never a
// source of truth, never read back, never on a query path (spec §2 — recursive
// CTEs measured 100x slower than native traversal). The only code that links
// SQLite; scripts/lint/sqlite-boundary.ts keeps it here.
//
// Schema (docs/engine/cli.md):
//   meta(key TEXT PRIMARY KEY, value TEXT)          ulsp version, epoch, root
//   files(path TEXT PRIMARY KEY, language TEXT)
//   nodes(id INTEGER PRIMARY KEY, kind, name, path, line, end_line, handle)
//   edges(src, dst, kind, provenance, candidates, certain)
//   indexes on nodes(name), nodes(path), edges(src), edges(dst)
#ifndef ULSP_ENGINE_EXPORT_SQLITE_EXPORT_HPP
#define ULSP_ENGINE_EXPORT_SQLITE_EXPORT_HPP

#include "engine/core/error.hpp"
#include "engine/index/export.hpp"

#include <filesystem>

namespace ulsp::exporter {

/// Writes the database beside `file` and renames it over: a reader never sees
/// half an export. Throws core::IoError naming SQLite's message on failure.
indexer::ExportCounts export_sqlite(const indexer::IndexSnapshot& snap,
                                    const std::filesystem::path& root,
                                    const std::filesystem::path& file);

} // namespace ulsp::exporter

#endif // ULSP_ENGINE_EXPORT_SQLITE_EXPORT_HPP
