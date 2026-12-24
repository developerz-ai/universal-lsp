// Which constructor runs where another one, or a class's head, runs its base's: `super(1)`,
// C#'s `: base(1)`, `class Sub : Base(1)`, `: this()`. And where no word says so.
//
// A constructor that a class's head declares is no definition: there, as in `Item(1)`, the
// class stands for it. A class that declares none has one that runs its base's.
#ifndef ULSP_ANALYSIS_SRC_RESOLVE_CONSTRUCTORS_HPP
#define ULSP_ANALYSIS_SRC_RESOLVE_CONSTRUCTORS_HPP

#include "lookup.hpp"

#include <cstdint>
#include <optional>
#include <string_view>
#include <utility>
#include <vector>

namespace ulsp::analysis::resolve {

/// The constructors seen from the file of `lookup`, which outlives it.
class Constructors {
public:
    explicit Constructors(Lookup& lookup) : in_(lookup) {}

    /// `super(1)`, `: base(1)`, `: this()`: `how` is the receiver (extract::runs_constructor).
    Outcome call(std::string_view how, std::uint32_t enclosing);

    /// Which constructors run with no word said, and from which definition of the file: in
    /// Java, C# and Kotlin.
    std::vector<std::pair<std::uint32_t, Outcome>> implied();

private:
    /// The constructors `cls` declares itself, wherever its parts are.
    std::vector<SymRef> declared(SymRef cls);
    /// The one that making a `cls` with `passed` arguments runs; `except` is not it.
    Outcome made_by(SymRef cls, std::optional<unsigned> passed, SymRef except);
    /// The same of the class `cls` extends.
    Outcome of_base(SymRef cls, std::optional<unsigned> passed);

    Lookup& in_;
};

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_SRC_RESOLVE_CONSTRUCTORS_HPP
