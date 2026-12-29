#pragma once
// How much code runs, counted: the basic blocks this thread enters in the libraries a suite names
// to ulsp_count_steps() (tests/CMakeLists.txt). The same input takes the same steps on a busy
// machine and on an idle one, so a bound on them says something of the code alone, where one on a
// clock, processor time included, also says who else was running. Nothing in the code under test
// takes part: a loop somebody adds is counted like the rest, in a new source too.
//
// Another library's work is not counted: a loop of the C library (memchr) is one step, one of
// graph-lite or of the engine none.

#include <cstdint>
#include <functional>
#include <limits>
#include <utility>

namespace ulsp::test {

/// The steps this thread has taken.
std::uint64_t steps() noexcept;

/// While one is there, tell_growth() hears of each step of this thread.
class Measured {
public:
    Measured() noexcept;
    ~Measured();
    Measured(const Measured&) = delete;
    Measured& operator=(const Measured&) = delete;
    Measured(Measured&&) = delete;
    Measured& operator=(Measured&&) = delete;
};

/// The steps one call of `run` takes.
template <class Run>
std::uint64_t steps_of(Run&& run) {
    const Measured measured;
    const std::uint64_t before = steps();
    std::forward<Run>(run)();
    return steps() - before;
}

/// The most growth() of linear work: the maps things are looked up in get deeper.
inline constexpr double linear = 12;

/// Says on stderr which functions take more than `linear` times the steps in `cost(8 * n)` that
/// they take in `cost(n)`, those with the most first: what to look at when growth() is too much.
/// Of steps_of() alone, and on Linux alone, where `nm` names them.
void tell_growth(const std::function<void(int)>& cost, int n);

/// How many times the steps of `cost(n)` those of `cost(8 * n)` are: 8 when the work is linear, 64
/// when each thing is compared with every other. Infinite when nothing was counted, so that a
/// library missing from ulsp_count_steps() is no pass. `cost(n)` runs once before it counts: what
/// a process does the first time, as loading a grammar, is no part of either, and would hide the
/// growth of a test that runs alone. Past `linear` it runs both again, for tell_growth().
template <class Cost>
double growth(const Cost& cost, int n) {
    (void)cost(n);
    const std::uint64_t few = cost(n);
    const std::uint64_t many = cost(8 * n);
    const double out = few == 0 ? std::numeric_limits<double>::infinity()
                                : static_cast<double>(many) / static_cast<double>(few);
    if (few != 0 && out > linear) {
        tell_growth([&](int size) { (void)cost(size); }, n);
    }
    return out;
}

/// Runs `act` on this thread as it takes its `after`th step from now: in the middle of the code
/// under test, at the same place every time. Once at most, and not after this is gone; one a
/// thread.
class AtStep {
public:
    AtStep(std::uint64_t after, std::function<void()> act);
    ~AtStep();
    AtStep(const AtStep&) = delete;
    AtStep& operator=(const AtStep&) = delete;
    AtStep(AtStep&&) = delete;
    AtStep& operator=(AtStep&&) = delete;

    void run() const { act_(); }

private:
    std::function<void()> act_;
};

} // namespace ulsp::test
