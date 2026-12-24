// An index's counts as JSON: the same fields in `ulsp status`, `init`, `index
// --rebuild` and `daemon status` (docs/engine/cli-json.md).
#ifndef ULSP_ENGINE_RENDER_STATS_HPP
#define ULSP_ENGINE_RENDER_STATS_HPP

#include "engine/index/index_stats.hpp"
#include "engine/rpc/json.hpp"

namespace ulsp::render {

/// Sets edges, parse_errors, unparsed, failed, languages and failures of `object`.
void set_stats(rpc::MutDoc& doc, rpc::MutVal object, const indexer::IndexStats& stats);

} // namespace ulsp::render

#endif // ULSP_ENGINE_RENDER_STATS_HPP
