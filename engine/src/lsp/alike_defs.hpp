// Whether two definitions of one name go by each other's name, as their text says it: whoever
// renames one has to rename the other. Overrides and overloads of the index are said by its edges
// (index/name_family.hpp); this is for a definition that only a document has.
#ifndef ULSP_ENGINE_SRC_LSP_ALIKE_DEFS_HPP
#define ULSP_ENGINE_SRC_LSP_ALIKE_DEFS_HPP

#include "lsp/included_files.hpp"
#include "lsp/navigation.hpp"

#include <cstdint>
#include <optional>
#include <stop_token>
#include <string>
#include <string_view>

namespace ulsp::lsp::detail {

/// In the order of how sure it is.
enum class Fit : std::uint8_t { same, perhaps, another };

/// That of two of which both have to hold.
Fit weaker(Fit a, Fit b);

/// A definition as its document shows it, or as it was indexed.
struct Def {
    Symbol symbol;
    const FileFacts* facts = nullptr;
    std::uint32_t def = kNone;
    std::string signature;
    std::string path;            // of its file in the folder; empty: it is in none
    std::optional<Symbol> owner; // the type it is a member of, or is written for (written_out)
    std::string owner_signature;
    std::optional<analysis::extract::DefKind> owner_kind;
    /// Of an object: `{ area() {} }`, which has the members of its owner, and nothing is built on.
    bool written_out = false;

    std::string_view language() const { return facts->language; }

    std::string_view qualified() const { return facts->str(facts->defs.qualified_name[def]); }

    analysis::extract::DefKind kind() const { return facts->defs.kind[def]; }
};

/// `symbol`, a definition, as its text has it, `snap` the index of its folder, if it has one;
/// nullopt: it is gone.
std::optional<Def> def_of(Service& service, Places& places, const indexer::SnapshotPtr& snap,
                          const Symbol& symbol, const std::stop_token& stop);

/// Whether `of` is a member of an object that no type here names: `{ area() {} }`, `new Shape() {
/// int area() {...} }`. Whatever that is given as has the member, by the name that it has there.
bool of_unnamed_object(const Def& of);

/// The constant of an enum whose body has `of`: a class below the enum, and each has its own.
/// kNone: it is in none.
std::uint32_t constant_around(const Def& of);

/// Both stand in one document, in one type or in none.
bool same_scope(const Def& a, const Def& b);

/// Two of one type, or of one scope: an overload of TypeScript is of the function, one of Java is
/// another.
Fit in_one_type(const Def& a, const Def& b);

/// What two types have of which one is built on the other: whether one overrides the other.
Fit overrides(const Def& a, const Def& b);

/// Two functions of C or C++ that stand in no type: whether one declares the other to its file,
/// which has to include it.
Fit declared_twice(const Def& a, const Def& b, IncludedFiles& included);

/// Whether a type of `language` may be declared in more than one place, a part or a promise of it
/// in each.
bool opened(std::string_view language);

/// What was typed of `type`: its constructor, a part of it, or what declares it ahead.
Fit fits_type(const Def& type, const Def& typed);

} // namespace ulsp::lsp::detail

#endif // ULSP_ENGINE_SRC_LSP_ALIKE_DEFS_HPP
