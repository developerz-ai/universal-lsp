// The rules of automatic updates (ADR 0033), one case each: who keeps itself up to date,
// when it asks, and what it takes of what there is.
#include "engine/update/auto_policy.hpp"

#include <gtest/gtest.h>

#include <chrono>
#include <cstdint>
#include <functional>
#include <limits>
#include <set>
#include <string>
#include <vector>

namespace {

using namespace std::chrono_literals;
using ulsp::update::decide;
using ulsp::update::Decision;
using ulsp::update::Hold;
using ulsp::update::Manager;
using ulsp::update::parse_version;
using ulsp::update::Release;
using ulsp::update::Situation;
using ulsp::update::WallTime;

const WallTime now = *ulsp::update::parse_utc("2026-12-25T06:30:00Z");

Release release(const std::string& version, std::chrono::hours age = 48h, bool prerelease = false) {
    return {"v" + version, *parse_version(version), prerelease, {}, now - age};
}

/// An install by the script, 1.2.0, that nothing holds, and never looked before.
Situation free_one() {
    Situation s;
    s.current = *parse_version("1.2.0");
    s.release_build = true;
    s.writable = true;
    s.now = now;
    return s;
}

/// The version it installs of `releases`; "" for none.
std::string installs(std::vector<Release> releases, Situation s = free_one()) {
    s.releases = std::move(releases);
    const Decision decision = decide(s);
    return decision.install ? decision.install->version.to_string() : "";
}

TEST(EngineAutoPolicy, IsOnWhereNothingHoldsIt) {
    const Decision decision = decide(free_one());
    EXPECT_EQ(decision.hold, Hold::none);
    EXPECT_TRUE(decision.check);
    EXPECT_FALSE(decision.install) << "nothing was asked yet";
}

TEST(EngineAutoPolicy, WhatHoldsItIsNamedAndThenItNeitherAsksNorInstalls) {
    const std::vector<std::pair<Hold, std::function<void(Situation&)>>> cases{
        {Hold::development_build, [](Situation& s) { s.release_build = false; }},
        {Hold::container, [](Situation& s) { s.container = true; }},
        {Hold::manager, [](Situation& s) { s.manager = Manager::npm; }},
        {Hold::manager, [](Situation& s) { s.manager = Manager::homebrew; }},
        {Hold::manager, [](Situation& s) { s.manager = Manager::scoop; }},
        {Hold::manager, [](Situation& s) { s.manager = Manager::winget; }},
        {Hold::manager, [](Situation& s) { s.manager = Manager::system_package; }},
        {Hold::version_directory, [](Situation& s) { s.in_version_directory = true; }},
        {Hold::read_only, [](Situation& s) { s.writable = false; }},
        {Hold::environment, [](Situation& s) { s.opted_out_by = "CI"; }},
        {Hold::turned_off, [](Situation& s) { s.state.automatic = false; }},
        {Hold::pinned, [](Situation& s) { s.state.pinned = *parse_version("1.2.0"); }},
    };
    std::set<std::string_view> words;
    for (const auto& [hold, change] : cases) {
        Situation s = free_one();
        change(s);
        s.releases = {release("1.3.0"), release("2.0.0")};
        const Decision decision = decide(s);
        EXPECT_EQ(decision.hold, hold) << to_string(hold);
        EXPECT_FALSE(decision.check || decision.install || decision.next_major) << to_string(hold);
        words.insert(to_string(hold));
    }
    EXPECT_EQ(words.size(), 8U) << "a word of its own for each";
    EXPECT_FALSE(words.contains(""));
}

TEST(EngineAutoPolicy, AsksOnceADay) {
    const auto asks = [](std::chrono::seconds ago) {
        Situation s = free_one();
        s.state.last_check = now - ago;
        return decide(s).check;
    };
    EXPECT_FALSE(asks(0s));
    EXPECT_FALSE(asks(24h - 1s));
    EXPECT_TRUE(asks(24h));
    // The clock was set back: an hour is "lately", a year is not for ever.
    EXPECT_FALSE(asks(-1h));
    EXPECT_FALSE(asks(-24h));
    EXPECT_TRUE(asks(-24h - 1s));
    EXPECT_TRUE(asks(-24h * 365));
}

TEST(EngineAutoPolicy, WaitsLongerAfterEachFailureInARowAndNeverLongerThanADay) {
    const std::vector<std::chrono::hours> waits{24h, 1h, 4h, 16h, 24h, 24h};
    for (std::uint32_t failures = 0; failures < waits.size(); ++failures) {
        Situation s = free_one();
        s.state.failures = failures;
        s.state.last_check = now - waits[failures];
        EXPECT_TRUE(decide(s).check) << failures;
        s.state.last_check = now - waits[failures] + 1s;
        EXPECT_FALSE(decide(s).check) << failures;
        s.state.last_check = now + waits[failures]; // the clock was set back
        EXPECT_FALSE(decide(s).check) << failures;
        s.state.last_check = now + waits[failures] + 1s;
        EXPECT_TRUE(decide(s).check) << failures;
    }
    EXPECT_EQ(ulsp::update::wait_after(std::numeric_limits<std::uint32_t>::max()), 24h);
}

TEST(EngineAutoPolicy, InstallsTheNewestStableReleaseOfItsMajorVersion) {
    EXPECT_EQ(installs({release("1.2.1"), release("1.10.0"), release("1.3.0")}), "1.10.0");
    EXPECT_EQ(installs({release("1.2.0")}), "") << "the same";
    EXPECT_EQ(installs({release("1.1.9"), release("0.9.0")}), "") << "never back";
    EXPECT_EQ(installs({}), "");
}

TEST(EngineAutoPolicy, LeavesPrereleasesAlone) {
    EXPECT_EQ(installs({release("1.3.0-beta.1")}), "") << "by its version";
    EXPECT_EQ(installs({release("1.3.0", 48h, true)}), "") << "by its mark on GitHub";
    Situation beta = free_one();
    beta.current = *parse_version("1.3.0-beta.1");
    EXPECT_EQ(installs({release("1.3.0-beta.2"), release("1.3.0")}, beta), "1.3.0")
        << "a person's beta goes on to the release";
}

TEST(EngineAutoPolicy, WaitsUntilAReleaseIsADayOld) {
    EXPECT_EQ(installs({release("1.3.0", 23h)}), "");
    EXPECT_EQ(installs({release("1.3.0", 24h)}), "1.3.0");
    EXPECT_EQ(installs({release("1.4.0", 1h), release("1.3.0")}), "1.3.0")
        << "the one before it meanwhile";
    EXPECT_EQ(installs({release("1.3.0", -48h)}), "") << "this clock is behind";
    Release undated = release("1.3.0");
    undated.published.reset();
    EXPECT_EQ(installs({undated}), "");
}

TEST(EngineAutoPolicy, OnlyReportsANewMajorVersion) {
    Situation s = free_one();
    s.releases = {release("2.0.0"), release("2.1.0"), release("3.0.0-beta.1"), release("4.0.0", 1h),
                  release("1.3.0")};
    const Decision decision = decide(s);
    ASSERT_TRUE(decision.next_major);
    EXPECT_EQ(decision.next_major->to_string(), "2.1.0");
    ASSERT_TRUE(decision.install);
    EXPECT_EQ(decision.install->version.to_string(), "1.3.0");
}

TEST(EngineAutoPolicy, SkipsWhatAPersonRolledBackFromUntilThereIsANewerOne) {
    Situation s = free_one();
    s.state.skipped = *parse_version("1.4.0");
    EXPECT_EQ(installs({release("1.4.0")}, s), "");
    EXPECT_EQ(installs({release("1.4.0"), release("1.3.0")}, s), "")
        << "nor the one between, which nobody asked for";
    EXPECT_EQ(installs({release("1.4.0"), release("1.4.1")}, s), "1.4.1");
    s.state.skipped = *parse_version("1.1.0"); // a rollback that was undone
    EXPECT_EQ(installs({release("1.2.1")}, s), "1.2.1");
}

} // namespace
