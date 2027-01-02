// The types that calls of functions of another file give, each named by what its call passes: the
// term of `repo.find('a')` is `find;'a'()` once all is solved (extract::kPasses), and that of
// `repo.find(1)` `find;n()`. Before that they are one term, which one variable may get by both.
#ifndef ULSP_ANALYSIS_SRC_TYPES_CALLED_TYPES_HPP
#define ULSP_ANALYSIS_SRC_TYPES_CALLED_TYPES_HPP

#include "analysis/types/solver.hpp"

#include <cstddef>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::analysis::types::detail {

class CalledTypes {
public:
    /// Reads what `solver` has solved, and gives each such term the name that says what all calls
    /// pass that give it: from now on Solver::zonk() gives that. In a file that keeps nothing of
    /// its calls (PassedArguments) nothing changes. `array`: the type of a list.
    CalledTypes(TypeStore& store, Solver& solver, std::string_view array, std::string_view source);

    /// `type`, which Solver::zonk() gave for `origin`, where the calls are known that this very
    /// value came by: named by those alone.
    TermId of(TermId origin, TermId type);

private:
    using Came = PassedArguments::Came;

    /// What the calls of one function pass, by what is written: `'a';n` of ten calls once.
    class Ways {
    public:
        void add(std::string_view way);

        /// Whether it can be told: of a function that is called in many ways it is not, and what
        /// the rest of its calls pass changes nothing.
        bool told() const { return told_; }

        const std::vector<std::string>& all() const noexcept { return ways_; }

    private:
        std::vector<std::string> ways_; // sorted
        bool told_ = true;
    };

    /// What the arguments of constraint `call` are, `'a';n`; kNotTold. Read once: it is asked for
    /// the term that the call gives, and for each value that came by it.
    const std::string& passed(std::uint32_t call);
    std::string arguments(const PassedArguments::Call& call);
    /// Of its arguments. What a function in them is called with is asked before all of them are
    /// read (Expected::taken_by): the types are then those that the call itself was noted with.
    std::span<const TermId> types(const PassedArguments::Call& call);
    std::string mark(TSNode argument, TermId type) const;
    /// The name of `t` for calls that pass one of `ways`.
    Sym named(const Term& t, const Ways& ways);

    TermId named(TermId type, TermId origin, int depth);
    /// The receiver of `type`, a member of another file's type, as `reason` read it.
    TermId receiver(TermId type, std::uint32_t reason, int depth);
    std::span<const Came> came_to(TermId origin);
    /// Whether `type` is of the kind that a call of another file's function gives: `came_` has no
    /// other, and most values of a file are none.
    bool may_be_given(TermId type) const;

    /// No deeper than a path is (Solver::foreign).
    static constexpr int kDeepest = 12;

    TypeStore& store_;
    Solver& solver_;
    std::string_view array_;
    std::string_view source_;
    std::vector<PassedArguments::Made> made_; // by the term, then by the call
    std::vector<Came> came_;                  // by the variable that it is one with now
    FlatMap<VarId, TermId> known_;
    FlatMap<std::uint32_t, std::string> passed_; // by the constraint
    /// The place in PassedArguments::calls() of each call with types, by the id of its node; none
    /// before types() had to look.
    std::optional<FlatMap<const void*, std::size_t>> typed_;
};

} // namespace ulsp::analysis::types::detail

#endif // ULSP_ANALYSIS_SRC_TYPES_CALLED_TYPES_HPP
