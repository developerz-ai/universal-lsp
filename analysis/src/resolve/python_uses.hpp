// What a name means in Python where the class of it does not say: an attribute that an instance is
// given beside a base, a value written where a type stands, a class called.
#ifndef ULSP_ANALYSIS_SRC_RESOLVE_PYTHON_USES_HPP
#define ULSP_ANALYSIS_SRC_RESOLVE_PYTHON_USES_HPP

#include "analysis/resolve/types.hpp"
#include "outcome.hpp"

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

    /// Whether `found`, the members `name` of `base`, are the attribute that a class below assigns.
    /// Over a method `self.run = run` puts another thing on that object; over a property it calls
    /// the setter.
    bool holds_attribute(SymRef base, std::string_view name, std::span<const SymRef> found,
                         int depth);

    /// The variable that reference `ref` names where a type or a base is written: `a: IncEx` of
    /// `IncEx = Union[int, str]`, `class Till(Base)` of `Base = declarative_base()`.
    Outcome value(std::uint32_t ref);

    /// What `Till(limit=3)` runs of class `cls`: its `__init__`, or the nearest base's. None where
    /// a field `keyword` of the class says that a decorator makes its constructor of those.
    std::optional<SymRef> constructor(SymRef cls, std::string_view keyword);

private:
    Lookup& in_;
};

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_SRC_RESOLVE_PYTHON_USES_HPP
