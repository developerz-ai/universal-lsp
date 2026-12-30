// What the calls of a TypeScript file pass to functions that another file has, or that have several
// signatures here. What such a call gives is the resolver's to say, and which signature it means
// too (extract::kPasses). A term is one of its kind: `repo.find('a')` and `repo.find(1)` give the
// same one. Which of the two a value came from say the constraints that its variable got it by
// (src/types/called_types.hpp); where those do not, either may be meant.
#ifndef ULSP_ANALYSIS_TYPES_PASSED_HPP
#define ULSP_ANALYSIS_TYPES_PASSED_HPP

#include "analysis/support/strings.hpp"

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace ulsp::analysis::types {

class PassedArguments {
public:
    /// One argument: a mark of extract::kPasses, or empty and the term whose type tells it when all
    /// is solved.
    struct Argument {
        std::string mark;
        std::uint32_t type = 0;
    };

    using Arguments = std::vector<Argument>;

    /// `variable` got `term` by constraint `reason`.
    struct Came {
        std::uint32_t variable;
        std::uint32_t term;
        std::uint32_t reason;
    };

    /// The file is a script: from now on it is kept what its calls pass. In any other language
    /// nothing is.
    void keep() noexcept { kept_ = true; }

    /// Constraint `call`, a call or the read of what one takes, passes `arguments`.
    void passes(std::uint32_t call, Arguments arguments) {
        by_call_.emplace(call, std::move(arguments));
    }

    /// Constraint `call` came to the term `result`: what the call gives, or takes.
    void gives(std::uint32_t result, std::uint32_t call);

    /// `result` is what a call gives of which nothing is told.
    void gives_any(std::uint32_t result) { given(result, nullptr); }

    /// `result` is another term for what `of` is, a type parameter of it solved.
    void also(std::uint32_t result, std::uint32_t of);

    void comes(std::uint32_t variable, std::uint32_t term, std::uint32_t reason) {
        if (kept_) {
            came_.push_back({.variable = variable, .term = term, .reason = reason});
        }
    }

    const std::vector<Came>& came() const noexcept { return came_; }

    /// What constraint `call` passes, if `result` is what it gives; null: not told.
    const Arguments* passed_for(std::uint32_t result, std::uint32_t call) const;
    /// What each call passes that gives `result`; empty where that is not told of one of them.
    const std::vector<Arguments>& of(std::uint32_t result) const;

private:
    struct Calls {
        bool told = true;
        std::vector<Arguments> all;
    };

    void given(std::uint32_t result, const Arguments* arguments);

    bool kept_ = false;
    FlatMap<std::uint32_t, Arguments> by_call_;
    FlatMap<std::uint32_t, std::uint32_t> made_; // by the call
    FlatMap<std::uint32_t, Calls> by_result_;
    std::vector<Came> came_;
};

} // namespace ulsp::analysis::types

#endif // ULSP_ANALYSIS_TYPES_PASSED_HPP
