// PHP: `$user->posts`, where no property is called so, runs the method `posts()` if a `__get` does
// that. Laravel's models and collections have one, and what another does nobody says.
#ifndef ULSP_ANALYSIS_SRC_RESOLVE_PHP_MAGIC_HPP
#define ULSP_ANALYSIS_SRC_RESOLVE_PHP_MAGIC_HPP

#include "lookup.hpp"

#include <cstdint>

namespace ulsp::analysis::resolve {

class PhpMagic {
public:
    explicit PhpMagic(Lookup& in) : in_(in) {}

    /// Demotes `o`, what the read `ref` means, where it is a method that is not proven to run.
    void doubt(Outcome& o, std::uint32_t ref) const;

private:
    /// Whether the class of `method` is one of those, or built on one, here or in the library.
    bool runs(SymRef method) const;

    Lookup& in_;
};

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_SRC_RESOLVE_PHP_MAGIC_HPP
