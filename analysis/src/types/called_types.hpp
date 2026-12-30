// The types that calls of functions of another file give, each with what that very call passes: the
// term of `repo.find('a')` is named `find;'a'()` once all is solved (extract::kPasses), and that of
// `repo.find(1)` `find;=1()`. Before that they are one term, which two values may both have.
#ifndef ULSP_ANALYSIS_SRC_TYPES_CALLED_TYPES_HPP
#define ULSP_ANALYSIS_SRC_TYPES_CALLED_TYPES_HPP

#include "analysis/types/solver.hpp"

#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::analysis::types::detail {

/// `;'a'|n` for calls that pass these; nullopt for more ways than are told apart. `array`: the type
/// that a list has in the language.
std::optional<std::string> marks_of(const TypeStore& store, std::string_view array,
                                    std::span<const PassedArguments::Arguments> calls);

/// `step`, a call or what one takes, `find()` and `on(1)`, with `marks` behind its name.
std::string marked(std::string_view step, std::string_view marks);

class CalledTypes {
public:
    /// Reads what `solver` has solved, by constraints that are all decided.
    CalledTypes(TypeStore& store, const Solver& solver, std::string_view array);

    /// The type `origin` has, named so where all it got it by are such calls, and so is each step
    /// that it goes through.
    TermId of(TermId origin) { return named(store_.shallow(origin), origin, 0); }

private:
    TermId named(TermId type, TermId origin, int depth);
    /// The receiver of `type`, a member of another file's type, as `reason` read it.
    TermId receiver(TermId type, std::uint32_t reason, int depth);
    std::span<const PassedArguments::Came> came_to(TermId origin);

    /// No deeper than a path is (Solver::foreign).
    static constexpr int kDeepest = 12;

    TypeStore& store_;
    const Solver& solver_;
    std::string_view array_;
    std::vector<PassedArguments::Came> came_; // by the variable that it is one with now
    FlatMap<VarId, TermId> known_;
};

} // namespace ulsp::analysis::types::detail

#endif // ULSP_ANALYSIS_SRC_TYPES_CALLED_TYPES_HPP
