// Durations and sizes as people write them, "did you mean", and the environment table.
#include "engine/core/environment.hpp"
#include "engine/core/error.hpp"
#include "engine/core/nearest.hpp"
#include "engine/core/units.hpp"

#include <gtest/gtest.h>

#include <array>
#include <string>
#include <string_view>
#include <vector>

namespace {

using namespace ulsp;
using namespace std::chrono_literals;

std::string refusal(std::string_view text, const core::DurationRange& range = {}) {
    try {
        (void)core::parse_duration(text, "ULSP_X", range);
    } catch (const core::ConfigError& e) {
        return e.what();
    }
    ADD_FAILURE() << "accepted '" << text << "'";
    return {};
}

TEST(EngineUnits, ADurationIsAWholeNumberAndAUnit) {
    EXPECT_EQ(core::parse_duration("500ms", "x"), 500ms);
    EXPECT_EQ(core::parse_duration("8s", "x"), 8s);
    EXPECT_EQ(core::parse_duration("30m", "x"), 30min);
    EXPECT_EQ(core::parse_duration("1h", "x"), 1h);
    EXPECT_EQ(core::parse_duration("7d", "x"), std::chrono::days{7});
    EXPECT_EQ(core::parse_duration("2w", "x"), std::chrono::days{14});
}

TEST(EngineUnits, ABareNumberIsRefusedWithTheUnitsToWrite) {
    const std::string why = refusal("30000");
    EXPECT_NE(why.find("ULSP_X is '30000', a number without a unit"), std::string::npos) << why;
    EXPECT_NE(why.find("30000ms"), std::string::npos) << why;
}

TEST(EngineUnits, WhatIsNotADurationIsRefusedNamingTheSettingAndTheValue) {
    for (const std::string_view bad :
         {"", "0", "-5s", "+5s", "1.5h", "5 s", " 5s", "5s ", "5x", "5S", "s", "0s", "never",
          "99999999999999999999s", "9999999999999999w", "36501d"}) {
        const std::string why = refusal(bad);
        EXPECT_NE(why.find("ULSP_X is '" + std::string(bad) + "'"), std::string::npos) << why;
    }
}

TEST(EngineUnits, ZeroIsAcceptedOnlyWhereItMeansSomething) {
    const core::DurationRange never{.min = 1s, .zero = "never"};
    EXPECT_EQ(core::parse_duration("0", "x", never), 0ms);
    EXPECT_NE(refusal("0s", never).find("or 0 for never"), std::string::npos);
    EXPECT_NE(refusal("500ms", never).find("at least 1s"), std::string::npos)
        << "rounded to whole seconds it would read as never";
}

TEST(EngineUnits, ADurationPrintsInTheLargestExactUnit) {
    for (const std::string_view text : {"2500ms", "10s", "90s", "1h", "25h", "8d", "0"}) {
        const core::DurationRange range{.zero = "off"};
        EXPECT_EQ(core::duration_text(core::parse_duration(text, "x", range)), text);
    }
    EXPECT_EQ(core::duration_text(14 * 24h), "14d") << "days, never weeks";
}

TEST(EngineUnits, SizesAreBinaryAndNameTheSetting) {
    EXPECT_EQ(core::parse_size("1048576", "x"), 1048576U);
    EXPECT_EQ(core::parse_size("512M", "x"), std::uint64_t{512} << 20);
    EXPECT_EQ(core::parse_size("2GiB", "x"), std::uint64_t{2} << 30);
    EXPECT_EQ(core::parse_size("64kb", "x"), std::uint64_t{64} << 10);
    for (const char* bad : {"", "0", "G", "12X", "-1", "99999999999999999999", "17179869184G"}) {
        try {
            (void)core::parse_size(bad, "--memory-high");
            ADD_FAILURE() << bad;
        } catch (const core::ConfigError& e) {
            EXPECT_NE(std::string(e.what()).find("--memory-high"), std::string::npos) << e.what();
        }
    }
    EXPECT_EQ(core::size_text(512), "512 B");
    EXPECT_EQ(core::size_text(std::uint64_t{3} << 29), "1.5 GiB");
}

TEST(EngineUnits, WhatAPersonReadsHasItsLargestUnitsAndItsThousands) {
    EXPECT_EQ(core::elapsed_text(0s), "0s");
    EXPECT_EQ(core::elapsed_text(59s), "59s");
    EXPECT_EQ(core::elapsed_text(60s), "1m");
    EXPECT_EQ(core::elapsed_text(200s), "3m 20s");
    EXPECT_EQ(core::elapsed_text(2h + 14min + 9s), "2h 14m");
    EXPECT_EQ(core::elapsed_text(1h + 5s), "1h") << "a unit left out in between is no unit";
    EXPECT_EQ(core::elapsed_text(24h * 400 + 3h), "400d 3h");
    EXPECT_EQ(core::elapsed_text(-5s), "0s");
    EXPECT_EQ(core::count_text(0), "0");
    EXPECT_EQ(core::count_text(999), "999");
    EXPECT_EQ(core::count_text(1'000), "1,000");
    EXPECT_EQ(core::count_text(46'217), "46,217");
    EXPECT_EQ(core::count_text(18'446'744'073'709'551'615U), "18,446,744,073,709,551,615");
}

TEST(EngineNearest, ATypoFindsItsWordAndANonsenseWordFindsNone) {
    constexpr std::array<std::string_view, 6> verbs{"search", "symbol", "relations",
                                                    "impact", "settle", "status"};
    EXPECT_EQ(core::nearest("serch", verbs), "search");
    EXPECT_EQ(core::nearest("saerch", verbs), "search") << "two neighbours swapped";
    EXPECT_EQ(core::nearest("relation", verbs), "relations");
    EXPECT_EQ(core::nearest("rel", verbs), "relations") << "a unique start";
    EXPECT_EQ(core::nearest("s", verbs), std::nullopt) << "the start of four";
    EXPECT_EQ(core::nearest("callers", verbs), std::nullopt);
    EXPECT_EQ(core::nearest("", verbs), std::nullopt);
}

using Set = std::vector<std::pair<std::string, std::string>>;

TEST(EngineEnvironment, ARenamedVariableNamesItsReplacementAndTheValueToGiveIt) {
    const auto found = core::ignored_variables(Set{{"ULSP_WORKSPACE_IDLE_MS", "60000"},
                                                   {"ULSP_DAEMON_IDLE_EXIT_MS", "0"},
                                                   {"ULSP_WORKSPACE_GRACE", "5m"}});
    ASSERT_EQ(found.size(), 2U);
    EXPECT_EQ(found[0].fix, "set ULSP_DAEMON_IDLE_EXIT=0 instead");
    EXPECT_EQ(found[1].name, "ULSP_WORKSPACE_IDLE_MS");
    EXPECT_EQ(found[1].fix, "set ULSP_WORKSPACE_IDLE=60000ms instead");
    EXPECT_TRUE(found[1].renamed);
}

TEST(EngineEnvironment, AMisspeltVariableNamesTheNearestAndAnyOtherNamesThemAll) {
    const auto found = core::ignored_variables(Set{
        {"ULSP_CACH_TTL", "7d"}, {"ULSP_FOO", "1"}, {"PATH", "/bin"}, {"ULSP_MAX_THREADS", "2"}});
    ASSERT_EQ(found.size(), 2U);
    EXPECT_EQ(found[0].fix, "did you mean ULSP_CACHE_TTL?");
    EXPECT_FALSE(found[0].renamed);
    EXPECT_EQ(found[1].name, "ULSP_FOO");
    EXPECT_TRUE(found[1].fix.starts_with("unset ULSP_FOO; ulsp reads ULSP_CACHE_TTL, "))
        << found[1].fix;
    EXPECT_FALSE(found[1].renamed);
}

} // namespace
