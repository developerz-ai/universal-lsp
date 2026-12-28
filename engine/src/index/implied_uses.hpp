// What an edge and a spelled name do not say of who uses a definition, for the walk to the tests
// that a change can break (index/affected_walk.hpp).
//
// JSX runs a function and names none: the compiler imports `jsx` and `jsxs`, or `jsxDEV`, from the
// `jsx-runtime` or the `jsx-dev-runtime` that `jsxImportSource` says, and calls them for each
// element. In a project that has such a runtime, every file with JSX in it may be one that runs it.
//
// And Ruby's `autoload :Till, "till"` names a constant and runs nothing of it: the file is loaded
// once somebody else names it.
#ifndef ULSP_ENGINE_SRC_INDEX_IMPLIED_USES_HPP
#define ULSP_ENGINE_SRC_INDEX_IMPLIED_USES_HPP

#include "engine/index/index_snapshot.hpp"
#include "engine/index/name_uses.hpp"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <vector>

namespace ulsp::indexer {

/// Whether the compiler may call `row` for JSX: it is called as the function of a runtime is, or it
/// stands where one is, by whatever name that exports it (`export { createVNode as jsx }`).
bool runs_jsx(const IndexSnapshot& snap, analysis::index::Row row);

/// The files with JSX in them, ascending. Reads those that may have some; once `expired`, which may
/// be null, the rest of them count as having it.
std::vector<std::uint32_t> files_with_jsx(const IndexSnapshot& snap,
                                          const std::filesystem::path& root,
                                          const std::function<bool()>& expired);

/// Whether the line of `use` only says where a constant is loaded from: `autoload :Till, "till"`.
bool only_loads(const IndexSnapshot& snap, const NameUse& use);

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_SRC_INDEX_IMPLIED_USES_HPP
