// A runaway callback resolves to "unknown" within its budget and the state
// stays usable (docs/spec.md §7). The budget counts VM instructions, not time,
// so these tests need no clock: a hang would be the failure.
#include "engine/plugin/lua_state.hpp"
#include "plugin_fixture.hpp"

#include <gtest/gtest.h>

#include <chrono>
#include <climits>

namespace ulsp::plugin {
namespace {

using test::first_callback;
using test::from_source;
using test::options;
using test::with_callback;

class Harness {
public:
    explicit Harness(const std::string& body, const Budget& budget = {})
        : registry_(test::registry_of({from_source(with_callback("t", body), options(budget))},
                                      budget)) {}

    core::Result<Value> call(const std::string& spec = "x") const {
        const Plugin& p = registry_.plugins().front();
        const std::vector<Value> args{spec, std::string("main.t")};
        return registry_.call(p, first_callback(p), args);
    }

    PluginStats stats() const { return registry_.stats(registry_.plugins().front()); }

private:
    Registry registry_;
};

void expect_budget(const core::Result<Value>& r, std::string_view words) {
    ASSERT_FALSE(r.has_value());
    EXPECT_EQ(r.error().code(), core::ErrorCode::budget_exceeded) << r.error().what();
    EXPECT_NE(std::string(r.error().what()).find(words), std::string::npos) << r.error().what();
}

TEST(EnginePluginBudget, InfiniteLoopIsUnknownWithinTheInstructionBudget) {
    const Harness h("while true do end");
    const auto r = h.call();
    expect_budget(r, "budget of 100000 instructions");
    EXPECT_EQ(std::string(r.error().seam()), "t: imports.resolvers[1].fn");
    EXPECT_EQ(h.stats().calls, 1U);
    EXPECT_EQ(h.stats().budget_exceeded, 1U);
    EXPECT_EQ(h.stats().errors, 0U);
}

TEST(EnginePluginBudget, StateStaysUsableAfterAnOverrun) {
    const Harness h("if spec == 'loop' then while true do end end\nreturn spec .. '!'");
    expect_budget(h.call("loop"), "instructions");
    const auto ok = h.call("fine");
    ASSERT_TRUE(ok.has_value()) << ok.error().what();
    EXPECT_EQ(std::get<std::string>(ok.value()), "fine!");
}

TEST(EnginePluginBudget, DeepRecursionIsUnknown) {
    const Harness h("local function f(n) return 1 + f(n + 1) end\nreturn f(1)");
    const auto r = h.call();
    ASSERT_FALSE(r.has_value());
    EXPECT_TRUE(r.error().code() == core::ErrorCode::budget_exceeded ||
                r.error().code() == core::ErrorCode::plugin)
        << r.error().what();
}

TEST(EnginePluginBudget, PcallCannotSwallowTheInstructionBudget) {
    const Harness h("while true do pcall(function() while true do end end) end");
    expect_budget(h.call(), "instructions");
}

TEST(EnginePluginBudget, GigabyteStringHitsTheMemoryCap) {
    const Harness h("if spec == 'big' then return string.rep('x', 1 << 30) end\nreturn 'small'");
    expect_budget(h.call("big"), "memory budget of 67108864 bytes");
    const auto ok = h.call("small");
    ASSERT_TRUE(ok.has_value()) << ok.error().what();
    EXPECT_EQ(std::get<std::string>(ok.value()), "small");
}

// Lua raises an error by _longjmp, which clang's ThreadSanitizer does not see: the calls that it
// left stay on the sanitizer's own stack, and thousands of errors are more than that holds.
#if !defined(__SANITIZE_THREAD__)
TEST(EnginePluginBudget, PcallCannotSwallowTheMemoryCap) {
    // Each refusal is caught, so the loop ends on the instruction budget instead.
    const Harness h("while true do pcall(string.rep, 'x', 1 << 30) end");
    expect_budget(h.call(), "instructions");
}
#endif

TEST(EnginePluginBudget, GrowingTableHitsTheMemoryCapBeforeTheInstructionBudget) {
    const Budget budget{.instructions = INT_MAX, .memory_bytes = std::size_t{8} << 20U};
    const Harness h("local t = {}\nfor i = 1, 1e9 do t[i] = ('x'):rep(100) .. i end", budget);
    expect_budget(h.call(), "memory budget of 8388608 bytes");
}

TEST(EnginePluginBudget, BudgetIsCountedInInstructions) {
    const Budget budget{.instructions = 2'000};
    const Harness h("local n = tonumber(spec)\nfor i = 1, n do end\nreturn n", budget);
    const auto small = h.call("10");
    ASSERT_TRUE(small.has_value()) << small.error().what();
    EXPECT_EQ(std::get<std::int64_t>(small.value()), 10);
    expect_budget(h.call("100000"), "budget of 2000 instructions");
}

TEST(EnginePluginBudget, RunawayPluginLuaTopLevelIsRefusedAtLoad) {
    const Budget budget{.load_instructions = 10'000};
    try {
        (void)from_source("while true do end", options(budget));
        FAIL() << "expected BudgetExceeded";
    } catch (const core::BudgetExceeded& e) {
        EXPECT_STREQ(e.what(), "budget_exceeded error at mem/plugin.lua: plugin.lua ran out of its "
                               "load budget (instructions) (fix: build the manifest with plain "
                               "tables; do work in callbacks)");
    }
}

// Few instructions, each of them megabytes of work in C.
TEST(EnginePluginBudget, WorkInsideCFunctionsIsBoundedByCpuTime) {
    const Budget budget{.cpu_time = std::chrono::milliseconds(50)};
    for (const char* body : {
             "local s = string.rep('a', 5000)\nwhile true do s:find('[ab]-c') end",
             "local s = string.rep('a', 8 << 20)\nwhile true do local t = s .. 'b' end",
             "local a, b = string.rep('a', 9 << 20), string.rep('a', 9 << 20)\n"
             "while true do local same = a == b end",
             "local s = 'return ' .. string.rep('1 + ', 200000) .. '1'\nwhile true do load(s) end",
         }) {
        const Harness h(body, budget);
        expect_budget(h.call(), "50 ms of CPU time");
        EXPECT_EQ(h.stats().budget_exceeded, 1U) << body;
    }
}

TEST(EnginePluginBudget, APluginThatKeepsBurningCpuTimeIsNotCalledAgain) {
    const Budget budget{.cpu_time = std::chrono::milliseconds(5)};
    const Harness h("if spec == 'ok' then return 'fine' end\n"
                    "local s = string.rep('a', 8 << 20)\nwhile true do local t = s .. 'b' end",
                    budget);
    for (std::uint32_t i = 0; i < Registry::max_cpu_overruns; ++i) {
        ASSERT_TRUE(h.call("ok").has_value()) << i;
        expect_budget(h.call("burn"), "5 ms of CPU time");
    }
    expect_budget(h.call("ok"), "is not called again");
}

// Shared tables and strings are small in Lua and copied per use here.
TEST(EnginePluginBudget, APluginTableThatUnfoldsIsRefused) {
    const std::string doubled = "local t = { 'x' }\nfor i = 1, 29 do t = { t, t } end\n";
    const std::string repeated = "local s, t = string.rep('x', 1 << 20), {}\n"
                                 "for i = 1, 100000 do t[i] = s end\n";
    for (const std::string& build : {doubled, repeated}) {
        try {
            (void)from_source(build + "return { name = 'x', description = t }");
            FAIL() << "expected PluginError: " << build;
        } catch (const core::PluginError& e) {
            EXPECT_NE(std::string(e.what()).find("unfolds"), std::string::npos) << e.what();
        }
    }
}

TEST(EnginePluginBudget, ACallbackResultThatUnfoldsIsRefused) {
    const Harness h("local s, t = string.rep('x', 1 << 20), {}\n"
                    "for i = 1, 10000 do t[i] = s end\nreturn t");
    const auto r = h.call();
    ASSERT_FALSE(r.has_value());
    EXPECT_NE(r.error().problem().find("returned more than"), std::string::npos)
        << r.error().what();
}

TEST(EnginePluginBudget, OutOfRangeInstructionBudgetIsAConfigError) {
    EXPECT_THROW(LuaState(Budget{.instructions = 0}), core::ConfigError);
    EXPECT_THROW(LuaState(Budget{.load_instructions = std::uint32_t{INT_MAX} + 1U}),
                 core::ConfigError);
}

TEST(EnginePluginBudget, StateThatCannotStartIsBudgetExceeded) {
    EXPECT_THROW(LuaState(Budget{.memory_bytes = 64}), core::BudgetExceeded);
}

// A refused allocation is retried after an emergency collection; only one that
// still fails is an overrun. string.rep peaks at twice its result (buffer +
// copy), so back-to-back 20 MiB calls outgrow the 64 MiB cap unless the
// garbage of the previous one is collected.
TEST(EnginePluginBudget, RefusalSurvivedByEmergencyCollectionIsNoOverrun) {
    LuaState state;
    const std::string source = with_callback("t", "return #string.rep('x', 20 << 20)");
    const Chunk chunk = state.load(source, "mem/plugin.lua");
    const auto refs = state.pin(source, "mem/plugin.lua", chunk.callbacks);
    for (int i = 0; i < 3; ++i) {
        const auto r = state.call(refs.at(0), {}, "t");
        ASSERT_TRUE(r.has_value()) << r.error().what();
        EXPECT_EQ(std::get<std::int64_t>(r.value()), std::int64_t{20} << 20);
    }
    EXPECT_LE(state.meter().bytes_in_use(), state.meter().budget().memory_bytes);
}

} // namespace
} // namespace ulsp::plugin
