#include "steps.hpp"

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#ifdef __linux__
#include <unistd.h>
#endif

namespace ulsp::test {
namespace {

using Address = std::uintptr_t;
using Places = std::unordered_map<Address, std::uint64_t>; // the steps at each

constexpr std::uint64_t never = std::numeric_limits<std::uint64_t>::max();

// Constant-initialised: a counted source may run before main.
constinit thread_local std::uint64_t t_steps = 0;
constinit thread_local std::uint64_t t_act_at = never;
constinit thread_local const AtStep* t_act = nullptr;
constinit thread_local Places* t_places = nullptr; // of tell_growth()
constinit thread_local Places* t_heard = nullptr;  // the same while a Measured is there

} // namespace

std::uint64_t steps() noexcept {
    return t_steps;
}

Measured::Measured() noexcept {
    t_heard = t_places;
}

Measured::~Measured() {
    t_heard = nullptr;
}

AtStep::AtStep(std::uint64_t after, std::function<void()> act) : act_(std::move(act)) {
    t_act = this;
    t_act_at = t_steps + after;
}

AtStep::~AtStep() {
    t_act_at = never;
    t_act = nullptr;
}

#ifdef __linux__
namespace {

/// The functions of this program by where they are in it, also those that only one file knows.
std::map<Address, std::string> functions() {
    std::map<Address, std::string> out;
    // By the number of this process: a shell reads the line, and a path may have a quote in it.
    const auto program = "/proc/" + std::to_string(getpid()) + "/exe";
    const std::unique_ptr<FILE, int (*)(FILE*)> nm(
        popen(("nm -C --defined-only " + program).c_str(), "r"), pclose);
    std::array<char, 4096> line{}; // `00000000001a2b30 t ulsp::indexer::of(int)`
    while (nm && std::fgets(line.data(), line.size(), nm.get()) != nullptr) {
        char* rest = nullptr;
        const auto at = std::strtoull(line.data(), &rest, 16);
        const std::string_view said(rest);
        if (rest - line.data() == 16 && said.size() > 4 &&
            std::string_view("tTwW").find(said[1]) != std::string_view::npos) {
            out.emplace(at, said.substr(3, said.find('\n') - 3));
        }
    }
    return out;
}

std::map<std::string, std::uint64_t> by_function(const Places& places,
                                                 const std::map<Address, std::string>& known) {
    std::map<std::string, std::uint64_t> out;
    // Where the program was loaded: one function of it is known from both sides.
    const auto itself = std::ranges::find(known, "ulsp::test::steps()",
                                          &std::pair<const Address, std::string>::second);
    if (itself == known.end()) {
        return out;
    }
    const auto loaded = reinterpret_cast<Address>(&steps) - itself->first;
    for (const auto& [place, count] : places) {
        const auto after = known.upper_bound(place - loaded);
        out[after == known.begin() ? "?" : std::prev(after)->second] += count;
    }
    return out;
}

/// While one is there, what a Measured hears is kept in `places`. Not longer, also where what is
/// measured throws: a later test of this thread would write to places that are gone.
class Hearing {
public:
    explicit Hearing(Places& places) noexcept { t_places = &places; }

    ~Hearing() { t_places = nullptr; }

    Hearing(const Hearing&) = delete;
    Hearing& operator=(const Hearing&) = delete;
    Hearing(Hearing&&) = delete;
    Hearing& operator=(Hearing&&) = delete;
};

} // namespace

void tell_growth(const std::function<void(int)>& cost, int n) {
    const auto heard = [&](int size) {
        Places places;
        const Hearing hearing(places);
        cost(size);
        return places;
    };
    const auto few = heard(n);
    const auto many = heard(8 * n);
    const auto known = functions();
    auto before = by_function(few, known);
    std::vector<std::pair<std::uint64_t, std::string>> grown;
    std::uint64_t all = 0;
    for (const auto& [name, count] : by_function(many, known)) {
        all += count;
        if (static_cast<double>(count) > linear * static_cast<double>(before[name])) {
            grown.emplace_back(count, name);
        }
    }
    std::ranges::sort(grown, std::greater{});
    std::cerr << "of " << all << " steps at " << 8 * n << ", those of functions that take over "
              << linear << " times what they take at " << n << ":\n";
    for (std::size_t i = 0; i < grown.size() && i < 12; ++i) {
        const auto& [count, name] = grown[i];
        std::cerr << "  " << count << ", " << before[name] << " before: " << name.substr(0, 300)
                  << '\n';
    }
}
#else
void tell_growth(const std::function<void(int)>& /*cost*/, int /*n*/) {}
#endif

} // namespace ulsp::test

// What the compiler calls at the start of each basic block of a counted source.
// NOLINTNEXTLINE(bugprone-reserved-identifier,cert-dcl37-c,cert-dcl51-cpp,readability-identifier-naming)
extern "C" void __sanitizer_cov_trace_pc();

namespace {

// Keep map bookkeeping out of the callback's hot path. Clear the pointer before calling any
// library code: even a standard library template may have come from a counted object.
[[gnu::cold, gnu::noinline]] void record_step(ulsp::test::Address from) {
    using namespace ulsp::test;
    auto* const heard = t_heard;
    t_heard = nullptr;
    ++(*heard)[from];
    t_heard = heard;
}

} // namespace

// The GCC Debug build otherwise runs an unoptimised call at every counted block. Optimise only
// the recorder, not the instrumented sources whose blocks the tests measure.
#if defined(__GNUC__) && !defined(__clang__)
[[gnu::optimize("O2")]]
#endif
// NOLINTNEXTLINE(bugprone-reserved-identifier,cert-dcl37-c,cert-dcl51-cpp,readability-identifier-naming)
void __sanitizer_cov_trace_pc() {
    using namespace ulsp::test;
    if (++t_steps == t_act_at) {
        t_act->run();
    }
    if (t_heard != nullptr) [[unlikely]] {
        record_step(reinterpret_cast<Address>(__builtin_return_address(0)));
    }
}
