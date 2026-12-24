// The types that a class sees because a base of it declares them: `Kit` in `class Spec extends
// Base`, where `Base` has a `class Kit`. Java, C#, Kotlin and Swift.
#ifndef ULSP_ANALYSIS_SRC_RESOLVE_INHERITED_TYPES_HPP
#define ULSP_ANALYSIS_SRC_RESOLVE_INHERITED_TYPES_HPP

#include "lookup.hpp"

#include <cstdint>
#include <string_view>
#include <vector>

namespace ulsp::analysis::resolve {

/// The inherited types seen from the file of `lookup`, which outlives it.
class InheritedTypes {
public:
    explicit InheritedTypes(Lookup& lookup) : in_(lookup) {}

    /// Type `name` of the nearest class around `enclosing` whose bases have one. None: no base
    /// has it, or a class nearer declares it itself. Candidates where a base is not proven.
    Outcome named(std::string_view name, extract::RefContext context, std::uint32_t enclosing);

    /// Whether the type of a value, `name` in `enclosing`, may be another than `found`, what
    /// the name leads to there: the value may have been given that type in another place.
    bool leaves_doubt(std::string_view name, SymRef found, std::uint32_t enclosing);

private:
    /// More definitions of one name than a lookup goes through.
    bool too_many(Sid name) const;
    /// Whether every type of the workspace called `name` is `type`.
    bool only_type(Sid name, SymRef type) const;
    /// Leaves out of `types` those that `scope`, a class of the file, does not inherit: a private
    /// one, and one of an interface in Kotlin and in a C# class.
    void drop_unseen(std::vector<SymRef>& types, std::uint32_t scope) const;

    Lookup& in_;
};

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_SRC_RESOLVE_INHERITED_TYPES_HPP
