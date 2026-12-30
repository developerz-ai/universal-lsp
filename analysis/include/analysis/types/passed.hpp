// What the calls of a TypeScript file pass to functions that another file has, or that have several
// signatures here. What such a call gives is the resolver's to say, and which signature it means
// too (extract::kPasses). A term is one of its kind: `repo.find('a')` and `repo.find(1)` give the
// same one. Which of the two a value came from say the constraints that its variable got it by.
// Only noted here while the types are solved, and read once they are (src/types/called_types.hpp).
#ifndef ULSP_ANALYSIS_TYPES_PASSED_HPP
#define ULSP_ANALYSIS_TYPES_PASSED_HPP

#include <tree_sitter/api.h>

#include <cstdint>
#include <limits>
#include <span>
#include <vector>

namespace ulsp::analysis::types {

class PassedArguments {
public:
    /// A constraint that is a call, or the read of what one takes. The types of the arguments are
    /// `count` of types() from `first` on; none where they were not read yet.
    struct Call {
        std::uint32_t constraint;
        TSNode node;
        std::uint32_t first;
        std::uint32_t count;
    };

    /// The term `result` is what constraint `call` gives, or takes.
    struct Made {
        std::uint32_t result;
        std::uint32_t call;
    };

    /// `variable` got `term` by constraint `reason`.
    struct Came {
        std::uint32_t variable;
        std::uint32_t term;
        std::uint32_t reason;
    };

    static constexpr std::uint32_t kNoCall = std::numeric_limits<std::uint32_t>::max();

    /// The file is a TypeScript one: from now on this is kept. Of any other nothing is.
    void keep() noexcept { kept_ = true; }

    bool kept() const noexcept { return kept_; }

    /// `constraint` was just made for the call `node`, with arguments of these types.
    void calls(std::uint32_t constraint, TSNode node, std::span<const std::uint32_t> types) {
        if (kept_) {
            calls_.push_back({.constraint = constraint,
                              .node = node,
                              .first = static_cast<std::uint32_t>(types_.size()),
                              .count = static_cast<std::uint32_t>(types.size())});
            types_.insert(types_.end(), types.begin(), types.end());
        }
    }

    void gives(std::uint32_t result, std::uint32_t call) {
        if (kept_) {
            made_.push_back({.result = result, .call = call});
        }
    }

    /// `result` is what a call gives of which nothing is told.
    void gives_any(std::uint32_t result) { gives(result, kNoCall); }

    void comes(std::uint32_t variable, std::uint32_t term, std::uint32_t reason) {
        if (kept_) {
            came_.push_back({.variable = variable, .term = term, .reason = reason});
        }
    }

    const std::vector<Call>& calls() const noexcept { return calls_; } // in the order of the log

    const std::vector<Made>& made() const noexcept { return made_; }

    const std::vector<Came>& came() const noexcept { return came_; }

    std::span<const std::uint32_t> types(const Call& call) const {
        return std::span(types_).subspan(call.first, call.count);
    }

private:
    bool kept_ = false;
    std::vector<Call> calls_;
    std::vector<std::uint32_t> types_;
    std::vector<Made> made_;
    std::vector<Came> came_;
};

} // namespace ulsp::analysis::types

#endif // ULSP_ANALYSIS_TYPES_PASSED_HPP
