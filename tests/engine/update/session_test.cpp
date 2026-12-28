// Sessions that keep their ulsp up to date (ADR 0033), as processes: an installed ulsp of an
// older version, an agent that connects to it, GitHub on loopback, and the ulsp just built as
// the new release. What one update does inside is in auto_update_test.cpp.
#if defined(__linux__)
#include "../daemon/activation.hpp"
#endif
#include "../daemon/daemon_fixture.hpp"
#include "engine/core/file_lock.hpp"
#include "engine/core/handles.hpp"
#include "engine/core/move_file.hpp"
#include "engine/update/replace.hpp"
#include "engine/update/state.hpp"
#include "engine/version.h"
#include "fake_github.hpp"

#include <algorithm>
#include <future>
#include <utility>
#include <vector>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace {

namespace fs = std::filesystem;
using namespace std::chrono_literals;
using namespace ulsp;
using test::field;

std::string slurp(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    std::stringstream text;
    text << in.rdbuf();
    return text.str();
}

class UpdatingSession : public test::DaemonWorld {
protected:
    UpdatingSession() {
        // A person's machine, wherever this runs.
        for (const char* name : {"CI", "DO_NOT_TRACK", "ULSP_NO_UPDATE_CHECK"}) {
            extra_env_[name] = "";
        }
        extra_env_["XDG_STATE_HOME"] = (home() / "state").string();
        extra_env_["TEST_RELEASES"] = github_.api();
        fs::create_directories(binary().parent_path());
        fs::copy_file(ULSP_OLD, binary());
        test::make_chain_repo(repo("a"), "alpha", 3);
    }

    fs::path binary() const {
        const fs::path name = fs::path(ULSP_OLD).extension();
        return home() / "bin" / ("ulsp" + name.string());
    }

    fs::path state_dir() const {
#if defined(_WIN32)
        return cache() / "ulsp"; // LOCALAPPDATA
#else
        return home() / "state" / "ulsp";
#endif
    }

    update::UpdateState state() const {
        const auto state = update::load_state(state_dir());
        EXPECT_TRUE(state) << state.error().what();
        return state ? state.value() : update::UpdateState{};
    }

    /// The installed ulsp, whichever it is by now.
    std::unique_ptr<test::Process> start(const std::vector<std::string>& args) const {
        std::vector<std::string> argv = {binary().string()};
        argv.insert(argv.end(), args.begin(), args.end());
        return std::make_unique<test::Process>(argv, repo("a"), env());
    }

    Session connect() const {
        Session s = connecting();
        s.client->initialize();
        return s;
    }

    /// The same, before its first request.
    Session connecting() const {
        Session s;
        s.process = start({"serve", "--mcp"});
        s.client = std::make_unique<test::McpClient>(*s.process);
        return s;
    }

    bool updated() const {
        return test::wait_until([&] { return state().last_update.has_value(); }, 60s);
    }

    static std::string output(test::Process& process) {
        std::string text;
        while (const auto line = process.read_line(60s)) {
            text += *line + "\n";
        }
        process.wait();
        return text;
    }

    /// The version of the daemon that answers, by its own word in the handshake.
    std::string daemon_version() const {
        const auto stream = daemon::connect_local(socket());
        EXPECT_TRUE(stream);
        if (!stream) {
            return {};
        }
        EXPECT_TRUE(daemon::write_all(
            stream->get(),
            daemon::encode(daemon::Hello{version_string(), daemon::ClientKind::control, home()}) +
                "stats\n"));
        const auto reply = daemon::parse_reply(
            daemon::read_line(stream->get(), daemon::max_handshake_line).value_or(""));
        return reply ? reply.value().version : reply.error().what();
    }

    /// The release's program for what never runs it as an ulsp: small, and quick to fetch.
    void publish_stub() {
        extra_env_["ULSP_STUB"] = version_string();
        github_.publish({version_string(), slurp(ULSP_RELEASE_STUB)});
    }

    bool logged(std::string_view text) const {
        return test::wait_until([&] { return daemon_log().find(text) != std::string::npos; }, 15s);
    }

    bool updater_finished() const {
        return test::wait_until(
            [&] { return core::FileLock::try_lock(state_dir() / "update.lock").has_value(); });
    }

#if defined(_WIN32)
    enum class WhileBusy{release, exhaust, turn_off};

    void with_busy_binary(WhileBusy action) {
        using Block = std::pair<core::WinHandle, DWORD>;
        const auto blocked = std::make_shared<std::promise<Block>>();
        auto result = blocked->get_future();
        const auto acquired = std::make_shared<bool>(false);
        github_.meanwhile = [target = binary(), blocked, acquired] {
            if (std::exchange(*acquired, true)) {
                return;
            }
            auto reader = core::own_handle(
                ::CreateFileW(target.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                              nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
            const HANDLE raw = ::CreateFileW(
                target.c_str(), DELETE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
            const DWORD refusal = raw == INVALID_HANDLE_VALUE ? ::GetLastError() : ERROR_SUCCESS;
            const auto probe = core::own_handle(raw);
            blocked->set_value(Block{std::move(reader), refusal});
        };
        github_.publish({version_string(), slurp(ULSP_BINARY)});
        const auto first = connecting();
        ASSERT_EQ(result.wait_for(15s), std::future_status::ready);
        auto [reader, refusal] = result.get();
        ASSERT_NE(reader, nullptr);
        ASSERT_EQ(refusal, ERROR_SHARING_VIOLATION);
        const auto waiting = [&] {
            return daemon_log().find("automatic update: waiting for the installed binary") !=
                   std::string::npos;
        };
        const auto terminal = [&] {
            const auto saved = state();
            return !saved.last_result.empty() && saved.last_result != "started, and did not finish";
        };
        ASSERT_TRUE(test::wait_until([&] { return waiting() || terminal(); }, 15s)) << daemon_log();
        if (action == WhileBusy::turn_off) {
            ASSERT_TRUE(waiting()) << daemon_log();
            ASSERT_TRUE(update::change_state(state_dir(), [](auto& s) { s.automatic = false; }));
            ASSERT_TRUE(updater_finished());
            EXPECT_TRUE(logged("turned off with")) << daemon_log();
            EXPECT_FALSE(state().last_update);
            EXPECT_TRUE(slurp(binary()) == slurp(ULSP_OLD));
            EXPECT_EQ(github_.asked(), 1);
            EXPECT_EQ(slurp(update::state_file(state_dir())).find("retry_busy"), std::string::npos);
            return;
        }
        if (action == WhileBusy::exhaust) {
            ASSERT_TRUE(waiting()) << daemon_log();
            ASSERT_TRUE(logged("automatic update: installed binary is busy")) << daemon_log();
            ASSERT_TRUE(updater_finished());
            EXPECT_TRUE(slurp(binary()) == slurp(ULSP_OLD));
            EXPECT_FALSE(state().last_update);
            EXPECT_TRUE(state().last_check);
            EXPECT_NE(slurp(update::state_file(state_dir())).find(R"("retry_busy":true)"),
                      std::string::npos);
            const auto doctor = output(*start({"doctor"}));
            EXPECT_NE(doctor.find("installed binary is busy"), std::string::npos) << doctor;
            EXPECT_EQ(doctor.find("this user may not replace"), std::string::npos) << doctor;
            const auto still_busy = connect();
            EXPECT_EQ(field(still_busy.client->tool("status"), "version"), old_version_);
            EXPECT_EQ(github_.asked(), 1);
            reader.reset();
            // A session that starts once the handle is gone can retry without a clock change.
            const auto retry = connect();
            ASSERT_TRUE(updated()) << state().last_result << '\n' << daemon_log();
            EXPECT_EQ(github_.asked(), 2);
        } else {
            if (waiting()) {
                reader.reset();
            }
            ASSERT_TRUE(test::wait_until(terminal, 60s)) << daemon_log();
            ASSERT_TRUE(state().last_update) << state().last_result << '\n' << daemon_log();
            EXPECT_EQ(github_.asked(), 1);
        }
        EXPECT_EQ(slurp(update::state_file(state_dir())).find("retry_busy"), std::string::npos);
        EXPECT_TRUE(slurp(binary()) == slurp(ULSP_BINARY));
        first.client->initialize();
        EXPECT_EQ(field(first.client->tool("status"), "version"), old_version_);
        const auto next = connect();
        EXPECT_EQ(field(next.client->tool("status"), "version"), version_string());
    }
#endif

    const std::string old_version_ = std::to_string(ULSP_VERSION_MAJOR) + ".0.0-old";
    test::FakeGithub github_{std::chrono::system_clock::now()};
};

TEST_F(UpdatingSession, TheNextOneIsAnsweredByTheNewVersion) {
    github_.publish({version_string(), slurp(ULSP_BINARY)});
    auto first = connect();
    const std::string old_pid = field(first.client->tool("status"), "pid");
    ASSERT_NE(old_pid, "");
    ASSERT_TRUE(test::wait_until([&] { return state().last_update.has_value(); }, 60s))
        << state().last_result << "\n"
        << daemon_log();
    EXPECT_EQ(state().last_update->to.to_string(), version_string());
    EXPECT_TRUE(slurp(binary()) == slurp(ULSP_BINARY));
    EXPECT_NE(
        daemon_log().find("automatic update: updated " + old_version_ + " to " + version_string()),
        std::string::npos);

    // Nothing was done to the session that is open.
    EXPECT_EQ(field(first.client->tool("status"), "pid"), old_pid);
    EXPECT_EQ(daemon_version(), old_version_);

    auto next = connect();
    const std::string new_pid = field(next.client->tool("status"), "pid");
    EXPECT_NE(new_pid, "");
    EXPECT_NE(new_pid, old_pid);
    EXPECT_EQ(daemon_version(), version_string());
    EXPECT_EQ(field(first.client->tool("status"), "pid"), old_pid) << "still its own daemon";

    first.process->close_input();
    EXPECT_EQ(first.process->wait(), 0);
    EXPECT_TRUE(test::wait_until([&] {
        return !alive(static_cast<ProcessId>(std::stoll(old_pid)));
    })) << "the old daemon goes with its last session";
    EXPECT_EQ(github_.asked(), 1);
}

#if defined(_WIN32)
TEST_F(UpdatingSession, ASharingViolationClearsDuringTheWait) {
    with_busy_binary(WhileBusy::release);
}

TEST_F(UpdatingSession, ASharingViolationThatOutlastsTheWaitRetriesNextSession) {
    with_busy_binary(WhileBusy::exhaust);
}

TEST_F(UpdatingSession, TurningUpdatesOffDuringTheSharingWaitStopsTheInstall) {
    with_busy_binary(WhileBusy::turn_off);
}
#endif

// Its daemon goes some time after the update, as at a restart, a crash or for want of memory.
// The shim is the old binary still. In its place is the new one: that is what it starts, and
// what takes the session.
TEST_F(UpdatingSession, AnOpenSessionGoesOnAtTheNewVersion) {
    std::promise<void> answered; // or the daemon has made way before it is asked anything
    github_.meanwhile = [first = answered.get_future().share()] { first.wait_for(60s); };
    github_.publish({version_string(), slurp(ULSP_BINARY)});
    const auto session = connect();
    const std::string before = session.client->tool("status");
    EXPECT_EQ(daemon_version(), old_version_); // `status` is of the library on macOS, not of it
    answered.set_value();
    ASSERT_TRUE(updated()) << state().last_result << "\n" << daemon_log();
    const auto old_daemon = static_cast<ProcessId>(std::stoll(field(before, "pid")));
    ASSERT_TRUE(terminate(old_daemon));
    ASSERT_TRUE(test::wait_until([&] { return !alive(old_daemon); }));

    const std::string after = session.client->tool("status");
    EXPECT_EQ(field(after, "version"), version_string());
    EXPECT_NE(session.client->tool("search", R"({"query":"alphaFn1"})").find("alpha_1.ts"),
              std::string::npos);
    const auto next = connect();
    EXPECT_EQ(field(next.client->tool("status"), "pid"), field(after, "pid"))
        << "one daemon for the old shim and the new";
    session.process->close_input();
    EXPECT_EQ(session.process->read_line(), std::nullopt) << "it heard of nothing";
    EXPECT_EQ(session.process->wait(), 0);
}

#if defined(__linux__)
// systemd starts the next daemon when the last is gone, not beside it, and kills one that takes
// 30 s to go: the open sessions make way for the first client of the new version.
TEST_F(UpdatingSession, UnderAServiceManagerItsDaemonMakesWay) {
    github_.publish({version_string(), slurp(ULSP_BINARY)});
    test::Manager manager(socket());
    auto env = this->env();
    env["PATH"] = "/usr/bin:/bin";
    const auto first = connecting();
    manager.start_on_connect(binary(), env);
    first.client->initialize();
    EXPECT_EQ(field(first.client->tool("status"), "version"), old_version_);
    ASSERT_TRUE(updated()) << state().last_result << "\n" << daemon_log();

    const auto next = connecting();
    ASSERT_TRUE(manager.exits()) << "with a session still open";
    const auto started = std::to_string(manager.start_on_connect(binary(), env));
    next.client->initialize();
    EXPECT_EQ(field(next.client->tool("status"), "pid"), started);
    const std::string after = first.client->tool("status");
    EXPECT_EQ(field(after, "pid"), started);
    EXPECT_EQ(field(after, "version"), version_string());

    // `systemctl --user restart ulsp.service`
    ASSERT_EQ(::kill(manager.daemon(), SIGTERM), 0);
    ASSERT_TRUE(manager.exits());
    auto asks =
        std::async(std::launch::async, [&] { return field(first.client->tool("status"), "pid"); });
    const auto again = std::to_string(manager.start_on_connect(binary(), env));
    EXPECT_EQ(asks.get(), again);
    for (const Session* session : {&first, &next}) {
        session->process->close_input();
        EXPECT_EQ(session->process->read_line(), std::nullopt) << "it heard of nothing";
        EXPECT_EQ(session->process->wait(), 0);
    }
}
#endif

TEST_F(UpdatingSession, IsAnsweredWhileGitHubIsNot) {
    test::Route silence;
    silence.stall = true;
    github_.server.set(test::FakeGithub::recent, silence);
    auto session = connect();
    ASSERT_TRUE(test::wait_until([&] { return github_.asked() == 1; }));
    EXPECT_NE(field(session.client->tool("status"), "pid"), "");
    // The time was written first: the next session does not ask as well.
    EXPECT_TRUE(state().last_check);
    auto second = connect();
    EXPECT_NE(field(second.client->tool("status"), "pid"), "");
    EXPECT_NE(output(*start({"update", "--auto=run"})).find("another ulsp is updating now"),
              std::string::npos);
    EXPECT_EQ(github_.asked(), 1);

    github_.server.hang_up();
    EXPECT_TRUE(test::wait_until([&] { return state().last_result.starts_with("failed: "); }));
    EXPECT_EQ(slurp(update::state_file(state_dir())).find("retry_busy"), std::string::npos);
    EXPECT_NE(daemon_log().find("automatic update: failed: "), std::string::npos);
    EXPECT_EQ(field(session.client->tool("status"), "pid"),
              field(second.client->tool("status"), "pid"))
        << "and no session heard of it";
}

TEST_F(UpdatingSession, InFlightRefusalsNameWhatStoppedTheInstall) {
    // These mutations happen after release selection, on the archive response, so the
    // staged start check reaches the final policy and timestamp gate.
    for (const std::string_view reason :
         {"turned off with", "not a JSON object", "cannot read installed binary timestamp",
          "installed binary timestamp changed"}) {
        SCOPED_TRACE(reason);
        const auto target = binary();
        const auto moved = target.parent_path() / "held.exe";
        const auto file = update::state_file(state_dir());
        test::Route archive;
        archive.body = test::archive_of(slurp(ULSP_RELEASE_STUB));
        archive.meanwhile = [reason, target, moved, file] {
            if (reason == "turned off with") {
                EXPECT_TRUE(
                    update::change_state(file.parent_path(), [](auto& s) { s.automatic = false; }));
            } else if (reason == "not a JSON object") {
                std::ofstream(file, std::ios::binary | std::ios::trunc) << "[corrupt";
            } else {
                std::error_code error;
                if (reason == "cannot read installed binary timestamp") {
                    error = core::move_file(target, moved);
                } else {
                    const auto stamp = fs::last_write_time(target, error);
                    if (!error) {
                        fs::last_write_time(target, stamp - 1h, error);
                    }
                }
                EXPECT_FALSE(error) << error.message();
            }
        };
        // Publish once, then replace just the archive gate for each check.
        if (reason == "turned off with") {
            publish_stub();
        }
        const auto path = test::FakeGithub::archive_path(version_string());
        github_.server.set(path, archive);
        const auto worker = start({"update", "--auto=run"});
        const auto answer = output(*worker);
        github_.server.set(path, {});
        if (fs::exists(moved)) {
            ASSERT_FALSE(core::move_file(moved, target));
        }
        ASSERT_NE(answer.find(reason), std::string::npos) << answer;
        EXPECT_TRUE(logged(reason)) << daemon_log();
        const auto doctor = output(*start({"doctor"}));
        EXPECT_NE(doctor.find(reason), std::string::npos) << doctor;
        EXPECT_TRUE(slurp(target) == slurp(ULSP_OLD));
        if (reason == "not a JSON object") {
            EXPECT_EQ(slurp(file), "[corrupt");
        } else {
            EXPECT_EQ(slurp(file).find("retry_busy"), std::string::npos);
            EXPECT_FALSE(state().last_update);
        }
        fs::remove(file);
    }
}

TEST_F(UpdatingSession, AnUpdateKilledHalfWayLeavesEverythingAsItWas) {
    publish_stub();
    test::Route silence;
    silence.stall = true;
    const std::string archive = test::FakeGithub::archive_path(version_string());
    github_.server.set(archive, silence);
    auto update = start({"update", "--auto=run"});
    ASSERT_TRUE(test::wait_until([&] { return github_.server.hits(archive) == 1; }));
    ASSERT_TRUE(terminate(update->pid()));
    update->wait();

    EXPECT_TRUE(slurp(binary()) == slurp(ULSP_OLD));
    EXPECT_TRUE(core::FileLock::try_lock(state_dir() / "update.lock")) << "held by the dead";
    EXPECT_EQ(state().last_result, "started, and did not finish");
    EXPECT_NE(output(*start({"update", "--auto=run"})).find("there is one a day"),
              std::string::npos);

    // A day later it goes as if nothing had been.
    test::Route whole;
    whole.body = test::archive_of(slurp(ULSP_RELEASE_STUB));
    github_.server.set(archive, whole);
    ASSERT_TRUE(update::change_state(
        state_dir(), [](update::UpdateState& s) { s.last_check = *s.last_check - 24h; }));
    EXPECT_NE(output(*start({"update", "--auto=run"})).find("automatic update: updated"),
              std::string::npos);
    EXPECT_TRUE(slurp(binary()) == slurp(ULSP_RELEASE_STUB));
    EXPECT_TRUE(slurp(update::previous_path(binary())) == slurp(ULSP_OLD));
}

// Two releases in the life of one session: what it runs is `--rollback`'s binary by the second
// update, and Windows removes no program that runs.
TEST_F(UpdatingSession, OneThatOutlivesTwoUpdatesHindersNeither) {
    auto session = connect();
    const std::string pid = field(session.client->tool("status"), "pid");
    ASSERT_TRUE(
        test::wait_until([&] { return state().last_result == "nothing newer to install"; }));
    const auto any = [](const fs::path&) { return core::Result<std::monostate>(std::monostate{}); };
    for (const std::string next : {"second", "third"}) {
        const auto replaced = update::replace_binary(binary(), next, any);
        ASSERT_TRUE(replaced) << replaced.error().what();
        EXPECT_EQ(slurp(binary()), next);
    }
    EXPECT_EQ(slurp(update::previous_path(binary())), "second");
    EXPECT_EQ(field(session.client->tool("status"), "pid"), pid);
}

TEST_F(UpdatingSession, NothingButASessionThroughTheDaemonLooksForARelease) {
    publish_stub();
    for (const std::vector<std::string>& args :
         {std::vector<std::string>{"--version"}, {"help"}, {"daemon", "status"}, {"cache", "ls"}}) {
        output(*start(args));
    }
    {
        Session runner;
        runner.process = start({"serve", "--mcp", "--no-daemon"});
        runner.client = std::make_unique<test::McpClient>(*runner.process);
        runner.client->initialize();
        EXPECT_NE(field(runner.client->tool("status"), "pid"), "");
        runner.process->close_input();
        EXPECT_EQ(runner.process->wait(), 0);
    }
    extra_env_["CI"] = "true";
    EXPECT_NE(field(connect().client->tool("status"), "pid"), "");
    EXPECT_NE(output(*start({"daemon", "status"})).find("\nupdates: not automatic: CI is set\n"),
              std::string::npos);
    extra_env_["CI"] = "";
    output(*start({"update", "--auto", "off"}));
    EXPECT_NE(field(connect().client->tool("status"), "pid"), "");
    EXPECT_EQ(github_.asked(), 0);
    EXPECT_FALSE(state().last_check);
    EXPECT_TRUE(slurp(binary()) == slurp(ULSP_OLD));
}

} // namespace
