// Library types that hand on one of their arguments (the plugin's `types.wrappers`): what a
// member, `?`, `await`, a loop or a pattern gives of an `Option<Row>`. Of the library alone: a
// type of the workspace called `Option` answers for itself, and one that is another name for
// the library's (`type Result<T> = std::result::Result<T, Error>;`) is followed to it.
#ifndef ULSP_ANALYSIS_SRC_RESOLVE_WRAPPERS_HPP
#define ULSP_ANALYSIS_SRC_RESOLVE_WRAPPERS_HPP

#include "analysis/types/rules.hpp"
#include "outcome.hpp"

#include <optional>
#include <string_view>

namespace ulsp::analysis::resolve {

class Lookup;

class Wrappers {
public:
    explicit Wrappers(Lookup& lookup) : lookup_(lookup) {}

    /// The type at the head of `hint`, read where `where` is.
    static TypeIn read(std::string_view hint, TypeIn where);

    /// What `step` of a member path gives on `in`; nullopt inside: nothing here tells.
    /// nullopt: `in` is no such type, and `step` a member of it.
    std::optional<std::optional<TypeIn>> step(const TypeIn& in, std::string_view step);

    /// The type that has member `name` of a value of type `in`: `Row` for an `Arc<Row>`, else
    /// `in`. nullopt: the library's own, or not told.
    std::optional<TypeIn> holder(TypeIn in, std::string_view name, bool called);

    /// What `in` hands on (TypeIn::argument).
    std::optional<TypeIn> argument(const TypeIn& in);

private:
    struct Opened {
        const types::WrapperRule* rule = nullptr;
        TypeIn in;
    };

    /// `in` as the library type it names, through aliases; nullopt: none.
    std::optional<Opened> open(TypeIn in);
    std::optional<std::optional<TypeIn>> gives(const types::WrapperRule& rule, const TypeIn& type,
                                               std::string_view step);
    /// The workspace writes a `name` for the type itself (`impl Port for Arc<Repo>`).
    bool extended(const TypeIn& in, std::string_view name);

    Lookup& lookup_;
};

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_SRC_RESOLVE_WRAPPERS_HPP
