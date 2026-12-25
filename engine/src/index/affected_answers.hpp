// The answer half of the affected walk: how a bounded walk collects doubts and decides whether
// `all` is needed. Kept apart from the walk itself so each file stays one read.
#ifndef ULSP_ENGINE_SRC_INDEX_AFFECTED_ANSWERS_HPP
#define ULSP_ENGINE_SRC_INDEX_AFFECTED_ANSWERS_HPP

#include "engine/index/affected.hpp"

#include <cstddef>
#include <vector>

namespace ulsp::indexer {

/// Fills `out` with the entry-point doubts found from `from` on. With `[affected] outside`
/// declared those doubts stay in the answer but do not make `all` true; otherwise any of them
/// does, and every test file is needed.
void add_start_doubts(std::size_t from, bool outside_declared, std::vector<Doubt> starts_doubt,
                      AffectedTests& out);

/// Final doubt pass: all other doubt kinds still force `all` with a declared `outside` key.
void finish_doubts(bool outside_declared, std::vector<Doubt> found, AffectedTests& out);

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_SRC_INDEX_AFFECTED_ANSWERS_HPP
