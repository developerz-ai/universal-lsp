// Why the rename of an editor does not go through, with the places. An editor has no
// `allow_heuristic` and no `keep` to say what it means: what one of those would pass stops it here.
#ifndef ULSP_ENGINE_SRC_LSP_RENAME_REFUSALS_HPP
#define ULSP_ENGINE_SRC_LSP_RENAME_REFUSALS_HPP

#include "engine/index/name_family.hpp"
#include "engine/index/name_uses.hpp"
#include "lsp/navigation.hpp"
#include "lsp/rename_local.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <stop_token>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace ulsp::lsp::detail {

/// Places that a refusal names; the rest are counted.
inline constexpr std::size_t uses_named = 10;

[[noreturn]] void refuse(std::string problem, std::string fix);

/// Whether a site is the name alone, as an edit needs it.
bool spelled(const Site& site, std::string_view name);

/// While one of `definitions` may be renamed with `name`: it, or that one, is typed and not saved.
void refuse_typed(const std::string& name, const std::vector<Symbol>& definitions);

/// Edits by where they write: who renames a method asks for each definition that goes with it, and
/// those may be thousands.
class EditedPlaces {
public:
    /// `edits` must outlive it.
    explicit EditedPlaces(const std::vector<Edit>& edits);

    const std::vector<Edit>& edits() const noexcept { return edits_; }

    /// Whether one of them writes at a byte of `span` in document `uri`.
    bool any_in(std::string_view uri, analysis::extract::Span span) const;

private:
    const std::vector<Edit>& edits_;
    /// By document, in the order of where they begin; each ends where the furthest up to it does.
    std::unordered_map<std::string_view, std::vector<analysis::extract::Span>> spans_;
};

/// Whether the editor shows the file of `twin`, another declaration of what is renamed, without it:
/// what has its name there is in `edits`. Nothing has to be written for it.
bool deleted(Places& places, const Symbol& twin, const EditedPlaces& edits,
             const std::stop_token& stop);

/// While what `definition` defines keeps its name: it is not where the index has it in the text
/// that the editor shows, and the places of `edits` say what would go without it, or none of them
/// is of it. `stay`: whether the name at an offset of a document has to.
void refuse_left(Places& places, const Symbol& definition, const EditedPlaces& edits,
                 const std::function<bool(const std::string& uri, std::uint32_t begin)>& stay,
                 const std::stop_token& stop);

/// While one of `sites` is not proven to be of `name`, or says it in another spelling
/// (indexer::says_otherwise), which no edit writes.
void refuse_unproven(const std::string& name, const std::vector<Site>& sites);

/// While one of `places` names two things by one word (indexer::SharedWords).
void refuse_shared_words(const Symbol& symbol, const std::vector<indexer::SitePlace>& places,
                         const indexer::NameScan& scan);

/// While the index cannot place a use of the name, or one of two definitions may be of one symbol.
void refuse_unexplained(const Symbol& symbol, const indexer::NameUses& uses);

/// `cart.getSize()` of Kotlin's `size`: named after one of `family`, in another language.
void refuse_accessors(const Symbol& symbol, const indexer::NameFamily& family,
                      const indexer::NameUses& uses);

/// For Rust's `mod title;`, whose file goes by its name (indexer::module_file): the edits of an
/// editor move none.
void refuse_module_file(const Symbol& symbol);

/// While `new_name` is a word that the language keeps for itself, where such a thing as `symbol` is
/// called so. `view`: the document that it was asked for in.
void refuse_reserved(const Symbol& symbol, const DocView& view, const std::string& new_name);

/// While `new_name` makes something else of the definition that stands with its uses at `places`
/// (indexer::new_name).
void refuse_new_name(const Symbol& symbol, const std::vector<indexer::SitePlace>& places,
                     const std::string& new_name, const indexer::NameScan& scan);

/// Python: while one of `sites`, in a text that the index has not or of a symbol that it has not,
/// is outside of the class that `symbol` is a member of, and `new_name` is `__load`, which is
/// `_Till__load` there. Of the others refuse_new_name() says it.
void refuse_mangled(Service& service, const Symbol& symbol, const std::vector<Site>& sites,
                    const std::string& new_name, const std::stop_token& stop);

/// While something of `folder`, another one of the workspace, whose index is `snap`, cannot be
/// read, and may be of `family`: what is in it takes the name from this one, or does not.
void refuse_unreadable(const Folder& folder, const indexer::IndexSnapshot& snap,
                       std::string_view family, const std::string& name);

/// When what is at `cursor` of document `uri`, and is no definition, is none of `sites`: an edge is
/// of a whole function, and in `lib.open() + open()` one of the two is another's. So is the key of
/// `{ open: 1 }`, and the word in `"open"`.
void refuse_another(const Cursor& cursor, const Symbol& symbol, std::string_view uri,
                    const std::vector<Site>& sites);

} // namespace ulsp::lsp::detail

#endif // ULSP_ENGINE_SRC_LSP_RENAME_REFUSALS_HPP
