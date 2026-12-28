// Names written in full: `p1.Base`, `p1.Outer.Inner`, Kotlin's `p1.make()`. No import binds them
// and no scope declares `p1`: the path itself says which package they are of. Java and Kotlin.
#ifndef ULSP_ANALYSIS_SRC_RESOLVE_PACKAGE_PATHS_HPP
#define ULSP_ANALYSIS_SRC_RESOLVE_PACKAGE_PATHS_HPP

#include "lookup.hpp"

#include <cstdint>
#include <optional>
#include <string_view>

namespace ulsp::analysis::resolve {

/// The full names of the file of `lookup`, which outlives it.
class PackagePaths {
public:
    explicit PackagePaths(Lookup& lookup) : in_(lookup) {}

    /// What `name` is behind `path`, both as written at Lookup::at_: of the package `path` is, or
    /// a member of the type it names. Parked: of a package that is not here, whatever is called
    /// so in another one. None: no such path, or something in view has its first name.
    Outcome member(std::string_view path, std::string_view name, extract::RefContext context,
                   std::uint32_t enclosing);

    /// The type the whole of `path` is, in the same way.
    Outcome type(std::string_view path, std::uint32_t enclosing);

    /// The type `name` behind `path`, proven: `p1.Base`, or `Outer.Inner` of a class in view. What
    /// a class is built on, an extension is of, a value has.
    std::optional<SymRef> base(std::string_view path, std::string_view name,
                               std::uint32_t enclosing);

private:
    /// What the files of `package` declare at their top as `name`.
    Outcome declared(std::string_view package, std::string_view name, extract::RefContext context);
    /// A type called `root` or, where a value may stand, a variable, which hides a package.
    bool in_view(std::string_view root, extract::RefContext context, std::uint32_t enclosing);
    /// `root` is written just before at_ as a name of its own, which no local or parameter has:
    /// extraction leaves those out.
    bool read_here(std::string_view root) const;

    Lookup& in_;
};

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_SRC_RESOLVE_PACKAGE_PATHS_HPP
