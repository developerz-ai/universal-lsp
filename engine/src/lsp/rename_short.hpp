// C#'s `[Audit]`, which names the type `AuditAttribute`, in an editor's rename of that type
// (index/short_names.hpp).
#ifndef ULSP_ENGINE_SRC_LSP_RENAME_SHORT_HPP
#define ULSP_ENGINE_SRC_LSP_RENAME_SHORT_HPP

#include "engine/index/name_family.hpp"
#include "lsp/navigation.hpp"
#include "lsp/rename_local.hpp"

#include <stop_token>
#include <string>
#include <vector>

namespace ulsp::lsp::detail {

/// Adds to `edits` each place where an attribute writes `symbol` without the end of its name: in
/// the files that `family`, its own of the index, has them in, and in the documents that were never
/// saved. Refuses at one that is not proven to mean it.
void add_short(Service& service, Places& places, const Symbol& symbol,
               const indexer::NameFamily& family, const std::string& new_name,
               std::vector<Edit>& edits, const std::stop_token& stop);

} // namespace ulsp::lsp::detail

#endif // ULSP_ENGINE_SRC_LSP_RENAME_SHORT_HPP
