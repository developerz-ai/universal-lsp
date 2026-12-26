// Which candidates are all that a reference can mean (Outcome::closed), and which only have its
// name. A bare `Client` of a gem has two candidates where the workspace opens `Banks::Client`
// twice, and means neither. So a set is closed by the lookups that call this, each of which has
// proven where its candidates are, and by no other.
#ifndef ULSP_ANALYSIS_SRC_RESOLVE_CLOSED_SETS_HPP
#define ULSP_ANALYSIS_SRC_RESOLVE_CLOSED_SETS_HPP

#include "asked.hpp"
#include "lookup.hpp"

#include <cstdint>
#include <span>

namespace ulsp::analysis::resolve {

/// Each closes `o` where its candidates have one whole name and nothing outside of the index can
/// be meant beside them.
class ClosedSets {
public:
    explicit ClosedSets(Lookup& lookup) : lookup_(lookup) {}

    /// They are what a scope around `enclosing` declares.
    void of_scope(Outcome& o, std::uint32_t enclosing) const;
    /// They are what a value of the type `cls`, or that type, has as its member.
    void of_members(Outcome& o, SymRef cls) const;
    /// They are of a module named whole: closed where one module has them all.
    void of_module(Outcome& o) const;
    /// They were found by a path, or inside what holds them: closed where they are the places
    /// of one container.
    void of_places(Outcome& o) const;
    /// They were found by a path (`Shop::Till`, `Till.run`): the same, or what one type has.
    void of_path(Outcome& o) const;

    /// Whether the candidates are of one language and called the same, with what holds them. Of
    /// `join/1` and `join/2` a use means one: they are no places of one thing (counted_calls.hpp).
    static bool one_name(const Lookup& lookup, std::span<const SymRef> targets);

private:
    /// Every base of `cls`, and each of theirs, is proven to be a type of this workspace.
    bool bases_known(SymRef cls) const;
    bool bases_known(SymRef cls, Asked<bool>& asked) const;
    /// Whether a method of every object has the name of `target`, which no class here declares as
    /// a base's: `equals(Object)`.
    bool of_every_object(SymRef target) const;

    Lookup& lookup_;
};

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_SRC_RESOLVE_CLOSED_SETS_HPP
