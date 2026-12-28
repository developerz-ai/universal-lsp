// What a person chose stands, whatever the automatic update does (ADR 0033): off, a version of
// their own, a rollback, a binary they installed meanwhile.
#include "auto_update_fixture.hpp"
#include "engine/update/replace.hpp"

#include <gtest/gtest.h>

#include <filesystem>
#include <string>

namespace ulsp::test {
namespace {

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
    Route route;
    route.body = archive_of(released());
    route.meanwhile = [&] { type({"--auto", "off"}, here()); };
    github_.server.set(FakeGithub::archive_path("1.0.2"), route);
    EXPECT_EQ(run(here()), "held");
    expect_untouched();
    EXPECT_FALSE(state().automatic) << "what it wrote after that kept the choice";
    EXPECT_EQ(state().last_result, "given up: turned off with `ulsp update --auto off`");
}

TEST_F(AutoUpdate, ABinaryInstalledWhileItDownloadsIsNotReplaced) {
    publish("1.0.2");
    Route route;
    route.body = archive_of(released());
    route.meanwhile = [&] { // the install script, with a newer one
        spit(binary(), "ulsp 1.0.3");
        fs::last_write_time(binary(), fs::last_write_time(binary()) + 5s);
    };
    github_.server.set(FakeGithub::archive_path("1.0.2"), route);
    EXPECT_EQ(run(here()), "held");
    EXPECT_EQ(slurp(binary()), "ulsp 1.0.3");
    EXPECT_EQ(state().last_result, "given up: " + binary().string() + " is another one by now");
    EXPECT_FALSE(due(here("1.0.3"), 59min));
    EXPECT_TRUE(due(here("1.0.3"), 1h)) << "it came to no end: the next one does not wait a day";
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
    Route route; // what `--version` asks for: the release alone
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

} // namespace
} // namespace ulsp::test
