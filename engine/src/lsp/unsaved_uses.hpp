// Where open documents use a symbol that the index cannot say it of: it has never read them, or the
// symbol itself is only in one. Each place of the name is asked for what it means there, as the
// jump at it is.
#ifndef ULSP_ENGINE_SRC_LSP_UNSAVED_USES_HPP
#define ULSP_ENGINE_SRC_LSP_UNSAVED_USES_HPP

#include "lsp/navigation.hpp"

#include <stop_token>
#include <vector>

namespace ulsp::lsp::detail {

/// The uses of `symbol`, called so, in the documents whose files the index has not, and of one that
/// has no row in those that it has with another text too. Certain where the place is proven to mean
/// it; one that nothing proves to be another's is there, and is not.
std::vector<Site> unsaved_uses(Service& service, Places& places, const Symbol& symbol,
                               const std::stop_token& stop);

/// Where documents whose files the index has not may use `symbol`, which its document alone calls
/// so, by `old_name`, what it was called when its file was indexed. None is certain: by now nothing
/// has that name there.
std::vector<Site> uses_of_its_old_name(Service& service, Places& places, const Symbol& symbol,
                                       const std::string& old_name, const std::stop_token& stop);

/// Where files of the index may use `symbol`, which only a document has: they write its name, and
/// nothing proves of the place what it means. One that was written since it was indexed is asked as
/// it is by now. None is certain.
std::vector<Site> uses_ahead(Service& service, Places& places, const Symbol& symbol,
                             const std::stop_token& stop);

} // namespace ulsp::lsp::detail

#endif // ULSP_ENGINE_SRC_LSP_UNSAVED_USES_HPP
