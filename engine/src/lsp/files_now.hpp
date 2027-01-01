// The files of a folder as its editor has them, for who follows an import: those of the index by
// their number there, and counted behind them the open documents that it has not.
#ifndef ULSP_ENGINE_SRC_LSP_FILES_NOW_HPP
#define ULSP_ENGINE_SRC_LSP_FILES_NOW_HPP

#include "lsp/navigation.hpp"
#include "lsp/unsaved_documents.hpp"

#include <cstdint>
#include <map>
#include <optional>
#include <stop_token>
#include <string_view>
#include <vector>

namespace ulsp::lsp::detail {

/// Of one request, on one thread.
class FilesNow {
public:
    /// `ctx`, a document's, has a folder and its snapshot, and outlives it. So does `stop`.
    FilesNow(Service& service, const Context& ctx, const std::stop_token& stop)
        : service_(service), ctx_(ctx), stop_(stop) {}

    const indexer::IndexSnapshot& snap() const { return *ctx_.snap; }

    /// Whether the index has `file`; else only a document is it.
    bool indexed(std::uint32_t file) const { return file < snap().files().size(); }

    std::optional<std::uint32_t> at(std::string_view path);

    std::string_view path(std::uint32_t file);

    /// The document that shows `file`; null: none does.
    const ViewPtr& view(std::uint32_t file);

    /// The document's, or those that were indexed; null for a config file.
    const FileFacts* facts(std::uint32_t file);

    /// Definition `def` of facts(file).
    Symbol symbol(std::uint32_t file, std::uint32_t def, bool certain);

    /// `file` itself, where the name of a module leads: its start. is_whole() of one.
    Symbol whole(std::uint32_t file);

private:
    /// Listed for the first path that the index has not.
    const std::vector<Unsaved>& others();

    Service& service_;
    const Context& ctx_;
    const std::stop_token& stop_;
    std::optional<std::vector<Unsaved>> others_;
    std::map<std::uint32_t, ViewPtr> views_;
};

/// Whether `symbol` is a file and no definition in one: the `module` of a snapshot, or of a
/// document that no index has a declaration of no length at its start.
inline bool is_whole(const Symbol& symbol) {
    return symbol.module != kNone || (symbol.syntax_span && symbol.syntax_span->empty());
}

} // namespace ulsp::lsp::detail

#endif // ULSP_ENGINE_SRC_LSP_FILES_NOW_HPP
