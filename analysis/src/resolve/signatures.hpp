// What a call gives that may mean one of several functions of a name. First which of them can be
// meant. In TypeScript the arguments say it: `pick('a')` means `pick(at: string): Row` and not
// `pick(at: number): Desk`, the first that they fit in the order the signatures are written, but
// that one with a `pick(at: 'a')` comes before all that have no such parameter. What is told of
// both is what is written (extract::kPasses, extract/typescript_accepts.hpp), so of each it is
// known that it fits, that it does not, or neither, and only what is known decides. In the other
// languages a hint does not say what its call passes: any of them, and what a class inherits beside
// its own. Then what those give: one type, or nothing is told.
#ifndef ULSP_ANALYSIS_SRC_RESOLVE_SIGNATURES_HPP
#define ULSP_ANALYSIS_SRC_RESOLVE_SIGNATURES_HPP

#include "outcome.hpp"
#include "tri.hpp"

#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace ulsp::analysis::resolve {

class Lookup;

class Signatures {
public:
    explicit Signatures(Lookup& lookup) : in_(lookup) {}

    /// Whether `callee` is several functions of one name, of which a call means one. As sure as one
    /// alone is that they are all.
    bool several(const Outcome& callee) const;

    /// What a call gives that means one of `targets`: the type of each of those that it can mean.
    /// `passed` tells its arguments (extract::Called). `on`: the type whose methods they are; null
    /// for none.
    std::optional<TypeIn> given(std::span<const SymRef> targets,
                                std::optional<std::string_view> passed, const TypeIn* on = nullptr);

    /// The same of a call of the bare name, `kit()` or `pick;'a'()`, in definition `enclosing`.
    /// `callee`: what the name means there. Kotlin goes on from a class whose methods do not take
    /// it to the functions outside, so those have a say too, but for an extension of another type.
    std::optional<TypeIn> given_bare(const Outcome& callee, std::string_view call,
                                     std::uint32_t enclosing);

    /// Those of `targets`, all the signatures of one function, that a call passing `passed` may
    /// mean: all where nothing is told.
    std::vector<SymRef> meant(std::span<const SymRef> targets,
                              std::optional<std::string_view> passed);

private:
    /// The same with what their class has beside them, and without what the call cannot name.
    std::vector<SymRef> can_mean(std::span<const SymRef> targets,
                                 std::optional<std::string_view> passed, const TypeIn* on);

    /// One that a call may mean: what it accepts, where that is told, and whether the compiler asks
    /// it before those that are written above it.
    struct Signature {
        SymRef of;
        std::optional<std::string_view> accepts;
        Tri first = Tri::no;
    };

    /// `targets`, as they are written, in the order in which the compiler asks them.
    std::vector<Signature> as_asked(std::span<const SymRef> targets) const;
    /// meant() for the arguments of one call, `'a';n`.
    void of_one(std::span<const Signature> all, std::string_view passed, std::vector<SymRef>& out);
    /// TypeScript, JavaScript: `find: Finder` and `get find()` beside `find()`. What a call of it
    /// gives is not the type it has.
    bool holds_function(SymRef target) const;
    bool script(SymRef target) const;

    Lookup& in_;
};

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_SRC_RESOLVE_SIGNATURES_HPP
