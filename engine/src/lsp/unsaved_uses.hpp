// Where open documents use a symbol that the index cannot say it of: it has never read them, or the
// symbol itself is only in one. Each place of the name is asked for what it means there, as the
// jump at it is.
#ifndef ULSP_ENGINE_SRC_LSP_UNSAVED_USES_HPP
#define ULSP_ENGINE_SRC_LSP_UNSAVED_USES_HPP

#include "lsp/navigation.hpp"

#include <cstdint>
#include <stop_token>
#include <string_view>
#include <vector>

namespace ulsp::lsp::detail {

/// The uses of `symbol`, called so, in the documents whose files the index has not, and of one that
/// has no row in those that it has with another text too. Certain where the place is proven to mean
/// it; one that nothing proves to be another's is there, and is not.
std::vector<Site> unsaved_uses(Service& service, Places& places, const Symbol& symbol,
                               const std::stop_token& stop);

/// Whether an edge proves what the definition `around` of file `file` writes `name` for; kNone: the
/// file itself, outside of any.
bool proven_to_mean(const indexer::IndexSnapshot& snap, std::uint32_t file, std::uint32_t around,
                    std::string_view name);

/// Where files that are as they were indexed may use `symbol`, which only a document has: they
/// write its name, and no edge says what they mean by it. None is certain.
std::vector<Site> uses_ahead(Service& service, Places& places, const Symbol& symbol,
                             const std::stop_token& stop);

} // namespace ulsp::lsp::detail

#endif // ULSP_ENGINE_SRC_LSP_UNSAVED_USES_HPP
