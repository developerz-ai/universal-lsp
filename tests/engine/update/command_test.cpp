// `ulsp update …` as its row of the command table and its handler see it: which flags
// exclude each other, and what an offline one answers. No network.
#include "../cli/command_output.hpp"
#include "engine/update/command.hpp"

#include <gtest/gtest.h>

#include <string>
#include <string_view>
#include <vector>

namespace {

using ulsp::cli::UsageError;
using ulsp::test::parse_line;
using ulsp::update::Channel;
using ulsp::update::update_command;
using ulsp::update::UpdateCommand;

UpdateCommand command(std::vector<std::string_view> flags) {
    flags.insert(flags.begin(), "update");
    return update_command(parse_line(flags));
}

std::string refusal(const std::vector<std::string_view>& flags) {
    try {
        static_cast<void>(command(flags));
    } catch (const UsageError& e) {
        return e.problem();
    }
    ADD_FAILURE() << "accepted";
    return {};
}

TEST(EngineUpdateCommand, EveryFlagReachesTheCommand) {
    const auto parsed = command({"--check", "--channel", "beta"});
    EXPECT_TRUE(parsed.check_only);
    EXPECT_FALSE(parsed.dry_run);
    EXPECT_EQ(parsed.channel, Channel::beta);
    EXPECT_EQ(parsed.action, UpdateCommand::Action::update);
    EXPECT_TRUE(command({"--dry-run", "--json"}).dry_run);
    EXPECT_EQ(command({}).channel, Channel::stable);
    EXPECT_EQ(command({"--version", "0.2.1"}).pinned->to_string(), "0.2.1");
    EXPECT_EQ(command({"--rollback"}).action, UpdateCommand::Action::rollback);
    EXPECT_EQ(command({"--rollback", "--json"}).action, UpdateCommand::Action::rollback);
    EXPECT_EQ(command({"--notice=on"}).action, UpdateCommand::Action::notice_on);
    EXPECT_EQ(command({"--notice", "off"}).action, UpdateCommand::Action::notice_off);
    EXPECT_EQ(command({"--auto", "on"}).action, UpdateCommand::Action::auto_on);
    EXPECT_EQ(command({"--auto", "off", "--json"}).action, UpdateCommand::Action::auto_off);
    EXPECT_EQ(command({"--auto=run"}).action, UpdateCommand::Action::auto_run);
}

TEST(EngineUpdateCommand, OptionsThatExcludeEachOtherAreRefusedByName) {
    EXPECT_EQ(refusal({"--rollback", "--check"}), "--rollback takes no other option");
    EXPECT_EQ(refusal({"--notice", "on", "--dry-run"}), "--notice takes no other option");
    EXPECT_EQ(refusal({"--version", "1.0.0", "--channel", "beta"}), "--version pins one release");
    EXPECT_EQ(refusal({"--version", "latest"}), "--version is 'latest'");
    EXPECT_EQ(refusal({"--channel", "nightly"}), "--channel is 'nightly'");
    EXPECT_EQ(refusal({"--notice", "maybe"}), "--notice is 'maybe'");
    EXPECT_EQ(refusal({"--auto", "on", "--version", "1.0.0"}), "--auto takes no other option");
    EXPECT_EQ(refusal({"--auto", "daily"}), "--auto is 'daily'");
}

// One path, no alias: the old spelling is refused before any flag is read, so
// `self-update --rollback` in an old script cannot swap a binary.
TEST(EngineUpdateCommand, TheOldVerbIsRefusedNamingItsReplacement) {
    for (const std::string_view flag : {"--help", "--rollback", "--notice"}) {
        try {
            static_cast<void>(parse_line({"self-update", flag}));
            ADD_FAILURE() << flag;
        } catch (const UsageError& e) {
            EXPECT_EQ(e.problem(), "`self-update` is now `ulsp update`") << flag;
        }
    }
}

} // namespace
