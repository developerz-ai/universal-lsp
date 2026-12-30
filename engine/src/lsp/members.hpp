// What `x.` offers: the members of what `x` is, where the document or the index
// proves it, and nothing where neither does. `x` may be a value (its Tier 3 type,
// or the type its declaration spells), the instance a method runs on, a type, a
// module or a package.
#ifndef ULSP_ENGINE_SRC_LSP_MEMBERS_HPP
#define ULSP_ENGINE_SRC_LSP_MEMBERS_HPP

#include "lsp/asked.hpp"
#include "lsp/navigation.hpp"

#include <cstdint>
#include <optional>
#include <stop_token>
#include <string>
#include <vector>

namespace ulsp::lsp::detail {

struct Member {
    std::string name;
    analysis::extract::DefKind kind{};
    /// Its signature, and what declares it: `area(): number (Shape)`.
    std::string detail;
    /// 0: declared by the receiver's own type; 1: by a base of it, and so on.
    std::uint32_t distance = 0;
};

/// The members that a name behind the member operator ending at `begin` could mean.
/// `end` is where the word being typed ends. Nearest type first, by name.
std::vector<Member> members_at(Service& service, const ViewPtr& view, std::uint32_t begin,
                               std::uint32_t end, const std::stop_token& stop);

/// The member that a pattern reads a field from, where its value's type is known the same way.
std::optional<Symbol> field_meant(Service& service, const ViewPtr& view,
                                  const analysis::parse::FieldPath& field,
                                  const std::stop_token& stop);

/// A member that the text around a reference gives it.
struct TypedMember {
    Symbol symbol;
    /// The type it was looked up in is one that only documents have: the index cannot say that this
    /// is wrong.
    bool of_new_type = false;
};

/// The member that the reference at the cursor names, of the type that its text gives the value in
/// front of it: `g.moor()` of a `g: Gate`; of the type around it for the `moor()` of a language
/// that has it called there. nullopt: nothing says that type, or it has none of the name.
std::optional<TypedMember> member_meant(Asked& ask, const Cursor& cursor);

} // namespace ulsp::lsp::detail

#endif // ULSP_ENGINE_SRC_LSP_MEMBERS_HPP
