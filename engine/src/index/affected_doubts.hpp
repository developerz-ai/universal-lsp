// Doubt collection for the bounded affected walk: which reached places the walk cannot explain
// away, and why. Split from the walk so each file stays one read.
#ifndef ULSP_ENGINE_SRC_INDEX_AFFECTED_DOUBTS_HPP
#define ULSP_ENGINE_SRC_INDEX_AFFECTED_DOUBTS_HPP

#include "engine/index/affected.hpp"
#include "engine/index/index_snapshot.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <span>
#include <vector>

namespace ulsp::indexer {

class ProgramStarts;
class TestFiles;

/// A doubt for each node reached from `from` on that `doubted` holds for, sorted by path and line.
/// A file is one more only where no definition in it is.
std::vector<Doubt> among_reached(const IndexSnapshot& snap, ProgramStarts& starts,
                                 const TestFiles& tests, std::span<const std::uint32_t> reached,
                                 std::size_t from, std::span<const std::uint32_t> guessed,
                                 const std::function<bool(std::uint32_t)>& doubted);

/// Whether what starts `node` may be nothing in the index: a route, a `main`, a framework-named
/// definition, where nothing reached uses it. `used` and `left` are by node and by file.
bool started_outside(const IndexSnapshot& snap, ProgramStarts& starts, const TestFiles& tests,
                     std::uint32_t node, const std::vector<bool>& used);

/// Everything that keeps the list from being whole, once the walk is at its end.
std::vector<Doubt> all_doubts(const IndexSnapshot& snap, ProgramStarts& starts,
                              const TestFiles& tests, std::span<const std::uint32_t> reached,
                              std::span<const std::uint32_t> changed, const std::vector<bool>& used,
                              const std::vector<bool>& left, std::span<const std::uint32_t> guessed,
                              const std::vector<Doubt>& unread_names);

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_SRC_INDEX_AFFECTED_DOUBTS_HPP
