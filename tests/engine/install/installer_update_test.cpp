// `ulsp install` over an entry an older ulsp wrote: replaced in place, one command,
// and uninstall still gives back what was there before the first install.
#include "engine/install/command.hpp"
#include "engine/update/verify.hpp"
#include "installer_fixture.hpp"

#if !defined(_WIN32)
#include <sys/wait.h>
#include <unistd.h>
#endif

#include <functional>

namespace {

using namespace ulsp::test::install_fixture;
using ulsp::install::ClientPlan;
using ulsp::install::InstallObserver;
using ulsp::install::InstallStep;

class InstallUpdateTest : public InstallFixture {
protected:
    /// What an older ulsp planned: another command, and other instructions.
    ClientPlan old_plan(std::string_view client, bool hooks = false) const {
        const LaunchCommand runner{"/old/bin/ulsp", {"serve", "--mcp", "--no-daemon"}};
        ClientPlan out = plan_client(client, env_, runner, hooks).value();
        for (auto& edit : out.edits) {
            if (auto* block = std::get_if<ulsp::install::BlockEdit>(&edit.edit)) {
                block->body = "old words\n" + block->body;
            }
        }
        return out;
    }

    ClientPlan new_plan(std::string_view client, bool hooks = false) const {
        return ulsp::install::plan_install(client, env_, launch_, hooks).value();
    }

    std::string run(const ClientPlan& plan, bool dry_run = false) const {
        const auto done = ulsp::install::install_client(plan, records_, dry_run);
        EXPECT_TRUE(done) << (done ? "" : done.error().what());
        return done ? done.value() : "";
    }

    void start(bool existing) const {
        fs::remove_all(env_.home);
        fs::remove_all(root_.path() / "state");
        fs::create_directories(env_.home);
        if (existing) {
            spit(config(), "{\n  // mine\n  \"starts\": 1\n}\n");
            spit(claude_md(), "# Mine\n");
            spit(settings(), "{\"model\":\"opus\"}\n");
        }
    }

    fs::path config() const { return env_.home / ".claude.json"; }

    fs::path claude_md() const { return env_.home / ".claude" / "CLAUDE.md"; }

    fs::path settings() const { return env_.home / ".claude" / "settings.json"; }

    /// Home as a first install of `plan` leaves it.
    std::map<std::string, std::string> installed(const ClientPlan& plan, bool existing) const {
        start(existing);
        run(plan);
        return snapshot(env_.home);
    }
};

INSTANTIATE_TEST_SUITE_P(Umask, InstallUpdateTest, ulsp::test::umasks());

TEST_P(InstallUpdateTest, AnUpdateEqualsAFreshInstallAndUninstallsToTheOriginal) {
    for (const std::string_view client : ulsp::install::client_names()) {
        for (const bool existing : {true, false}) {
            SCOPED_TRACE(std::string(client) + (existing ? ", existing" : ", empty"));
            const auto fresh = installed(new_plan(client), existing);
            start(existing);
            const auto before = snapshot(env_.home);
            run(old_plan(client));
            ASSERT_NE(snapshot(env_.home), fresh);
            EXPECT_EQ(ulsp::install::outdated_clients(env_, launch_, records_),
                      std::vector<std::string>{std::string(client)});
            EXPECT_NE(run(new_plan(client)).find("updated "), std::string::npos);
            EXPECT_EQ(snapshot(env_.home), fresh);
            EXPECT_TRUE(ulsp::install::outdated_clients(env_, launch_, records_).empty());
            EXPECT_NE(run(new_plan(client)).find("already installed"), std::string::npos);
            EXPECT_EQ(snapshot(env_.home), fresh);
            uninstall(client);
            EXPECT_EQ(snapshot(env_.home), before);
        }
    }
}

TEST_P(InstallUpdateTest, APlainInstallKeepsAndUpdatesTheHooks) {
    const auto fresh = installed(new_plan("claude", true), true);
    start(true);
    const auto before = snapshot(env_.home);
    run(old_plan("claude", true));
    run(new_plan("claude")); // no --hooks
    EXPECT_NE(slurp(settings()).find("/opt/ulsp/bin/ulsp hook pre-tool-use"), std::string::npos)
        << slurp(settings());
    EXPECT_EQ(snapshot(env_.home), fresh);
    const auto undone = ulsp::install::uninstall_client(new_plan("claude"), records_, false);
    ASSERT_TRUE(undone);
    EXPECT_EQ(snapshot(env_.home), before);
}

// Planned before an older ulsp recorded its hook, run after: what is installed is
// read under the install lock, so the hook is updated all the same.
TEST_P(InstallUpdateTest, AHookRecordedAfterPlanningIsUpdatedToo) {
    const auto fresh = installed(new_plan("claude", true), true);
    start(true);
    const ClientPlan plain = new_plan("claude");
    run(old_plan("claude", true));
    run(plain);
    EXPECT_EQ(snapshot(env_.home), fresh);
    EXPECT_TRUE(ulsp::install::outdated_clients(env_, launch_, records_).empty());
}

TEST_P(InstallUpdateTest, AnInstallWithoutHooksGetsNoneFromAnUpdate) {
    start(true);
    run(old_plan("claude"));
    run(new_plan("claude"));
    EXPECT_EQ(slurp(settings()), "{\"model\":\"opus\"}\n");
}

// The hook asked for later is the one asked for at once, and as easily taken back.
TEST_P(InstallUpdateTest, HooksAskedForAfterAPlainInstallAreAdded) {
    for (const bool existing : {true, false}) {
        SCOPED_TRACE(existing ? "existing" : "empty");
        const auto fresh = installed(new_plan("claude", true), existing);
        for (const ClientPlan& earlier : {new_plan("claude"), old_plan("claude")}) {
            start(existing);
            const auto before = snapshot(env_.home);
            run(earlier);
            const auto plain = snapshot(env_.home);
            const auto preview = run(new_plan("claude", true), true);
            EXPECT_NE(preview.find("PreToolUse"), std::string::npos) << preview;
            EXPECT_TRUE(preview.ends_with("dry run: nothing written\n")) << preview;
            EXPECT_EQ(snapshot(env_.home), plain);

            const auto report = run(new_plan("claude", true));
            EXPECT_NE(report.find("wrote " + settings().string()), std::string::npos) << report;
            EXPECT_NE(report.find("the Grep/Glob hook runs from the next session"),
                      std::string::npos)
                << report;
            EXPECT_EQ(snapshot(env_.home), fresh);
            EXPECT_NE(run(new_plan("claude", true)).find("already installed"), std::string::npos);
            uninstall("claude");
            EXPECT_EQ(snapshot(env_.home), before);
        }
    }
}

// A hook list of the user's own is refused before anything else is written.
TEST_P(InstallUpdateTest, HooksThatCannotBeAddedChangeNothing) {
    start(true);
    spit(settings(), R"({"hooks":{"PreToolUse":[]}})");
    run(old_plan("claude"));
    const auto before = snapshot(env_.home);
    const auto refused = ulsp::install::install_client(new_plan("claude", true), records_, false);
    ASSERT_FALSE(refused);
    EXPECT_NE(std::string(refused.error().what()).find(settings().string()), std::string::npos)
        << refused.error().what();
    EXPECT_EQ(snapshot(env_.home), before);
}

TEST_P(InstallUpdateTest, TheUsersOtherChangesSurviveUpdateAndUninstall) {
    start(true);
    run(old_plan("claude"));
    std::string text = slurp(config());
    text.replace(text.find("\"starts\": 1"), 11, "\"starts\": 2");
    spit(config(), text);
    spit(claude_md(), slurp(claude_md()) + "\n# Added after ulsp\n");
    run(new_plan("claude"));
    EXPECT_NE(slurp(config()).find("\"starts\": 2"), std::string::npos);
    EXPECT_NE(slurp(config()).find("/opt/ulsp/bin/ulsp"), std::string::npos);
    EXPECT_EQ(slurp(config()).find("/old/bin/ulsp"), std::string::npos);
    EXPECT_EQ(slurp(claude_md()).find("old words"), std::string::npos);
    EXPECT_TRUE(slurp(claude_md()).ends_with("\n# Added after ulsp\n")) << "replaced in place";
    EXPECT_NE(run(new_plan("claude")).find("already installed"), std::string::npos);
    uninstall("claude");
    EXPECT_EQ(slurp(config()), "{\n  // mine\n  \"starts\": 2\n}\n");
    EXPECT_EQ(slurp(claude_md()), "# Mine\n\n# Added after ulsp\n");
}

// How Codex asks before a tool runs, or an `env`: tables of their own, beside ulsp's block.
TEST_P(InstallUpdateTest, ATableBelowTheOneOfUlspIsTheUsersAndStopsNothing) {
    const auto file = env_.codex_home / "config.toml";
    const std::string theirs = "\n[mcp_servers.ulsp.tools.explore]\napproval_mode = \"approve\"\n";
    start(false);
    run(old_plan("codex"));
    spit(file, slurp(file) + theirs);
    using State = ulsp::cli::ClientSetup::State;
    const auto state = [&] {
        for (const auto& setup : ulsp::install::client_setups(env_, launch_, records_)) {
            if (setup.client == "codex") {
                return setup.state;
            }
        }
        return State::absent;
    };
    EXPECT_EQ(state(), State::outdated);
    run(new_plan("codex"));
    EXPECT_EQ(slurp(file).find("/old/bin/ulsp"), std::string::npos) << slurp(file);
    EXPECT_NE(slurp(file).find("[mcp_servers.ulsp]\ncommand = \"/opt/ulsp/bin/ulsp\""),
              std::string::npos)
        << slurp(file);
    EXPECT_TRUE(slurp(file).ends_with(theirs)) << slurp(file);
    EXPECT_EQ(state(), State::current);
    uninstall("codex");
    EXPECT_EQ(slurp(file), theirs);
    run(new_plan("codex")); // the table may come after those below it
    EXPECT_EQ(state(), State::current);
}

// An update that kept the user's change keeps no claim to the whole file: the
// first install's bytes, written back by the user afterwards, are theirs now.
TEST_P(InstallUpdateTest, AFileAnUpdateSharedWithTheUserIsNeverDeletedWhole) {
    start(false);
    run(old_plan("claude"));
    const std::string first = slurp(config());
    std::string text = first;
    text.insert(text.find('{') + 1, "\n  \"theirs\": true,");
    spit(config(), text);
    run(new_plan("claude"));
    ASSERT_NE(slurp(config()).find("\"theirs\""), std::string::npos);
    spit(config(), first); // in place: the file the update published, rewritten
    uninstall("claude");
    EXPECT_TRUE(fs::exists(config())) << "uninstall deleted a file the user wrote";
}

// The advisory and the update read the same preflight: an update that would stop
// at a later config is not offered because the first one is outdated.
TEST_P(InstallUpdateTest, AnUpdateThatWouldStopIsNotAdvertised) {
    start(true);
    run(old_plan("claude"));
    const auto last = records_ / "claude" / "1.orig";
    ASSERT_TRUE(fs::exists(last)) << "the second config's saved original";
    fs::remove(last);
    EXPECT_TRUE(ulsp::install::outdated_clients(env_, launch_, records_).empty());
    const auto before = snapshot(env_.home);
    EXPECT_FALSE(ulsp::install::install_client(new_plan("claude"), records_, false));
    EXPECT_EQ(snapshot(env_.home), before) << "nothing published before the stop";
}

TEST_P(InstallUpdateTest, AnEntryTheUserEditedIsLeftAndReportedTheOthersAreUpdated) {
    start(true);
    run(old_plan("claude"));
    std::string text = slurp(config());
    text.replace(text.find("--no-daemon"), 11, "--my-flag!!");
    spit(config(), text);
    const std::string report = run(new_plan("claude"));
    EXPECT_EQ(slurp(config()), text);
    EXPECT_NE(report.find("left " + config().string() + " unchanged: its mcpServers.ulsp changed"),
              std::string::npos)
        << report;
    EXPECT_EQ(slurp(claude_md()).find("old words"), std::string::npos);
    EXPECT_TRUE(ulsp::install::outdated_clients(env_, launch_, records_).empty())
        << "nothing install could update is not worth a line in `ulsp update`";
}

TEST_P(InstallUpdateTest, ADryRunShowsTheDiffAndWritesNothing) {
    start(true);
    run(old_plan("claude"));
    const auto before = snapshot(root_.path());
    const std::string report = run(new_plan("claude"), true);
    EXPECT_NE(report.find("-      \"command\": \"/old/bin/ulsp\""), std::string::npos) << report;
    EXPECT_NE(report.find("+      \"command\": \"/opt/ulsp/bin/ulsp\""), std::string::npos);
    EXPECT_NE(report.find("dry run: nothing written"), std::string::npos);
    EXPECT_EQ(snapshot(root_.path()), before);
}

TEST_P(InstallUpdateTest, ASecondInstallDuringAnUpdateIsRefused) {
    start(true);
    run(old_plan("claude"));
    int refused = 0;
    const auto done = ulsp::install::install_client(
        new_plan("claude"), records_, false, [&](InstallStep step, const fs::path&) {
            if (step == InstallStep::captured) { // the config's name is vacant right now
                refused +=
                    ulsp::install::install_client(new_plan("claude"), records_, false) ? 0 : 1;
            }
        });
    ASSERT_TRUE(done) << done.error().what();
    EXPECT_EQ(refused, 2) << "once per config";
    EXPECT_EQ(slurp(config()).find("/old/bin/ulsp"), std::string::npos);
}

TEST_P(InstallUpdateTest, AConfigSavedDuringTheUpdateIsNotOverwritten) {
    start(true);
    const auto before = slurp(claude_md());
    run(old_plan("claude"));
    const std::string mine = "{\"starts\": 9}\n";
    const auto done = ulsp::install::install_client(
        new_plan("claude"), records_, false, [&](InstallStep step, const fs::path& file) {
            if (step == InstallStep::journaled && file == config()) {
                spit(config(), mine);
            }
        });
    EXPECT_FALSE(done);
    EXPECT_EQ(slurp(config()), mine);
    run(new_plan("claude")); // the record is usable: the other config is still updated
    EXPECT_EQ(slurp(claude_md()).find("old words"), std::string::npos);
    uninstall("claude");
    EXPECT_EQ(slurp(config()), mine);
    EXPECT_EQ(slurp(claude_md()), before);
}

#if !defined(_WIN32)
constexpr int killed = 42;

/// Runs `command` in a child that ends with _exit at step number `kill`; false when
/// it ran to its end.
bool kill_at(const std::function<bool(const InstallObserver&)>& command, int kill) {
    const pid_t child = ::fork();
    if (child == 0) {
        int step = 0;
        const bool done = command([&](InstallStep, const fs::path&) {
            if (step++ == kill) {
                ::_exit(killed);
            }
        });
        ::_exit(done ? 0 : 1);
    }
    int status = 0;
    EXPECT_EQ(::waitpid(child, &status, 0), child);
    EXPECT_TRUE(WIFEXITED(status) && (WEXITSTATUS(status) == 0 || WEXITSTATUS(status) == killed));
    return WIFEXITED(status) && WEXITSTATUS(status) == killed;
}

/// Each config holds the old entry or the new one whole, or (killed with it captured)
/// is put back by the next command.
TEST_P(InstallUpdateTest, AnUpdateKilledAtAnyStepUninstallsToTheOriginalOrIsFinished) {
    for (const bool existing : {true, false}) {
        const auto old_home = installed(old_plan("claude", true), existing);
        const auto new_home = installed(new_plan("claude", true), existing);
        for (const bool finish : {false, true}) {
            for (int kill = 0;; ++kill) {
                SCOPED_TRACE("step " + std::to_string(kill) + (existing ? ", existing" : "") +
                             (finish ? ", finished" : ", uninstalled"));
                start(existing);
                const auto before = snapshot(env_.home);
                run(old_plan("claude", true));
                const bool dead = kill_at(
                    [&](const InstallObserver& at) {
                        return static_cast<bool>(
                            ulsp::install::install_client(new_plan("claude"), records_, false, at));
                    },
                    kill);
                for (const auto& file : {config(), claude_md(), settings()}) {
                    const auto rel = fs::relative(file, env_.home).generic_string();
                    if (fs::exists(file)) {
                        const auto now = slurp(file);
                        EXPECT_TRUE(now == old_home.at(rel) || now == new_home.at(rel)) << now;
                    }
                }
                if (finish) {
                    run(new_plan("claude"));
                    EXPECT_EQ(snapshot(env_.home), new_home);
                }
                const auto undone =
                    ulsp::install::uninstall_client(new_plan("claude", true), records_, false);
                ASSERT_TRUE(undone) << undone.error().what();
                EXPECT_EQ(snapshot(env_.home), before) << undone.value();
                EXPECT_FALSE(fs::exists(records_ / "claude"));
                if (!dead) {
                    EXPECT_EQ(kill, 21) << "3 configs of 7 steps: one was not reported";
                    break;
                }
            }
        }
    }
}

// Killed on the way, the next command finishes it, says how to, or takes all of it back.
TEST_P(InstallUpdateTest, AddingHooksCanBeKilledAtAnyStep) {
    const auto whole = installed(new_plan("claude", true), true);
    for (const bool finish : {false, true}) {
        for (int kill = 0;; ++kill) {
            SCOPED_TRACE("step " + std::to_string(kill) + (finish ? ", finished" : ""));
            start(true);
            const auto before = snapshot(env_.home);
            run(new_plan("claude"));
            const bool dead = kill_at(
                [&](const InstallObserver& at) {
                    return static_cast<bool>(ulsp::install::install_client(new_plan("claude", true),
                                                                           records_, false, at));
                },
                kill);
            if (finish) {
                const auto report = run(new_plan("claude", true));
                if (report.find("run `ulsp uninstall --client claude`, then") !=
                    std::string::npos) {
                    uninstall("claude");
                    run(new_plan("claude", true));
                }
                EXPECT_EQ(snapshot(env_.home), whole) << report;
            }
            uninstall("claude");
            EXPECT_EQ(snapshot(env_.home), before);
            EXPECT_FALSE(fs::exists(records_ / "claude"));
            if (!dead) {
                EXPECT_GT(kill, 3) << "the steps of one config";
                break;
            }
        }
    }
}

// Before the binary is rolled back: an update killed anywhere is settled into a
// record of one generation, no `previous` and nothing unconfirmed, as an older ulsp
// reads it.
TEST_P(InstallUpdateTest, SettlingLeavesARecordAnOlderUlspReads) {
    const auto old_home = installed(old_plan("claude", true), true);
    for (int kill = 0;; ++kill) {
        SCOPED_TRACE("step " + std::to_string(kill));
        start(true);
        const auto before = snapshot(env_.home);
        run(old_plan("claude", true));
        const bool dead = kill_at(
            [&](const InstallObserver& at) {
                return static_cast<bool>(
                    ulsp::install::install_client(new_plan("claude"), records_, false, at));
            },
            kill);
        const auto settled = ulsp::install::settle_installs(records_);
        ASSERT_TRUE(settled) << settled.error().what();
        const std::string record = slurp(records_ / "claude" / "record.json");
        EXPECT_EQ(record.find("\"previous\""), std::string::npos) << record;
        EXPECT_EQ(record.find("\"applied\":false"), std::string::npos) << record;
        const auto now = snapshot(env_.home);
        for (const auto& [rel, text] : now) {
            if (old_home.contains(rel) && text != old_home.at(rel)) {
                EXPECT_NE(record.find(ulsp::update::sha256_hex(text)), std::string::npos)
                    << rel << ": the record holds what the config holds";
            }
        }
        const auto undone =
            ulsp::install::uninstall_client(new_plan("claude", true), records_, false);
        ASSERT_TRUE(undone) << undone.error().what();
        EXPECT_EQ(snapshot(env_.home), before) << undone.value();
        if (!dead) {
            break;
        }
    }
}

/// The client saves the config right after the kill: evidence by identity is gone.
TEST_P(InstallUpdateTest, AClientSavingAfterAKilledUpdateKeepsItsChange) {
    for (int kill = 0;; ++kill) {
        SCOPED_TRACE("step " + std::to_string(kill));
        start(true);
        run(old_plan("claude"));
        const bool dead = kill_at(
            [&](const InstallObserver& at) {
                return static_cast<bool>(
                    ulsp::install::install_client(new_plan("claude"), records_, false, at));
            },
            kill);
        std::string text = slurp(config());
        const auto starts = text.find("\"starts\": 1");
        const bool saved = starts != std::string::npos; // else killed with it captured
        if (saved) {
            text.replace(starts, 11, "\"starts\": 2");
            spit(env_.home / "client.tmp", text);
            fs::rename(env_.home / "client.tmp", config());
        }
        const std::string report = uninstall("claude");
        EXPECT_EQ(slurp(config()), saved ? "{\n  // mine\n  \"starts\": 2\n}\n"
                                         : "{\n  // mine\n  \"starts\": 1\n}\n")
            << report;
        EXPECT_EQ(slurp(claude_md()), "# Mine\n");
        if (!dead) {
            break;
        }
    }
}
#endif

} // namespace
