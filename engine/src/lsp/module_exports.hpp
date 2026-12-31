// What a module of TypeScript or JavaScript exports, read off the trees of the files it goes
// through
// (`export * from`, `export { a as b }`, `export default`): what no reference in the index says,
// the names in an import statement first.
#ifndef ULSP_ENGINE_SRC_LSP_MODULE_EXPORTS_HPP
#define ULSP_ENGINE_SRC_LSP_MODULE_EXPORTS_HPP

#include "lsp/navigation.hpp"

#include <tree_sitter/api.h>

namespace ulsp::lsp::detail {

/// A namespace import consumes its binding. A named import substitutes the
/// module's exported name for the local alias.
std::optional<std::string> exported_path(const DocView& view, TSNode statement,
                                         std::string_view bound, std::string_view tail);

/// The types that `path` spells in module `spec`: `Till`, `shop.Till`, `default`.
std::vector<Symbol> exported_types(Service& service, const Context& ctx, std::string_view spec,
                                   std::string path, const std::stop_token& stop);

/// TypeScript, JavaScript: the file that module `spec` is, as the document writes it, be it one of
/// the snapshot or a document that this has not.
std::optional<Symbol> module_itself(Service& service, const Context& ctx, std::string_view spec,
                                    const std::stop_token& stop);

/// The path of each of `specs`, be it a file of the snapshot or a document that this has not; ""
/// where one is neither.
std::vector<std::string> module_files(Service& service, const Context& ctx,
                                      std::span<const std::string_view> specs,
                                      const std::stop_token& stop);

struct Exported {
    std::vector<Symbol> targets;

    /// Of a module that is not of the workspace, `node:fs`, what it is called there.
    struct Outside {
        std::string spec;
        std::string name; // empty: the module, whole
    };

    std::optional<Outside> outside;
};

/// What module `spec` exports as `name`, `default` too, whatever it is: a definition, or a module
/// it hands on whole. Through what it exports from others.
Exported exported_by(Service& service, const Context& ctx, std::string_view spec,
                     std::string_view name, const std::stop_token& stop);

/// What a `declare module` of the workspace that is module `spec` calls its default export:
/// `Server` of `export { Server as default }`, of `export default Server` and of `export = Server`.
/// nullopt where none says.
std::optional<std::string> ambient_default(Service& service, const Context& ctx,
                                           std::string_view spec, std::string_view language,
                                           const std::stop_token& stop);

} // namespace ulsp::lsp::detail

#endif // ULSP_ENGINE_SRC_LSP_MODULE_EXPORTS_HPP
