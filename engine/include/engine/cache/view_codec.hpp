// The VIEW sections: the read model (symbol table columns, strings, row and
// node maps, the query graph's adjacency) written as flat arrays, one per
// section, so a warm start maps them and answers without decoding or
// rebuilding anything — and without loading the graph-lite graph, which only
// a process that integrates a change needs.
#ifndef ULSP_ENGINE_CACHE_VIEW_CODEC_HPP
#define ULSP_ENGINE_CACHE_VIEW_CODEC_HPP

#include "engine/cache/ulix.hpp"
#include "engine/index/read_model.hpp"

#include <memory>
#include <vector>

namespace ulsp::cache {

/// Adds the VIEW sections of `model` to `out`. Reads only what the model's
/// own version published (safe off the committer).
void add_view(UlixWriter& out, const indexer::ReadModel& model);

/// The read model over `file`'s VIEW sections, zero-copy (`file` is kept
/// alive by the model). `records`: the RECORDS section, path order. Throws
/// CacheRejected when a section is missing or the parts disagree.
/// `search`: the saved search index in `file` ("" for none).
std::shared_ptr<const indexer::ReadModel> adopt_view(const std::shared_ptr<const UlixFile>& file,
                                                     std::vector<indexer::RecordPtr> records,
                                                     std::string_view search);

} // namespace ulsp::cache

#endif // ULSP_ENGINE_CACHE_VIEW_CODEC_HPP
