#ifndef ULSP_ENGINE_SRC_LSP_TYPE_IMPORTS_HPP
#define ULSP_ENGINE_SRC_LSP_TYPE_IMPORTS_HPP

#include "lsp/navigation.hpp"

namespace ulsp::lsp::detail {

struct TypeImport {
    std::string local_alias;
    std::vector<Symbol> targets;
};

bool jvm(std::string_view language);
bool type_kind(analysis::graph::NodeKind kind) noexcept;

ViewPtr source_view(Service& service, const Context& ctx, std::string_view path);
TypeImport jvm_import(Service& service, const Context& ctx, std::string_view spec,
                      std::string_view language, const std::stop_token& stop);

std::optional<TypeImport> type_import(Service& service, const FileFacts& facts, const DocView& view,
                                      std::string_view spelled, const Context& ctx,
                                      const Cursor& cursor, const std::stop_token& stop);

} // namespace ulsp::lsp::detail

#endif // ULSP_ENGINE_SRC_LSP_TYPE_IMPORTS_HPP
