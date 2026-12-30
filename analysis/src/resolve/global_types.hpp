// The types TypeScript declares for every file, in parts: `declare global { interface Window { h:
// Hooks } }` of one file and `interface Window { sha: string }` of a script are one type. And
// `window`, an object of it that the browser gives and no file declares.
#ifndef ULSP_ANALYSIS_SRC_RESOLVE_GLOBAL_TYPES_HPP
#define ULSP_ANALYSIS_SRC_RESOLVE_GLOBAL_TYPES_HPP

#include "lookup.hpp"

#include <cstdint>
#include <string_view>

namespace ulsp::analysis::resolve {

class GlobalTypes {
public:
    /// The type of `window` (TypeIn::type): the global `Window`, whatever a file calls so.
    static constexpr std::string_view kOfWindow = "global:Window";

    explicit GlobalTypes(Lookup& lookup) : lookup_(lookup) {}

    /// `name`, which the file binds nowhere but maybe by an import, is the browser's `window`.
    bool window(std::string_view name, std::uint32_t enclosing);
    /// What `name` is in the parts of the type `in`; none where it is no such type. Certain where
    /// one part has it, of a `declare global`: a script may be of another program.
    Outcome member(const TypeIn& in, std::string_view name, extract::RefContext context);

private:
    /// `elsewhere`: a script's, or of all the files of another project, which may be another
    /// program's.
    enum class Part : std::uint8_t { no, elsewhere, of_all };
    Part part(SymRef type) const;

    Lookup& lookup_;
};

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_SRC_RESOLVE_GLOBAL_TYPES_HPP
