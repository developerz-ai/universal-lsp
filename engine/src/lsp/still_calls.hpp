// Whether a buffer still has a call that the index has an edge of, and that writes no name of what
// it calls.
#ifndef ULSP_ENGINE_SRC_LSP_STILL_CALLS_HPP
#define ULSP_ENGINE_SRC_LSP_STILL_CALLS_HPP

#include "index/file_refs.hpp"
#include "lsp/asked.hpp"

#include <cstdint>
#include <set>
#include <string>
#include <vector>

namespace ulsp::lsp::detail {

/// Whether reference `ref` is a call by how it stands there: `open()`, `moored!()`. What else is
/// one its edge alone says: C++'s `: Till(1)`.
bool calls(const FileFacts& facts, std::uint32_t ref);

/// The words by which `source` uses `target` and that are no name of it: `start` of
/// `import { open as start }`, `Till` for its constructor.
std::set<std::string> otherwise(const indexer::IndexSnapshot& snap, std::uint32_t source,
                                std::uint32_t target, indexer::FileRefs& read);

/// Whether definition `def` of the buffer of `ask` still has the call that `source`, what it was
/// when it was indexed, makes of one of `targets` by one of `words`: `return start` in place of
/// `return start()` is none, nor is `start()` once its import is led to another function, nor
/// `other.level` in place of the `till.level` that ran Java's `getLevel()`. Where nobody knows by
/// which (Kotlin's `super(1)` of a class that takes its arguments in its head), all that it wrote
/// has to be there yet.
bool still_calls(const indexer::IndexSnapshot& snap, std::uint32_t source, Asked& ask,
                 std::uint32_t def, const std::set<std::string>& words,
                 const std::vector<std::uint32_t>& targets);

} // namespace ulsp::lsp::detail

#endif // ULSP_ENGINE_SRC_LSP_STILL_CALLS_HPP
