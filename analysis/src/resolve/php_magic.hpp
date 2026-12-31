// PHP: `$user->posts`, where no property is called so, runs the method `posts()` if the `__get` of
// that object does. Laravel's models and collections have one, and what another does nobody says.
#ifndef ULSP_ANALYSIS_SRC_RESOLVE_PHP_MAGIC_HPP
#define ULSP_ANALYSIS_SRC_RESOLVE_PHP_MAGIC_HPP

#include "analysis/support/strings.hpp"
#include "lookup.hpp"

#include <cstdint>
#include <optional>

namespace ulsp::analysis::resolve {

class PhpMagic {
public:
    explicit PhpMagic(Lookup& in) : in_(in) {}

    /// Demotes `o`, what the read `ref` means, where it is a method that is not proven to run.
    void doubt(Outcome& o, std::uint32_t ref) const;

private:
    /// The class of the object that `ref` reads, where that is told.
    std::optional<SymRef> read_on(std::uint32_t ref) const;
    /// Whether the `__get` of `cls` runs the method: that of Laravel does, and one that a class or
    /// a trait here has in front of it may not. nullopt: none is known, as of a class here that is
    /// called as one of Laravel's and has none.
    std::optional<bool> runs(SymRef cls, int depth, FlatSet<std::uint64_t>& asked) const;

    Lookup& in_;
};

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_SRC_RESOLVE_PHP_MAGIC_HPP
