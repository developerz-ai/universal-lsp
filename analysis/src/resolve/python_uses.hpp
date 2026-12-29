// What a name means in Python where the class of it does not say: an attribute that an instance is
// given beside a base, a value written where a type stands, a class called.
#ifndef ULSP_ANALYSIS_SRC_RESOLVE_PYTHON_USES_HPP
#define ULSP_ANALYSIS_SRC_RESOLVE_PYTHON_USES_HPP

#include "analysis/resolve/types.hpp"
#include "outcome.hpp"
#include "workspace.hpp"

#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

namespace ulsp::analysis::resolve {

class Lookup;

/// Asked from the file of a Lookup, which outlives it.
class PythonUses {
public:
    explicit PythonUses(Lookup& lookup) : in_(lookup) {}

    /// Whether `member` is an attribute that `self.x = 1` makes in a class with a base
    /// (modifier::handed): of its instances, and never of the class.
    bool of_instances(SymRef member) const;

    /// Whether the body of a class says what one of `found`, its members or a base's, is: a value,
    /// a type, a property, a method. What a class below assigns is that one then. Where a method
    /// assigns it too and nothing says more, each class has its own, as in Ruby.
    bool declared(std::span<const SymRef> found) const;

    /// The variable that reference `ref` names where a type or a base is written: `a: IncEx` of
    /// `IncEx = Union[int, str]`, `class Till(Base)` of `Base = declarative_base()`.
    Outcome value(std::uint32_t ref);

    /// `o`, the member `name` of what an import binds `receiver` to, and the ones of what else its
    /// scope gives it: `try: from lib import api`, `except ImportError: api = Api()`.
    Outcome or_assigned(Outcome o, std::string_view receiver, std::string_view name,
                        extract::RefContext context, std::uint32_t enclosing);

    /// `o`, what `name` means here, where several statements at the top of the file bind it: what
    /// those give that can be the last at this place (python_bound.hpp).
    Outcome as_bound(Outcome o, std::string_view name, extract::RefContext context,
                     std::uint32_t enclosing);

    /// `o`, a member of what the file calls `receiver`, found by an import or a class of that name
    /// alone: no proof where another statement may bind it last.
    Outcome held(Outcome o, std::string_view receiver, std::uint32_t enclosing);

    /// What `Till(limit=3)` runs of class `cls`: its `__init__`, or the nearest base's. None where
    /// a constructor may be made that takes a field `keyword`: `limit: int` in the body of a class
    /// that a decorator is given, of a base of such a one, or of one with a base that is not here.
    std::optional<SymRef> constructor(SymRef cls, std::string_view keyword);

private:
    /// `self.x = 1` in a method of its class makes `member`.
    bool assigned(SymRef member) const;
    /// What the module has by `name` for code that runs at `at`; null where no more than one
    /// statement binds it, or a function around the code does.
    const Workspace::ExportWalk* bound_again(Sid name, std::uint32_t at, std::uint32_t enclosing);

    Lookup& in_;
};

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_SRC_RESOLVE_PYTHON_USES_HPP
