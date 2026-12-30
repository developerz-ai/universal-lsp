// What a function takes and what the one given to it is called with: `c` of
// `app.get("/", (c) => c.text("x"))` is what `get` says it calls its second argument with.
// TypeScript's parameter lists say it (Defs::parameters), and this follows them: through the type
// of a member that holds a function, the names a type has, one of several, an interface with call
// signatures, and to what `Listen<Row>` is given first. Where two signatures that a call may mean
// say two things, or one that nobody can read, there is no answer.
#ifndef ULSP_ANALYSIS_SRC_RESOLVE_FUNCTION_TYPES_HPP
#define ULSP_ANALYSIS_SRC_RESOLVE_FUNCTION_TYPES_HPP

#include "outcome.hpp"

#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

namespace ulsp::analysis::resolve {

class Lookup;

/// One question; another needs another of these.
class FunctionTypes {
public:
    explicit FunctionTypes(Lookup& lookup) : in_(lookup) {}

    /// What parameter `at` of a function takes, of whose signatures `targets` are all. `on`: the
    /// type whose method it is; null for none.
    std::optional<TypeIn> taken(std::span<const SymRef> targets, std::uint32_t at,
                                const TypeIn* on = nullptr);

    /// Whether `found` is several functions of one name of which a call means one: whichever, for
    /// nothing says what the call passes. As sure as one alone is that they are all.
    bool overloads(const Outcome& found) const;
    /// What a call gives that means one of `targets`, or what their class inherits beside them:
    /// the type that each of them gives. `on`: the type whose methods they are; null for none.
    std::optional<TypeIn> given(std::span<const SymRef> targets, const TypeIn* on = nullptr);
    /// The same of a call `kit()` of the bare name in definition `enclosing`. Kotlin goes on from a
    /// class whose methods do not take it to the functions outside, so those have a say too, but
    /// for an extension of another type.
    std::optional<TypeIn> given_bare(std::span<const SymRef> targets, std::string_view name,
                                     std::uint32_t enclosing);

    /// What a function of type `type` is called with as its parameter `at`.
    std::optional<TypeIn> called_with(const TypeIn& type, std::uint32_t at) {
        return of(type, at, 0).type;
    }

private:
    /// What one type says of the parameter. `told` without a type: it is no function, or has no
    /// such parameter, and another says what there is.
    struct Said {
        bool told = false;
        std::optional<TypeIn> type{};
    };

    Said of(const TypeIn& type, std::uint32_t at, int depth);
    /// `given`: a TypeIn of `definition`, with what it is given first.
    Said of_definition(SymRef definition, const TypeIn& given, std::uint32_t at, int depth);
    Said of_function(SymRef function, std::uint32_t at, const TypeIn* on);
    /// Of a parameter list without its brackets, as `where` reads it.
    Said in_list(std::string_view list, std::uint32_t at, const TypeIn& where);
    /// The type `spelled` in it; kGivenArgument is what `where` is given.
    Said read(std::string_view spelled, const TypeIn& where);
    Said both(Said a, const Said& b);
    /// `a`, where `b` is the same type.
    std::optional<TypeIn> same(TypeIn a, const TypeIn& b);
    std::optional<SymRef> definition(const TypeIn& type);

    /// No deeper, and no more types looked at, than anybody writes: what one of several leads to
    /// may be several again, or the first of them.
    static constexpr int kDeepest = 8;
    static constexpr int kMostAsked = 64;

    Lookup& in_;
    int asked_ = 0;
};

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_SRC_RESOLVE_FUNCTION_TYPES_HPP
