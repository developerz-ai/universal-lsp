// Whether two definitions of one name go by each other's name, as their text says it: whoever
// renames one has to rename the other. Overrides and overloads of the index are said by its edges
// (index/name_family.hpp); this is for a definition that only a document has.
#ifndef ULSP_ENGINE_SRC_LSP_ALIKE_DEFS_HPP
#define ULSP_ENGINE_SRC_LSP_ALIKE_DEFS_HPP

#include "lsp/navigation.hpp"

#include <cstdint>
#include <optional>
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
    std::string path;            // of its file, in the folder or whole
    std::optional<Symbol> owner; // the type it is a member of
    std::string owner_signature;

    std::string_view language() const { return facts->language; }

    std::string_view qualified() const { return facts->str(facts->defs.qualified_name[def]); }

    analysis::extract::DefKind kind() const { return facts->defs.kind[def]; }
};

/// Both stand in one document, in one type or in none.
bool same_scope(const Def& a, const Def& b);

/// Two of one type, or of one scope: an overload of TypeScript is of the function, one of Java is
/// another.
Fit in_one_type(const Def& a, const Def& b);

/// What two types have of which one is built on the other: whether one overrides the other.
Fit overrides(const Def& a, const Def& b);

/// Two functions of C or C++ that stand in no type: whether one declares the other to its file.
Fit declared_twice(const Def& a, const Def& b);

/// `load` of `impl Load for Store`, and of the trait: Rust says it at the `impl`.
bool implements_trait(const Def& a, const Def& b);

/// What was typed of `type`: its constructor, a part of it, or what declares it ahead.
Fit fits_type(const Def& type, const Def& typed);

} // namespace ulsp::lsp::detail

#endif // ULSP_ENGINE_SRC_LSP_ALIKE_DEFS_HPP
