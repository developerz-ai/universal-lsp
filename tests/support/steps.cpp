#include "steps.hpp"

#include <limits>

namespace ulsp::test {
namespace {

constexpr std::uint64_t never = std::numeric_limits<std::uint64_t>::max();

// Constant-initialised: a counted source may run before main.
constinit thread_local std::uint64_t t_steps = 0;
constinit thread_local std::uint64_t t_act_at = never;
constinit thread_local const AtStep* t_act = nullptr;

} // namespace

std::uint64_t steps() noexcept {
    return t_steps;
}

AtStep::AtStep(std::uint64_t after, std::function<void()> act) : act_(std::move(act)) {
    t_act = this;
    t_act_at = t_steps + after;
}

AtStep::~AtStep() {
    t_act_at = never;
    t_act = nullptr;
}

} // namespace ulsp::test

// What the compiler calls at the start of each basic block of a counted source.
// NOLINTNEXTLINE(bugprone-reserved-identifier,cert-dcl37-c,cert-dcl51-cpp,readability-identifier-naming)
extern "C" void __sanitizer_cov_trace_pc();

// NOLINTNEXTLINE(bugprone-reserved-identifier,cert-dcl37-c,cert-dcl51-cpp,readability-identifier-naming)
void __sanitizer_cov_trace_pc() {
    using namespace ulsp::test;
    if (++t_steps == t_act_at) {
        t_act->run();
    }
}
