#ifndef ULSP_ANALYSIS_SRC_RESOLVE_WORK_COUNT_HPP
#define ULSP_ANALYSIS_SRC_RESOLVE_WORK_COUNT_HPP

#include "analysis/parse/time_limit.hpp"

#include <cstdint>

namespace ulsp::analysis::resolve {

/// The definitions lookups have looked at (ResolveStats::candidates_examined). Counting is
/// also where a lookup stops: past the time its file has it throws core::Cancelled
/// (parse::TimeLimit), for Resolver::resolve_file() to catch. So whatever one reference can
/// make a lookup do as often as the file is long is counted, or is a step().
class WorkCount {
public:
    WorkCount& operator+=(std::uint64_t n) {
        count_ += n;
        pass(n);
        return *this;
    }

    WorkCount& operator++() { return *this += 1; }

    /// Work that looks at no definition: a class or a namespace asked, two compared.
    void step() { pass(1); }

    std::uint64_t value() const noexcept { return count_; }

private:
    void pass(std::uint64_t n) {
        constexpr std::uint64_t between_looks = 64; // a look costs more than a definition
        since_look_ += n;
        if (since_look_ >= between_looks) {
            since_look_ = 0;
            parse::TimeLimit::check();
        }
    }

    std::uint64_t count_ = 0;
    std::uint64_t since_look_ = 0;
};

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_SRC_RESOLVE_WORK_COUNT_HPP
