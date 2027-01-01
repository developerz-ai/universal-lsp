// What a value is that another module made, whichever way the import of it is spelled: `repo`
// after `export const repo = new Repo()` is a Repo, for the file that writes it says so. The one
// that imports the name knows of no more than the name.
#ifndef ULSP_ANALYSIS_SRC_RESOLVE_IMPORTED_VALUES_HPP
#define ULSP_ANALYSIS_SRC_RESOLVE_IMPORTED_VALUES_HPP

#include "outcome.hpp"
#include "workspace.hpp"

#include <optional>
#include <span>
#include <string_view>

namespace ulsp::analysis::resolve {

class Lookup;

class ImportedValues {
public:
    explicit ImportedValues(Lookup& lookup) : in_(lookup) {}

    /// ECMAScript: the type of the value that an import binds the name `at.type` to, where
    /// `repo . find()` starts. nullopt: no import binds it, or a class, a function or a module, or
    /// its type is not told.
    std::optional<TypeIn> named(const TypeIn& at);

    /// The type of what `value` holds for good; nullopt also of what is no variable.
    std::optional<TypeIn> held(SymRef value);

    /// ECMAScript: member `name` that is written in the object `value`, as `find` is in
    /// `const api = { find() {} }`.
    Outcome written_in(SymRef value, std::string_view name, extract::RefContext context);

    /// Member `name` of what the one of `files` makes and hands on (made()); parked: untold.
    Outcome of_made(std::span<const FileId> files, bool by_default, std::string_view name,
                    extract::RefContext context);

private:
    /// The type of what the one of `files` makes and hands on without a name (extract::made_of):
    /// `by_default`, as `export default new Repo()` does, or as `module.exports` alone.
    std::optional<TypeIn> made(std::span<const FileId> files, bool by_default);
    /// named(), in the file that has the import.
    std::optional<TypeIn> bound(Sid name, const TypeIn& at);
    /// A variable that is what it is declared with, whoever reads it. A function's type is what a
    /// call of it gives, and JavaScript's `let` holds what it was given last.
    bool lasts(SymRef value) const;
    /// The class that `type` names is proven, or it is written in place.
    bool known(const TypeIn& type);

    Lookup& in_;
};

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_SRC_RESOLVE_IMPORTED_VALUES_HPP
