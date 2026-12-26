// ulsp keeping itself up to date (ADR 0033), against a GitHub on loopback: what one automatic
// update does, how often, what stops it, and that what a person chose stands. The rules one by
// one are in auto_policy_test.cpp, sessions that set it off in session_test.cpp.
#include "../cli/command_output.hpp"
#include "../core/temp_dir.hpp"
#include "engine/update/auto_update.hpp"
#include "engine/update/command.hpp"
#include "engine/update/replace.hpp"
#include "environment.hpp"
#include "fake_github.hpp"
#include "release_builder.hpp"

#include <gtest/gtest.h>

#include <cerrno>
#include <fstream>
#include <latch>
#include <sstream>
#include <string>
#include <system_error>
#include <thread>
#include <vector>

namespace {

namespace fs = std::filesystem;
using namespace std::chrono_literals;
using ulsp::cli::Exit;
using ulsp::test::Ran;
using ulsp::test::Variable;
using ulsp::update::Installed;
using ulsp::update::parse_version;
using ulsp::update::UpdateState;
using ulsp::update::WallTime;

std::string slurp(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    std::stringstream text;
    text << in.rdbuf();
    return text.str();
}

void spit(const fs::path& path, std::string_view bytes) {
    std::ofstream(path, std::ios::binary | std::ios::trunc) << bytes;
}

/// An installed ulsp 1.0.1 and the releases there are.
class AutoUpdate : public ::testing::Test {
protected:
    AutoUpdate() {
        fs::create_directory(scratch_.path() / "bin");
        spit(binary(), "ulsp 1.0.1");
    }

    fs::path binary() const { return scratch_.path() / "bin" / "ulsp"; }

    /// The installed one as a program that starts, for the tests that go back to it.
    std::string starts_before() const {
        const std::string program = ulsp::test::starting_program(released());
        spit(binary(), program);
        fs::permissions(binary(), fs::perms::owner_all);
        return program;
    }

    fs::path state_dir() const { return scratch_.path() / "state"; }

    Installed here(const std::string& version = "1.0.1") const {
        Installed here;
        here.request.api = github_.api();
        here.request.target = binary();
        here.request.current = *parse_version(version);
        here.request.key = ulsp::test::TestSigner{}.key();
        here.request.release_target = std::string(ulsp::update::release_target());
        here.release_build = true;
        here.state = state_dir();
        return here;
    }

    /// Release `version`, whose program answers `--version` as ULSP_STUB says (release_stub.cpp).
    void publish(const std::string& version, std::chrono::hours age = 48h) {
        github_.publish({version, released(), age});
    }

    static std::string released() { return slurp(ULSP_RELEASE_STUB); }

    /// What `ulsp update --auto run` does `later` than the first look; its `outcome`.
    std::string run(const Installed& here, std::chrono::seconds later = 0s) {
        last_ = ulsp::test::run_handler([&](ulsp::cli::Output& out) {
            return ulsp::update::run_automatic(here, now_ + later, out,
                                               [this](ulsp::core::LogLevel, std::string_view line) {
                                                   const std::scoped_lock lock(mutex_);
                                                   log_.emplace_back(line);
                                               });
        });
        return outcome(last_);
    }

    static std::string outcome(const Ran& ran) {
        const auto doc = ulsp::rpc::JsonDoc::parse(ran.data);
        return std::string(doc.root().require("outcome").as_string());
    }

    /// `ulsp update <flags>`, typed by a person at the ulsp `here`.
    Ran type(std::vector<std::string_view> flags, const Installed& here) const {
        flags.insert(flags.begin(), "update");
        return ulsp::test::run_handler([&](ulsp::cli::Output& out) {
            return ulsp::update::run_update(ulsp::test::parse_line(flags), out, {}, here);
        });
    }

    UpdateState state() const {
        const auto state = ulsp::update::load_state(state_dir());
        EXPECT_TRUE(state) << state.error().what();
        return state ? state.value() : UpdateState{};
    }

    bool due(const Installed& here, std::chrono::seconds later = 0s) const {
        return ulsp::update::automatic_update_due(here, now_ + later);
    }

    /// Only the program and what it replaced, if anything, are there.
    void expect_no_leftovers(int files) const {
        EXPECT_EQ(std::distance(fs::directory_iterator(binary().parent_path()), {}), files);
    }

    void expect_untouched() const {
        EXPECT_EQ(slurp(binary()), "ulsp 1.0.1");
        expect_no_leftovers(1);
    }

    // A test says itself what the environment forbids, wherever it runs.
    const Variable ci_{"CI", ""};
    const Variable no_track_{"DO_NOT_TRACK", ""};
    const Variable no_check_{"ULSP_NO_UPDATE_CHECK", ""};
    const Variable stub_{"ULSP_STUB", "1.0.2"};
    const WallTime now_ = *ulsp::update::parse_utc("2026-12-25T06:30:00Z");
    ulsp::test::TempDir scratch_;
    ulsp::test::FakeGithub github_{now_};
    std::mutex mutex_;
    std::vector<std::string> log_;
    Ran last_;
};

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

TEST_F(AutoUpdate, WithoutANetworkItIsOneLineInTheLogAndWaitsADay) {
    Installed offline = here();
    offline.request.api = "http://127.0.0.1:1";
    EXPECT_EQ(run(offline), "failed");
    EXPECT_EQ(last_.exit, Exit::internal);
    ASSERT_EQ(log_.size(), 1U);
    EXPECT_TRUE(log_[0].starts_with("automatic update: failed: ")) << log_[0];
    EXPECT_EQ(state().last_check, now_);
    EXPECT_FALSE(due(offline, 1h));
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

TEST_F(AutoUpdate, ATamperedReleaseReplacesNothing) {
    github_.publish({"1.0.2", released()}, ulsp::test::TestSigner{99});
    EXPECT_EQ(run(here()), "failed");
    EXPECT_EQ(github_.server.hits(ulsp::test::FakeGithub::archive_path("1.0.2")), 0);
    expect_untouched();
    EXPECT_NE(state().last_result.find("sign"), std::string::npos) << state().last_result;

    // The right signature, and other bytes than it is for.
    ulsp::test::Route route;
    route.body = ulsp::test::archive_of("not what was signed");
    publish("1.0.3");
    github_.server.set(ulsp::test::FakeGithub::archive_path("1.0.3"), route);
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

TEST_F(AutoUpdate, OffIsOffUntilItIsTurnedOn) {
    publish("1.0.2");
    const Ran off = type({"--auto", "off"}, here());
    EXPECT_EQ(outcome(off), "auto_off");
    EXPECT_TRUE(off.summary.starts_with("automatic updates off (")) << off.summary;
    EXPECT_FALSE(due(here()));
    EXPECT_EQ(run(here()), "held");
    // `ulsp update` is about this release, not about the next ones.
    EXPECT_EQ(outcome(type({}, here())), "updated");
    EXPECT_FALSE(state().automatic);
    EXPECT_EQ(outcome(type({"--auto", "on"}, here())), "auto_on");
    EXPECT_TRUE(due(here()));
    Installed npm = here();
    npm.manager = ulsp::update::Manager::npm;
    const Ran on = type({"--auto", "on"}, npm);
    EXPECT_NE(on.summary.find("but not for this ulsp: npm manages"), std::string::npos)
        << on.summary;
}

TEST_F(AutoUpdate, TurnedOffWhileItDownloadsItStops) {
    publish("1.0.2");
    ulsp::test::Route route;
    route.body = ulsp::test::archive_of(released());
    route.meanwhile = [&] { type({"--auto", "off"}, here()); };
    github_.server.set(ulsp::test::FakeGithub::archive_path("1.0.2"), route);
    EXPECT_EQ(run(here()), "held");
    expect_untouched();
    EXPECT_FALSE(state().automatic) << "what it wrote after that kept the choice";
}

TEST_F(AutoUpdate, ABinaryInstalledWhileItDownloadsIsNotReplaced) {
    publish("1.0.2");
    ulsp::test::Route route;
    route.body = ulsp::test::archive_of(released());
    route.meanwhile = [&] { // the install script, with a newer one
        spit(binary(), "ulsp 1.0.3");
        fs::last_write_time(binary(), fs::last_write_time(binary()) + 5s);
    };
    github_.server.set(ulsp::test::FakeGithub::archive_path("1.0.2"), route);
    EXPECT_EQ(run(here()), "held");
    EXPECT_EQ(slurp(binary()), "ulsp 1.0.3");
}

TEST_F(AutoUpdate, WhatAPersonRolledBackFromDoesNotComeBack) {
    const std::string before = starts_before();
    publish("1.0.2");
    ASSERT_EQ(run(here()), "updated");
    const Ran back = type({"--rollback"}, here("1.0.2"));
    EXPECT_EQ(outcome(back), "rolled_back");
    EXPECT_NE(back.text.find("\nautomatic updates skip 1.0.2 and wait for a newer one\n"),
              std::string::npos)
        << back.text;
    EXPECT_EQ(slurp(binary()), before);
    EXPECT_EQ(run(here(), 24h), "up_to_date");
    EXPECT_EQ(slurp(binary()), before);
    {
        const Variable stub("ULSP_STUB", "1.0.3");
        publish("1.0.3");
        EXPECT_EQ(run(here(), 48h), "updated");
    }
    EXPECT_FALSE(state().skipped);
}

TEST_F(AutoUpdate, ARollbackThatIsUndoneSkipsNothing) {
    starts_before();
    publish("1.0.2");
    ASSERT_EQ(run(here()), "updated");
    type({"--rollback"}, here("1.0.2"));
    const Ran again = type({"--rollback"}, here("1.0.1"));
    EXPECT_TRUE(slurp(binary()) == released());
    EXPECT_FALSE(state().skipped);
    EXPECT_EQ(again.text.find("skip"), std::string::npos) << again.text;
}

TEST_F(AutoUpdate, WhatDoesNotStartIsNotRolledBackTo) {
    publish("1.0.2");
    ASSERT_EQ(run(here()), "updated"); // over a file that is no program
    try {
        type({"--rollback"}, here("1.0.2"));
        ADD_FAILURE() << "it replaced a ulsp that works";
    } catch (const ulsp::core::Error& e) {
        EXPECT_NE(e.problem().find("no ulsp that runs here"), std::string::npos) << e.what();
    }
    EXPECT_TRUE(slurp(binary()) == released());
    EXPECT_EQ(slurp(ulsp::update::previous_path(binary())), "ulsp 1.0.1");
    EXPECT_FALSE(state().skipped);
}

TEST_F(AutoUpdate, ARollbackThatFailsIsNoChoice) {
    EXPECT_THROW(type({"--rollback"}, here()), ulsp::core::Error);
    EXPECT_FALSE(state().skipped);
}

TEST_F(AutoUpdate, AVersionAPersonAskedForStaysUntilTheyUpdate) {
    publish("1.0.2");
    ulsp::test::Route route; // what `--version` asks for: the release alone
    route.body = R"({"tag_name":"v1.0.1","prerelease":false,"assets":[]})";
    github_.server.set("/repos/o/r/releases/tags/v1.0.1", route);
    const Ran pinned = type({"--version", "1.0.1"}, here());
    EXPECT_EQ(outcome(pinned), "up_to_date");
    EXPECT_NE(pinned.text.find("automatic updates stay off until `ulsp update` without --version, "
                               "or `ulsp update --auto on`\n"),
              std::string::npos)
        << pinned.text;
    EXPECT_FALSE(due(here()));
    EXPECT_EQ(run(here()), "held");
    const auto standing = ulsp::update::update_standing(here());
    EXPECT_EQ(standing.line, "not automatic: off since `ulsp update --version 1.0.1`; "
                             "`ulsp update --auto on` turns it on again");

    // Looking is no choice, and neither is an update that failed.
    type({"--check"}, here());
    EXPECT_TRUE(state().pinned);
    EXPECT_THROW(type({"--version", "1.0.9"}, here()), ulsp::core::Error);
    EXPECT_EQ(state().pinned, parse_version("1.0.1"));
    type({"--auto", "on"}, here());
    EXPECT_TRUE(due(here()));

    type({"--version", "1.0.1"}, here());
    EXPECT_FALSE(due(here()));
    EXPECT_EQ(outcome(type({}, here())), "updated");
    EXPECT_FALSE(state().pinned);
    EXPECT_TRUE(due(here("1.0.2")));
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
                const Ran ran = ulsp::test::run_handler([&](ulsp::cli::Output& out) {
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
