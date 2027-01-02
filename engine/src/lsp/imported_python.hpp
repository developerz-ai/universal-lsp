// Where a jump from a Python import goes: from the module it names to its file, from a name it
// takes to what that module has so. The index says which files a file imports and not by which
// word, and the name alone would find a namesake here: `from store import Till as Base` beside a
// `Till`.
#ifndef ULSP_ENGINE_SRC_LSP_IMPORTED_PYTHON_HPP
#define ULSP_ENGINE_SRC_LSP_IMPORTED_PYTHON_HPP

#include "lsp/navigation.hpp"

#include <cstdint>
#include <optional>
#include <span>
#include <stop_token>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::lsp::detail {

/// At a name of `store.tills` in an import, the file of the module up to there: none where it is
/// not of the workspace. nullopt: `offset` is in no such path.
std::optional<std::vector<Symbol>> python_module(Service& service, const DocView& view,
                                                 std::uint32_t offset, const std::stop_token& stop);

/// What the import that binds the cursor's name takes, in its statement by either name and where
/// the name is used alone: a definition, through the imports of the packages between, or a module's
/// file. nullopt where no import has the name, or its module does not say what that is.
std::optional<std::vector<Symbol>> python_imported(Service& service, const Context& ctx,
                                                   const DocView& view, const Cursor& cursor,
                                                   const std::stop_token& stop);

/// Whether what the module at `ctx`, whose text says `facts`, has by `name` once it was read may be
/// a value that no class and no function is the name of: `Quay = Two()` below the import of a
/// `Quay`. By the rule of the resolver, where `ctx` has an index.
bool python_value(Service& service, const Context& ctx, const FileFacts& facts,
                  std::string_view name, const std::stop_token& stop);

/// The path of the file that each of `rows`, imports of the document, is of, "" where that is none
/// of the workspace: the module's, or of `from . import till` the one of `till`.
std::vector<std::string> python_files(Service& service, const Context& ctx, const DocView& view,
                                      std::span<const std::uint32_t> rows,
                                      const std::stop_token& stop);

} // namespace ulsp::lsp::detail

#endif // ULSP_ENGINE_SRC_LSP_IMPORTED_PYTHON_HPP
