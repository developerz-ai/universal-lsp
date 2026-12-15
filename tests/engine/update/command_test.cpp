// `ulsp update …` as the command line sees it: which argv the verb claims,
// what the retired `self-update` spelling answers, and the usage text. No network.
#include "engine/update/command.hpp"

#include <gtest/gtest.h>

#include <array>
#include <iostream>
#include <sstream>
#include <string>
#include <string_view>

namespace {

using ulsp::update::run_update_command;
using ulsp::update::UpdateCommand;

/// Collects what a stream is sent for as long as it lives.
class Captured {
public:
    explicit Captured(std::ostream& stream)
        : stream_(stream), previous_(stream.rdbuf(text_.rdbuf())) {}

    ~Captured() { stream_.rdbuf(previous_); }

    Captured(const Captured&) = delete;
    Captured& operator=(const Captured&) = delete;

    std::string text() const { return text_.str(); }

private:
    std::ostream& stream_;
    std::ostringstream text_;
    std::streambuf* previous_;
};

TEST(EngineUpdateCommand, UpdateIsTheVerb) {
    const Captured out(std::cout);
    const Captured err(std::cerr);
    const std::array<std::string_view, 2> args{"update", "--help"};
    EXPECT_EQ(run_update_command(args), 0);
    EXPECT_EQ(out.text(), ulsp::update::update_usage());
    EXPECT_EQ(err.text(), "");
}

TEST(EngineUpdateCommand, UsageNamesOnlyTheNewVerb) {
    const std::string_view usage = ulsp::update::update_usage();
    EXPECT_TRUE(usage.starts_with("usage: ulsp update [--check]")) << usage;
    EXPECT_NE(usage.find("ulsp update --rollback"), std::string_view::npos);
    EXPECT_NE(usage.find("ulsp update --notice on|off"), std::string_view::npos);
    EXPECT_EQ(usage.find("self-update"), std::string_view::npos);
}

TEST(EngineUpdateCommand, BadUsageNamesTheNewVerbAndExitsTwo) {
    const Captured err(std::cerr);
    const std::array<std::string_view, 2> args{"update", "--bogus"};
    EXPECT_EQ(run_update_command(args), 2);
    EXPECT_NE(err.text().find("ulsp update"), std::string::npos) << err.text();
    EXPECT_EQ(err.text().find("self-update"), std::string::npos) << err.text();
}

// One path, no alias: the old spelling is refused before any flag is read, so
// `self-update --rollback` in an old script cannot swap a binary. Every argv
// here is one that would stay offline and replace nothing if the refusal ever
// regressed (help, and two usage errors); a bare `self-update` would update
// this test binary for real.
TEST(EngineUpdateCommand, TheOldVerbIsRefusedWithOneLineNamingItsReplacement) {
    for (const auto& argv : {
             std::array<std::string_view, 3>{"self-update", "--help", "--help"},
             std::array<std::string_view, 3>{"self-update", "--rollback", "--check"},
             std::array<std::string_view, 3>{"self-update", "--notice", "--help"},
         }) {
        const Captured out(std::cout);
        const Captured err(std::cerr);
        EXPECT_EQ(run_update_command(argv), 2) << argv[1];
        EXPECT_EQ(err.text(), "ulsp: `self-update` is now `ulsp update`\n") << argv[1];
        EXPECT_EQ(out.text(), "") << argv[1];
    }
}

TEST(EngineUpdateCommand, ClaimsOnlyItsOwnFirstArgument) {
    const Captured out(std::cout);
    const Captured err(std::cerr);
    // `ulsp plugin update` belongs to the plugin command, whatever follows it.
    for (const auto& argv : {
             std::array<std::string_view, 3>{"plugin", "update", "--help"},
             std::array<std::string_view, 3>{"plugin", "update", "self-update"},
             std::array<std::string_view, 3>{"serve", "--mcp", "update"},
             std::array<std::string_view, 3>{"--help", "update", "--check"},
         }) {
        EXPECT_EQ(run_update_command(argv), std::nullopt) << argv[0] << ' ' << argv[1];
    }
    EXPECT_EQ(run_update_command({}), std::nullopt);
    EXPECT_EQ(out.text(), "");
    EXPECT_EQ(err.text(), "");
}

TEST(EngineUpdateCommand, EveryFlagParsesAsBefore) {
    const std::array<std::string_view, 6> flags{"--check", "--dry-run", "--channel",
                                                "beta",    "--notice",  "on"};
    const auto parsed = ulsp::update::parse_update_command(flags);
    ASSERT_TRUE(parsed);
    EXPECT_TRUE(parsed.value().check_only);
    EXPECT_TRUE(parsed.value().dry_run);
    EXPECT_EQ(parsed.value().channel, ulsp::update::Channel::beta);
    EXPECT_EQ(parsed.value().action, UpdateCommand::Action::notice_on);

    const std::array<std::string_view, 2> pinned{"--version", "0.2.1"};
    const auto pin = ulsp::update::parse_update_command(pinned);
    ASSERT_TRUE(pin);
    ASSERT_TRUE(pin.value().pinned);
    EXPECT_EQ(pin.value().pinned->to_string(), "0.2.1");

    const std::array<std::string_view, 1> rollback{"--rollback"};
    const auto back = ulsp::update::parse_update_command(rollback);
    ASSERT_TRUE(back);
    EXPECT_EQ(back.value().action, UpdateCommand::Action::rollback);

    const std::array<std::string_view, 1> bogus{"--bogus"};
    const auto bad = ulsp::update::parse_update_command(bogus);
    ASSERT_FALSE(bad);
    EXPECT_NE(std::string_view(bad.error().what()).find("ulsp update"), std::string_view::npos);
}

} // namespace
