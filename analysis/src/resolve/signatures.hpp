// Which of the signatures of a TypeScript function a call means: `pick('a')` that of `pick(at:
// string): Row` and not that of `pick(at: number): Desk`. The compiler takes the first, in the
// order they are written, that the arguments fit. What is told of both is what is written
// (extract::kPasses, extract/typescript_accepts.hpp), so of each signature it is known that it
// fits, that it does not, or neither; and only what is known decides.
#ifndef ULSP_ANALYSIS_SRC_RESOLVE_SIGNATURES_HPP
#define ULSP_ANALYSIS_SRC_RESOLVE_SIGNATURES_HPP

#include "outcome.hpp"

#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace ulsp::analysis::resolve {

class Lookup;

class Signatures {
public:
    explicit Signatures(Lookup& lookup) : in_(lookup) {}

    /// What a call of `callee` gives, a step of a path or the callee of a hint, whose arguments
    /// `passed` tells (extract::Called). `on`: the type whose method it is; null for none.
    std::optional<TypeIn> given(const Outcome& callee, std::optional<std::string_view> passed,
                                const TypeIn* on = nullptr);

    /// Those of `targets`, all the signatures of one function, that such a call may mean.
    std::vector<SymRef> meant(std::span<const SymRef> targets,
                              std::optional<std::string_view> passed);

private:
    /// The same for the arguments of one call, `'a';n`.
    void of_one(std::span<const SymRef> targets, std::string_view passed, std::vector<SymRef>& out);

    Lookup& in_;
};

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_SRC_RESOLVE_SIGNATURES_HPP
