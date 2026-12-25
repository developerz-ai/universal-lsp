// The type an object literal is written for, by the hint its methods carry (Defs::receiver,
// made in types/expected.cpp): `Clock`, a member's `Deps clock`, or what a function takes,
// `boot(1) clock`, wherever that function is.
#ifndef ULSP_ANALYSIS_SRC_RESOLVE_LITERAL_TYPES_HPP
#define ULSP_ANALYSIS_SRC_RESOLVE_LITERAL_TYPES_HPP

#include "analysis/resolve/types.hpp"
#include "lookup.hpp"

#include <cstdint>
#include <optional>
#include <string_view>

namespace ulsp::analysis::resolve {

class LiteralTypes {
public:
    explicit LiteralTypes(Lookup& lookup) : lookup_(&lookup) {}

    /// The type `hint` names for a literal in definition `enclosing`, every step proven.
    std::optional<SymRef> of(std::string_view hint, std::uint32_t enclosing);

    /// What parameter `parameter` of `target` takes, as its file says it (Defs::parameters).
    std::optional<TypeIn> taken(SymRef target, std::uint32_t parameter) const;

    /// What a path starts from at a call: what `boot()` or `boot` returns, what `boot(1)` takes.
    std::optional<TypeIn> at_call(std::string_view base, std::uint32_t enclosing);

    /// What an `Array<Rule>` holds.
    static std::optional<TypeIn> element(TypeIn in);

private:
    Lookup* lookup_;
};

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_SRC_RESOLVE_LITERAL_TYPES_HPP
