// What an ECMAScript import takes from no file: `import { serve } from "bun"` of what a
// `declare module "bun" { }` declares, in as many files as say so, and `import A = B.C`, which
// gives a namespace another name.
#ifndef ULSP_ANALYSIS_SRC_RESOLVE_AMBIENT_MODULES_HPP
#define ULSP_ANALYSIS_SRC_RESOLVE_AMBIENT_MODULES_HPP

#include "lookup.hpp"

#include <cstdint>
#include <string_view>

namespace ulsp::analysis::resolve {

class AmbientModules {
public:
    explicit AmbientModules(Lookup& lookup) : lookup_(lookup) {}

    /// What `bound` is, which import `row` binds and names no file; none: nothing here.
    Outcome named(std::uint32_t row, Sid bound, extract::RefContext context,
                  std::uint32_t enclosing);
    /// Its member `name`.
    Outcome member(std::uint32_t row, Sid bound, std::string_view name, extract::RefContext context,
                   std::uint32_t enclosing);

private:
    /// What the blocks of the module `path` begins with declare as `path` and `name`: `bun` and
    /// `serve`, `bun.Spawn` and `Readable`.
    Outcome declared(std::string_view path, std::string_view name, extract::RefContext context);
    /// The namespace that import `row` gives another name; "" for any other import.
    std::string_view alias(std::uint32_t row) const;
    /// What `path` and `name` are where the alias stands.
    Outcome through(std::string_view path, std::string_view name, extract::RefContext context,
                    std::uint32_t enclosing);

    Lookup& lookup_;
};

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_SRC_RESOLVE_AMBIENT_MODULES_HPP
