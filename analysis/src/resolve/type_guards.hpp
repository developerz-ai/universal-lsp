// What a check in front of a use may have told of a value: `desk instanceof OpenDesk`, and a call
// of `isOpen(d: Desk): d is OpenDesk` or of `hasTill(): this is OpenDesk` (extract::kTellsType).
// Where it holds a Desk is an OpenDesk, whose `till` may be another one. Which uses it holds for
// is the flow's to say, which is not read: each behind it in the function may be of either.
#ifndef ULSP_ANALYSIS_SRC_RESOLVE_TYPE_GUARDS_HPP
#define ULSP_ANALYSIS_SRC_RESOLVE_TYPE_GUARDS_HPP

#include "analysis/support/strings.hpp"
#include "asked.hpp"
#include "outcome.hpp"

#include <cstdint>
#include <string_view>
#include <vector>

namespace ulsp::analysis::resolve {

class Lookup;

class TypeGuards {
public:
    explicit TypeGuards(Lookup& lookup) : in_(lookup) {}

    /// `o`, what reference `ref` is of, beside what it is of behind the checks before it. To be
    /// asked of every reference of the file in their order: one of them may be such a check.
    Outcome narrowed(std::uint32_t ref, Outcome o);

private:
    struct Guard {
        SymRef type;
        std::string_view object; // what it is told of; empty: not known, the argument of a call

        friend bool operator==(const Guard&, const Guard&) = default;
    };

    /// Takes in what `ref` tells, if it is a check.
    void note(std::uint32_t ref, const Outcome& o);
    void add(std::uint32_t scope, const Guard& guard);
    /// Whether `guard` may be about the object of `receiver`, one that has the members of `owner`.
    bool concerns(const Guard& guard, std::string_view receiver, SymRef owner);
    /// `type` is `owner`, or is built on it by bases that are proven. `asked`: the types that were
    /// asked for this owner.
    bool built_on(SymRef type, SymRef owner, Asked<bool>& asked);

    Lookup& in_;
    FlatMap<std::uint32_t, std::vector<Guard>> by_scope_; // by the definition they stand in
    Asked<Asked<bool>> built_;                            // by owner
};

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_SRC_RESOLVE_TYPE_GUARDS_HPP
