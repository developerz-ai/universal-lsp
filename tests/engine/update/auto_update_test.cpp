// ulsp keeping itself up to date (ADR 0033), against a GitHub on loopback: what one automatic
// update does, how often, and what stops it. That what a person chose stands is in
// auto_update_choices_test.cpp, the rules one by one in auto_policy_test.cpp, sessions that set it
// off in session_test.cpp.
#include "auto_update_fixture.hpp"
#include "engine/update/replace.hpp"

#include <gtest/gtest.h>

#include <chrono>
#include <filesystem>
#include <latch>
#include <string>
#include <system_error>
#include <thread>
#include <vector>

namespace ulsp::test {
namespace {

TEST_F(AutoUpdate, InstallsTheNewReleaseAndSaysSoWhereAPersonLooks) {
    publish("1.0.2");
    EXPECT_TRUE(due(here()));
    EXPECT_EQ(run(here()), "updated");
    EXPECT_EQ(last_.exit, Exit::ok);
    EXPECT_TRUE(slurp(binary()) == released()) << "the binary is not the released one";
    EXPECT_EQ(slurp(ulsp::update::previous_path(binary())), "ulsp 1.0.1") << "for --rollback";
    expect_no_leftovers(2);
    EXPECT_EQ(log_, std::vector<std::string>{"automatic update: updated 1.0.1 to 1.0.2"});

    const UpdateState::Update update{*parse_version("1.0.1"), *parse_version("1.0.2"), now_};
    EXPECT_EQ(state().last_update, update);
    const auto standing = ulsp::update::update_standing(here("1.0.2"));
    EXPECT_TRUE(standing.automatic);
    EXPECT_FALSE(standing.wrong);
    EXPECT_EQ(standing.line, "automatic; last check 2026-12-25T06:30:00Z: updated 1.0.1 to 1.0.2; "
                             "last automatic update 1.0.1 to 1.0.2 at 2026-12-25T06:30:00Z");
}

TEST_F(AutoUpdate, AsksOnceADayWhateverTheAnswerWas) {
    EXPECT_EQ(run(here()), "up_to_date");
    EXPECT_EQ(github_.asked(), 1);
    EXPECT_FALSE(due(here(), 23h));
    EXPECT_EQ(run(here(), 23h), "not_due") << "started all the same, by two sessions at once";
    EXPECT_EQ(github_.asked(), 1);
    EXPECT_TRUE(due(here(), 24h));
    EXPECT_EQ(run(here(), 24h), "up_to_date");
    EXPECT_EQ(github_.asked(), 2);
    expect_untouched();
}

TEST_F(AutoUpdate, AClockSetBackNeitherAsksTwiceNorStopsItForGood) {
    EXPECT_EQ(run(here()), "up_to_date");
    EXPECT_FALSE(due(here(), -1h));
    EXPECT_TRUE(due(here(), -24h * 365));
    EXPECT_EQ(run(here(), -24h * 365), "up_to_date");
    EXPECT_FALSE(due(here(), -24h * 365 + 1h)) << "and counts from there";
}

TEST_F(AutoUpdate, WithoutANetworkItIsOneLineInTheLog) {
    const Installed offline = without_network();
    EXPECT_EQ(run(offline), "failed");
    EXPECT_EQ(last_.exit, Exit::internal);
    ASSERT_EQ(log_.size(), 1U);
    EXPECT_TRUE(log_[0].starts_with("automatic update: failed: ")) << log_[0];
    EXPECT_EQ(state().last_check, now_);
    EXPECT_FALSE(due(offline, 59min));
    expect_untouched();
    const auto standing = ulsp::update::update_standing(offline);
    EXPECT_TRUE(standing.automatic);
    EXPECT_NE(standing.line.find(": failed: "), std::string::npos) << standing.line;
    // The reason, not the state a connect that does not wait is in: people read this in `doctor`.
#if defined(_WIN32)
    const std::string refused = "WSA error 10061";
#else
    const std::string refused = std::generic_category().message(ECONNREFUSED);
#endif
    EXPECT_NE(standing.line.find(refused), std::string::npos) << standing.line;
}

// A network that is away for a moment, or a binary somebody reads, was "tried again a day later".
TEST_F(AutoUpdate, WhatPassesCostsAnHourAndNoDay) {
    publish("1.0.2");
    EXPECT_EQ(run(without_network()), "failed");
    EXPECT_FALSE(due(here(), 59min));
    EXPECT_TRUE(due(here(), 1h));
    EXPECT_EQ(run(here(), 1h), "updated");
    EXPECT_FALSE(due(here("1.0.2"), 24h)) << "it is once a day again";
    EXPECT_TRUE(due(here("1.0.2"), 25h));
}

// A release is 16 MB, and no session may fetch it anew because the one before could not install it.
TEST_F(AutoUpdate, OneThatAlwaysFailsIsTriedTenTimesInAWeekHoweverManySessionsThereAre) {
    const Variable stub("ULSP_STUB", "exit 132");
    publish("1.0.2");
    std::vector<std::chrono::hours::rep> tried; // hours since the first
    for (std::chrono::minutes at{0}; at < 24h * 7; at += 30min) {
        if (due(here(), at)) {
            EXPECT_EQ(run(here(), at), "failed");
            tried.push_back(std::chrono::duration_cast<std::chrono::hours>(at).count());
        }
    }
    EXPECT_EQ(tried,
              (std::vector<std::chrono::hours::rep>{0, 1, 5, 21, 45, 69, 93, 117, 141, 165}));
    EXPECT_EQ(github_.asked(), 10);
    EXPECT_EQ(github_.server.hits(FakeGithub::archive_path("1.0.2")), 10);
    expect_untouched();
}

TEST_F(AutoUpdate, OneThatIsKilledOnItsWayIsNotMadeAgainByTheNextSession) {
    publish("1.0.2");
    bool soon = true;
    bool in_an_hour = false;
    Route route;
    route.body = archive_of(released());
    route.meanwhile = [&] { // what the state says to others now is what a dead one leaves
        soon = due(here(), 59min);
        in_an_hour = due(here(), 1h);
    };
    github_.server.set(FakeGithub::archive_path("1.0.2"), route);
    EXPECT_EQ(run(here()), "updated");
    EXPECT_FALSE(soon);
    EXPECT_TRUE(in_an_hour);
}

TEST_F(AutoUpdate, ATamperedReleaseReplacesNothing) {
    github_.publish({"1.0.2", released()}, TestSigner{99});
    EXPECT_EQ(run(here()), "failed");
    EXPECT_EQ(github_.server.hits(FakeGithub::archive_path("1.0.2")), 0);
    expect_untouched();
    EXPECT_NE(state().last_result.find("sign"), std::string::npos) << state().last_result;

    // The right signature, and other bytes than it is for.
    Route route;
    route.body = archive_of("not what was signed");
    publish("1.0.3");
    github_.server.set(FakeGithub::archive_path("1.0.3"), route);
    EXPECT_EQ(run(here(), 24h), "failed");
    expect_untouched();
    EXPECT_NE(state().last_result.find("sha256"), std::string::npos) << state().last_result;
}

TEST_F(AutoUpdate, AReleaseThatDoesNotStartHereReplacesNothing) {
    const Variable stub("ULSP_STUB", "exit 132");
    publish("1.0.2");
    EXPECT_EQ(run(here()), "failed");
    expect_untouched();
    EXPECT_NE(state().last_result.find("does not run on this machine"), std::string::npos)
        << state().last_result;
}

TEST_F(AutoUpdate, WaitsForAReleaseToBeADayOldAndOnlyReportsANewMajorVersion) {
    publish("1.0.2", 1h);
    publish("2.0.0");
    EXPECT_EQ(run(here()), "up_to_date");
    expect_untouched();
    const auto standing = ulsp::update::update_standing(here());
    EXPECT_TRUE(standing.wrong);
    EXPECT_EQ(standing.fix, "ulsp update");
    EXPECT_NE(standing.line.find("2.0.0 is out"), std::string::npos) << standing.line;
    EXPECT_FALSE(ulsp::update::update_standing(here("2.0.0")).wrong) << "installed by hand since";
    EXPECT_EQ(run(here(), 24h), "updated");
    EXPECT_EQ(state().last_update->to.to_string(), "1.0.2");
}

TEST_F(AutoUpdate, WhatHoldsItAsksNobodyAndWritesNothing) {
    publish("1.0.2");
    Installed development = here();
    development.release_build = false;
    Installed npm = here();
    npm.manager = ulsp::update::Manager::npm;
    Installed container = here();
    container.container = true;
    Installed gone = here();
    gone.request.target = scratch_.path() / "nowhere" / "ulsp";
    Installed mise = here();
    mise.request.target = scratch_.path() / "ulsp" / "1.0.1" / "ulsp";
    fs::create_directories(mise.request.target.parent_path());
    spit(mise.request.target, "ulsp 1.0.1");
    for (const Installed& held : {development, npm, container, gone, mise}) {
        EXPECT_FALSE(due(held));
        EXPECT_EQ(run(held), "held");
        EXPECT_FALSE(ulsp::update::update_standing(held).automatic);
    }
    for (const char* name : {"CI", "DO_NOT_TRACK", "ULSP_NO_UPDATE_CHECK"}) {
        const Variable set(name, "1");
        EXPECT_FALSE(due(here())) << name;
        EXPECT_EQ(run(here()), "held") << name;
        EXPECT_EQ(ulsp::update::update_standing(here()).line,
                  "not automatic: " + std::string(name) + " is set");
    }
    EXPECT_EQ(github_.asked(), 0);
    EXPECT_TRUE(log_.empty());
    EXPECT_EQ(state(), UpdateState{});
    expect_untouched();
}

TEST_F(AutoUpdate, OfManyAtOnceOneAsksAndUpdates) {
    publish("1.0.2");
    constexpr int sessions = 6;
    std::vector<std::string> outcomes(sessions);
    {
        std::latch start(sessions);
        std::vector<std::jthread> threads;
        for (std::string& outcome : outcomes) {
            threads.emplace_back([&] {
                start.arrive_and_wait();
                const Ran ran = run_handler([&](ulsp::cli::Output& out) {
                    return ulsp::update::run_automatic(here(), now_, out,
                                                       [](ulsp::core::LogLevel, auto) {});
                });
                outcome = AutoUpdate::outcome(ran);
            });
        }
    }
    EXPECT_EQ(github_.asked(), 1);
    EXPECT_EQ(std::ranges::count(outcomes, "updated"), 1);
    EXPECT_EQ(std::ranges::count(outcomes, "busy") + std::ranges::count(outcomes, "not_due"),
              sessions - 1);
    EXPECT_EQ(slurp(ulsp::update::previous_path(binary())), "ulsp 1.0.1");
    expect_no_leftovers(2);
}

TEST_F(AutoUpdate, APersonIsToldThatOneIsUnderWay) {
    publish("1.0.2");
    const auto held = ulsp::update::lock_updates(state_dir());
    ASSERT_TRUE(held);
    for (const std::vector<std::string_view>& flags :
         {std::vector<std::string_view>{}, {"--rollback"}, {"--version", "1.0.2"}}) {
        try {
            type(flags, here());
            ADD_FAILURE() << "two at once";
        } catch (const ulsp::core::Error& e) {
            EXPECT_EQ(e.problem(), "another ulsp is updating right now");
        }
    }
    expect_untouched();
    EXPECT_EQ(outcome(type({"--check"}, here())), "available") << "looking hinders nobody";
}

TEST_F(AutoUpdate, WithAStateNobodyCanReadItLeavesTheBinaryAlone) {
    publish("1.0.2");
    fs::create_directories(state_dir());
    spit(ulsp::update::state_file(state_dir()), "\xff garbage");
    EXPECT_FALSE(due(here()));
    EXPECT_THROW(run(here()), ulsp::core::Error);
    EXPECT_EQ(github_.asked(), 0);
    EXPECT_EQ(log_.size(), 1U);
    const auto standing = ulsp::update::update_standing(here());
    EXPECT_FALSE(standing.automatic);
    EXPECT_TRUE(standing.wrong);
    EXPECT_NE(standing.fix, "");
    expect_untouched();

    // A person still updates and goes back, and is told.
    const std::string before = starts_before();
    const Ran updated = type({}, here());
    EXPECT_EQ(outcome(updated), "updated");
    EXPECT_NE(updated.text.find("automatic updates do not know of it: "), std::string::npos)
        << updated.text;
    EXPECT_EQ(outcome(type({"--rollback"}, here("1.0.2"))), "rolled_back");
    EXPECT_EQ(slurp(binary()), before);
}

TEST_F(AutoUpdate, WithoutAPlaceForItsStateAPersonStillUpdates) {
    publish("1.0.2");
    Installed homeless = here();
    homeless.state.reset();
    EXPECT_FALSE(due(homeless));
    EXPECT_EQ(outcome(type({}, homeless)), "updated");
    spit(binary(), "ulsp 1.0.1");
    spit(scratch_.path() / "file", "");
    homeless.state = scratch_.path() / "file" / "ulsp"; // a home nobody can write in
    EXPECT_EQ(outcome(type({}, homeless)), "updated");
}

TEST_F(AutoUpdate, AConnectionThatNeverEndsDoes) {
    ulsp::update::HttpOptions http;
    http.until = std::chrono::steady_clock::time_point{}; // long gone
    const auto releases = ulsp::update::recent_releases(github_.api(), http);
    ASSERT_FALSE(releases);
    EXPECT_NE(releases.error().problem().find("not all there in time"), std::string::npos);
}

TEST_F(AutoUpdate, TheNoticeIsForAnInstallThatDoesNotUpdateItself) {
    const Ran on = type({"--notice", "on"}, here());
    EXPECT_TRUE(on.summary.ends_with("; this ulsp updates itself, so there is none while it does"))
        << on.summary;
    Installed npm = here();
    npm.manager = ulsp::update::Manager::npm;
    EXPECT_TRUE(type({"--notice", "on"}, npm).summary.ends_with(")"));
}

} // namespace
} // namespace ulsp::test
