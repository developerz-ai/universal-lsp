// The `[affected] outside` half of the affected walk: indexed test files a repository declares as
// starters from outside the code. Patterns are workspace-relative gitignore patterns, so this is
// the one place that maps between a test's path and its file index.
#ifndef ULSP_ENGINE_SRC_INDEX_AFFECTED_OUTSIDE_HPP
#define ULSP_ENGINE_SRC_INDEX_AFFECTED_OUTSIDE_HPP

#include "engine/index/affected.hpp"

#include <cstdint>
#include <vector>

namespace ulsp::indexer {

class TestFiles;

/// By file index: the declared tests that a bounded walk adds without removing any it found.
std::vector<bool> outside_tests(const IndexSnapshot& snap, const TestFiles& tests,
                                const AffectedAsk& ask);

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_SRC_INDEX_AFFECTED_OUTSIDE_HPP
