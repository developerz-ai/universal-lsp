// Where a jump from an import goes: from the module it names to the file, from a name it takes to
// what the module exports so. No reference of the index says either, and the name alone would
// guess at any definition of it. TypeScript and JavaScript; Python's are in imported_python.hpp,
// which both functions below ask.
#ifndef ULSP_ENGINE_SRC_LSP_IMPORTED_HPP
#define ULSP_ENGINE_SRC_LSP_IMPORTED_HPP

#include "lsp/navigation.hpp"

#include <cstdint>
#include <optional>
#include <span>
#include <stop_token>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::lsp::detail {

/// TypeScript and JavaScript, whose modules are files.
bool script(std::string_view language);

/// The path, in the folder, of what each of `imports`, rows of the document's, is of, "" where that
/// is not here: where a jump at the module goes. nullopt: in the document's language nothing here
/// follows a module.
std::optional<std::vector<std::string>> imported_files(Service& service, const Context& ctx,
                                                       const DocView& view,
                                                       std::span<const std::uint32_t> imports,
                                                       const std::stop_token& stop);

/// At `"./till"` of an import, an export, `import("./till")` or `require("./till")` the file: none
/// where the module is not of the workspace. nullopt: `offset` is in no such string.
std::optional<std::vector<Symbol>> module_named(Service& service, const DocView& view,
                                                std::uint32_t offset, const std::stop_token& stop);

/// What the import that binds the cursor's name takes: in its statement (`make` and `build` of
/// `import { make as build }`), and where the name is used alone. Of a module that is not of the
/// workspace, and of a member of one (`fs.readFile`), what a `declare module` here has, often
/// nothing: what else is called so is another thing. nullopt where no import has the name, or its
/// module does not say what it exports so. `ctx`: of the document `view`.
std::optional<std::vector<Symbol>> imported(Service& service, const Context& ctx,
                                            const DocView& view, const Cursor& cursor,
                                            const std::stop_token& stop);

/// Whether the cursor stands in a statement that imports.
bool in_import(const FileFacts& facts, const Cursor& cursor);

} // namespace ulsp::lsp::detail

#endif // ULSP_ENGINE_SRC_LSP_IMPORTED_HPP
