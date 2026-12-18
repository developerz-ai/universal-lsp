// The `ulsp` binary crashing for real, and `ulsp report` afterwards. The canary: a
// repository whose paths, symbols, contents and configuration all hold one word, and a
// user and home directory that do too. That word may reach no crash file, no report and
// no issue address (docs/engine/crash-reports.md, "What is in a report").
#include "../daemon/daemon_fixture.hpp"
#include "engine/crash/files.hpp"

#include <gtest/gtest.h>
#include <signal.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

namespace {

namespace fs = std::filesystem;
using ulsp::test::wait_until;
using ulsp::test::write_file;

constexpr std::string_view canary = "zqcanary";

std::string slurp(const fs::path& file) {
    std::ifstream in(file, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
}

/// Where a process that should have died is: its state, and on macOS a stack
/// sample of every thread. For the failure message only.
std::string why_alive(long long pid) {
    const auto id = std::to_string(pid);
    std::string command = "ps -o pid,stat,command -p " + id + " 2>&1";
#if defined(__APPLE__)
    command += "; /usr/bin/sample " + id + " 1 2>&1 | head -200";
#endif
    std::string out = "--- " + command + " ---\n";
    if (FILE* pipe = ::popen(command.c_str(), "r")) {
        std::array<char, 4096> chunk{};
        while (const auto n = std::fread(chunk.data(), 1, chunk.size(), pipe)) {
            out.append(chunk.data(), n);
        }
        ::pclose(pipe);
    }
    return out;
}

std::string lower(std::string text) {
    std::ranges::transform(text, text.begin(),
                           [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return text;
}

class CrashedBinary : public ulsp::test::DaemonWorld {
protected:
    struct Ran {
        int code = 0;
        std::string out;
    };

    Ran run(const std::vector<std::string>& args, const fs::path& cwd) const {
        const auto process = ulsp(args, cwd);
        Ran r;
        while (const auto line = process->read_line()) {
            r.out += *line + "\n";
        }
        r.code = process->wait();
        return r;
    }

    fs::path crashes() const { return ulsp::crash::crash_dir(cache() / "ulsp"); }

    std::vector<ulsp::crash::CrashFile> crash_files() const {
        return ulsp::crash::read_crash_files(crashes());
    }

    /// A repository with the canary everywhere a user's words can be.
    fs::path canary_repo() const {
        const auto root = repo("Zqcanary-repo");
        write_file(root / "src" / "zqcanary.ts",
                   "/** zqcanary secret. */\nexport function zqcanaryFn(zqcanaryArg: number) {\n"
                   "  return \"zqcanary text\" + zqcanaryArg;\n}\n");
        write_file(root / "src" / "broken_zqcanary.ts", "export function zqcanaryBroken( {{{\n");
        write_file(root / "ulsp.toml",
                   "[index]\nexclude = [\"zqcanary/\"]\n[languages]\n\"*.zqcanary\" = "
                   "\"typescript\"\n[layers.zqcanary]\npaths = [\"src/\"]\n");
        write_file(root / "package.json", R"({"name":"zqcanary"})");
        return root;
    }
};

TEST_F(CrashedBinary, ADaemonCrashIsRecordedAndToldOnce) {
    const auto root = repo("plain");
    ulsp::test::make_chain_repo(root, "plain", 3);
    auto session = mcp(root);
    session.client->settle();
    const auto pid = daemon_pid();
    ASSERT_GT(pid, 0);
    ASSERT_EQ(::kill(pid, SIGSEGV), 0);
    ASSERT_TRUE(wait_until([&] { return !alive(pid); })) << why_alive(pid);

    const auto files = crash_files();
    ASSERT_EQ(files.size(), 1U);
    EXPECT_EQ(files[0].field("process"), "daemon");
    EXPECT_EQ(files[0].field("signal"), "SIGSEGV (11)");
    EXPECT_FALSE(files[0].frames.empty());

    const auto first = run({"daemon", "status"}, home());
    EXPECT_EQ(first.code, 1) << "no daemon runs: the exit code does not change";
    EXPECT_NE(first.out.find("note: ulsp crashed at "), std::string::npos) << first.out;
    EXPECT_NE(first.out.find("`ulsp report`"), std::string::npos);
    EXPECT_EQ(run({"daemon", "status"}, home()).out.find("crashed"), std::string::npos);
}

TEST_F(CrashedBinary, ARunnerCrashIsToldByStatus) {
    const auto root = repo("plain");
    ulsp::test::make_chain_repo(root, "plain", 3);
    ASSERT_EQ(run({"init"}, root).code, 0);
    EXPECT_EQ(run({"status"}, root).out.find("crashed"), std::string::npos);
    auto session = mcp(root, true);
    ::kill(session.process->pid(), SIGABRT);
    EXPECT_EQ(session.process->wait(), -1) << "it died of the signal";
    const auto files = crash_files();
    ASSERT_EQ(files.size(), 1U);
    EXPECT_EQ(files[0].field("process"), "runner");
    EXPECT_EQ(files[0].field("verb"), "mcp");
    const auto status = run({"status", "--json"}, root);
    EXPECT_NE(status.out.find(R"("next":["ulsp report"])"), std::string::npos) << status.out;
    EXPECT_EQ(run({"status"}, root).out.find("crashed"), std::string::npos);
}

TEST_F(CrashedBinary, NothingOfTheUsersReachesACrashFileAReportOrTheAddress) {
    extra_env_["USER"] = "zqcanary";
    const auto root = canary_repo();
    auto session = mcp(root);
    session.client->settle();
    session.client->tool("explore", R"({"query":"zqcanaryFn zqcanary"})");
    session.client->call_raw("tools/call",
                             R"({"name":"symbol","arguments":{"projectPath":"/zqcanary/none"}})");
    ASSERT_EQ(run({"init"}, root).code, 0);
    ASSERT_NE(lower(slurp(cache() / "ulsp" / "daemon.log")).find(canary), std::string::npos)
        << "the log must hold the canary for this test to mean anything";

    // With the daemon up: its status names the workspace and its skipped files.
    const auto live = scratch_.path() / "live.md";
    ASSERT_EQ(run({"report", "--out", live.string()}, root).code, 0);
    EXPECT_NE(slurp(live).find("mcp_clients: 1"), std::string::npos) << slurp(live);

    const auto pid = daemon_pid();
    ::kill(pid, SIGSEGV);
    // A desktop's core dump handler keeps the dying process, and its socket, for a while.
    ASSERT_TRUE(wait_until([&] {
        return run({"daemon", "status"}, home()).out.starts_with("daemon: not running");
    })) << why_alive(pid);
    const auto dead = scratch_.path() / "dead.md";
    const auto report = run({"report", "--out", dead.string()}, root);
    ASSERT_EQ(report.code, 0) << report.out;
    // The address line only: the terminal also shows the gh command, whose file is
    // where the user put the report, on their own machine.
    const auto from = report.out.find("https://");
    const auto url = report.out.substr(from, report.out.find('\n', from) - from);
    EXPECT_NE(report.out.find("gh issue create --repo developerz-ai/universal-lsp --title 'Crash: "
                              "SIGSEGV (11) in daemon' --body-file "),
              std::string::npos)
        << report.out;

    ASSERT_EQ(crash_files().size(), 1U);
    const std::string crash = slurp(crashes() / crash_files()[0].name);
    const std::string home_text = scratch_.path().string();
    for (const std::string& text : {slurp(live), slurp(dead), crash, url}) {
        EXPECT_EQ(lower(text).find(canary), std::string::npos) << text;
        EXPECT_EQ(text.find(home_text), std::string::npos) << text;
    }

    // It is still a report: the crash, its frames, the counts, the settings' names.
    const std::string text = slurp(dead);
    for (const std::string_view part :
         {"## What happened\n", "signal: SIGSEGV (11)", "frames:\n  ", "| typescript | 2 |",
          "index.exclude", "1 layers", "engine/src/daemon/server.cpp:", "Not running."}) {
        EXPECT_NE(text.find(part), std::string::npos) << part << " in\n" << text;
    }
    EXPECT_TRUE(url.starts_with(
        "https://github.com/developerz-ai/universal-lsp/issues/new?template=bug.yml&"));
    EXPECT_NE(url.find("&crash="), std::string::npos) << url;
}

TEST_F(CrashedBinary, IncludePathsAddsNamesButNotTheHomeDirectoryOrTheUser) {
    extra_env_["USER"] = "zquser";
    const auto root = home() / "work" / "zqcanary";
    write_file(root / "a.ts", "export const a = 1;\n");
    auto session = mcp(root);
    session.client->settle();
    const auto file = scratch_.path() / "r.md";
    ASSERT_EQ(run({"report", "--include-paths", "--out", file.string()}, root).code, 0);
    const std::string text = slurp(file);
    EXPECT_NE(text.find("- workspace: ~/work/zqcanary\n"), std::string::npos) << text;
    EXPECT_EQ(text.find(home().string()), std::string::npos) << text;
    EXPECT_EQ(text.find("zquser"), std::string::npos) << text;
}

TEST_F(CrashedBinary, AReportNeedsNeitherAnIndexNorADaemon) {
    const auto root = repo("empty");
    fs::create_directories(root);
    const auto r = run({"report", "--json"}, root);
    EXPECT_EQ(r.code, 0) << r.out;
    const auto doc = ulsp::rpc::JsonDoc::parse(r.out);
    const fs::path file(std::string(doc.root().require("data").require("report").as_string()));
    EXPECT_TRUE(file.filename().string().starts_with("ulsp-report-"));
    EXPECT_NE(slurp(file).find("None recorded."), std::string::npos);
    EXPECT_NE(slurp(file).find("- index: none usable\n"), std::string::npos);
    const std::string before = slurp(file);
    EXPECT_EQ(run({"report", "--out", file.string()}, root).code, 2) << "never over a file";
    EXPECT_EQ(slurp(file), before);
}

// The file is created with O_EXCL, so what is at --out is decided by that one call:
// there is no check before it for anything to slip in after.
TEST_F(CrashedBinary, AReportNeverWritesThroughALinkAtItsName) {
    const auto root = repo("empty");
    fs::create_directories(root);
    const auto victim = scratch_.path() / "victim.txt";
    std::ofstream(victim) << "victim";
    const auto link = scratch_.path() / "link.md";
    fs::create_symlink(victim, link);
    EXPECT_EQ(run({"report", "--out", link.string()}, root).code, 2);
    EXPECT_EQ(slurp(victim), "victim");
    const auto dangling = scratch_.path() / "dangling.md";
    fs::create_symlink(scratch_.path() / "created-through-the-link.md", dangling);
    EXPECT_EQ(run({"report", "--out", dangling.string()}, root).code, 2);
    EXPECT_FALSE(fs::exists(scratch_.path() / "created-through-the-link.md"));
}

TEST_F(CrashedBinary, AHungDaemonDoesNotHangTheReport) {
    const auto root = repo("plain");
    ulsp::test::make_chain_repo(root, "plain", 3);
    const auto session = mcp(root);
    const auto pid = daemon_pid();
    ASSERT_GT(pid, 0);
    ::kill(pid, SIGSTOP);
    const auto file = scratch_.path() / "r.md";
    const auto r = run({"report", "--out", file.string()}, root);
    ::kill(pid, SIGCONT);
    EXPECT_EQ(r.code, 0);
    EXPECT_NE(slurp(file).find("Does not answer."), std::string::npos) << slurp(file);
}

} // namespace
