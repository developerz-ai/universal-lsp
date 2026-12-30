// Why the rename of an editor does not go through, with the places. An editor has no
// `allow_heuristic` and no `keep` to say what it means: what one of those would pass stops it here.
#ifndef ULSP_ENGINE_SRC_LSP_RENAME_REFUSALS_HPP
#define ULSP_ENGINE_SRC_LSP_RENAME_REFUSALS_HPP

#include "engine/index/name_family.hpp"
#include "engine/index/name_uses.hpp"
#include "lsp/navigation.hpp"

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::lsp::detail {

/// Places that a refusal names; the rest are counted.
inline constexpr std::size_t uses_named = 10;

[[noreturn]] void refuse(std::string problem, std::string fix);

/// Whether a site is the name alone, as an edit needs it.
bool spelled(const Site& site, std::string_view name);

/// While one of `sites` is not proven to be of `name`, or says it in another spelling
/// (indexer::says_otherwise), which no edit writes.
void refuse_unproven(const std::string& name, const std::vector<Site>& sites);

/// While one of `places` names two things by one word (indexer::SharedWords).
void refuse_shared_words(const Symbol& symbol, const std::vector<indexer::SitePlace>& places);

/// While the index cannot place a use of the name, or one of two definitions may be of one symbol.
void refuse_unexplained(const Symbol& symbol, const indexer::NameUses& uses);

/// `cart.getSize()` of Kotlin's `size`: named after one of `family`, in another language.
void refuse_accessors(const Symbol& symbol, const indexer::NameFamily& family,
                      const indexer::NameUses& uses);

/// When the reference at `cursor` of document `uri` is none of `sites`: an edge is of a whole
/// function, and in `lib.open() + open()` one of the two is another's.
void refuse_another(const Cursor& cursor, const Symbol& symbol, std::string_view uri,
                    const std::vector<Site>& sites);

} // namespace ulsp::lsp::detail

#endif // ULSP_ENGINE_SRC_LSP_RENAME_REFUSALS_HPP
