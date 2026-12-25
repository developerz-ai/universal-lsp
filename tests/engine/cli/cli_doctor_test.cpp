// `ulsp doctor`: healthy on a repository nobody indexed yet, one row per thing that can
// drift, and beside each row that is not ok what to run.
#include "cli_fixture.hpp"
#include "engine/version.h"

#include <algorithm>
#include <array>
#include <cstdlib>
#include <map>
#include <tuple>

namespace ulsp::test {
namespace {

using cli::Exit;

struct Check {
    std::string status;
    std::string detail;
    std::string fix;
};

class CliDoctor : public CliFixture {
protected:
    struct Diagnosis {
        Exit exit = Exit::internal;
        std::map<std::string, Check> checks;
        std::vector<std::string> next;
    };

    Diagnosis diagnose() {
        std::istringstream in;
        std::ostringstream out;
        std::ostringstream err;
        const cli::CliEnv env{repo(), cache_env(), in, out, err, clock_, outside_};
        const std::vector<std::string_view> args{"doctor", "--json"};
        Diagnosis d;
        d.exit = cli::run(args, env);
        const auto root = rpc::JsonDoc::parse(out.str()).root();
        for (const auto& row : root.require("data").require("checks").elements()) {
            const auto [at, fresh] =
                d.checks.emplace(row.require("check").as_string(),
                                 Check{std::string(row.require("status").as_string()),
                                       std::string(row.require("detail").as_string()),
                                       std::string(row.require("fix").as_string())});
            EXPECT_TRUE(fresh) << at->first << " twice";
            EXPECT_EQ(at->second.fix.empty(), at->second.status == "ok") << at->first;
        }
        for (const auto& command : root.require("next").elements()) {
            d.next.emplace_back(command.as_string());
        }
        return d;
    }

    cli::Outside outside_;
};

TEST_F(CliDoctor, AFreshRepositoryIsHealthy) {
    const auto d = diagnose();
    EXPECT_EQ(d.exit, Exit::ok);
    EXPECT_EQ(d.checks.at("index").status, "ok");
    EXPECT_NE(d.checks.at("index").detail.find("none yet"), std::string::npos);
    EXPECT_NE(d.checks.at("cache").detail.find("none yet"), std::string::npos);
    EXPECT_FALSE(fs::exists(cache_dir())) << "looking creates nothing";
    EXPECT_LE(d.checks.size(), 12U) << "one row for every grammar together";
    EXPECT_NE(d.checks.at("grammars").detail.find("all "), std::string::npos);
}

TEST_F(CliDoctor, AnIndexedRepositoryNamesItsIndexMarkerAndCache) {
    ASSERT_EQ(run({"init"}).exit, Exit::ok);
    const auto d = diagnose();
    EXPECT_EQ(d.exit, Exit::ok);
    EXPECT_NE(d.checks.at("index").detail.find("10 files"), std::string::npos)
        << d.checks.at("index").detail;
    EXPECT_NE(d.checks.at("marker").detail.find("index.json"), std::string::npos);
    EXPECT_TRUE(d.checks.at("cache").detail.starts_with(cache_dir().string() + " ("));
    const auto text = run({"doctor"});
    EXPECT_TRUE(text.out.starts_with("ok    engine: ulsp " + std::string(version_string())))
        << text.out;
}

TEST_F(CliDoctor, WhatFailsIsExitOneWithItsFix) {
    ASSERT_EQ(run({"init"}).exit, Exit::ok);
    const auto index = slurp(cache_dir() / "index.ulix");
    spit(cache_dir() / "index.ulix", index.substr(0, index.size() / 3));
    spit(repo() / "ulsp.toml", "[watch]\nquiet_ms = 100\n");
    const auto d = diagnose();
    EXPECT_EQ(d.exit, Exit::verdict_false);
    EXPECT_EQ(d.checks.at("index").status, "fail");
    EXPECT_TRUE(d.checks.at("index").fix.starts_with("ulsp init ")) << d.checks.at("index").fix;
    EXPECT_NE(std::ranges::find(d.next, d.checks.at("index").fix), d.next.end())
        << "a fix that is a command is one to run next";
    EXPECT_EQ(d.checks.at("config").status, "fail");
    EXPECT_NE(d.checks.at("config").fix.find("quiet = \"100ms\""), std::string::npos)
        << d.checks.at("config").fix;
    const auto text = run({"doctor"});
    EXPECT_NE(text.out.find("FAIL  index: "), std::string::npos) << text.out;
    EXPECT_NE(text.out.find("\n      fix: ulsp init "), std::string::npos) << text.out;
}

#ifndef _WIN32
// What `ulsp serve` refuses to start with, doctor names: the same check for both.
TEST_F(CliDoctor, AVariableServeWouldRefuseFails) {
    for (const auto& [name, value, fix] :
         {std::array{"ULSP_MEMORY_BUDGET", "lots", "512M"},
          std::array{"ULSP_WORKSPACE_IDLE", "5", "5ms"},
          std::array{"ULSP_CACHE_TTL", "7", "7d"}, // read before a command runs: these two
          std::array{"ULSP_MAX_THREADS", "many", "thread count"}, // stopped doctor as well
          std::array{"ULSP_WORKSPACE_IDLE_MS", "5", "ULSP_WORKSPACE_IDLE=5ms"}}) {
        ASSERT_EQ(::setenv(name, value, 1), 0);
        const auto d = diagnose();
        ASSERT_EQ(::unsetenv(name), 0);
        EXPECT_EQ(d.exit, Exit::verdict_false) << name;
        const auto& row = d.checks.at("environment");
        EXPECT_EQ(row.status, "fail") << name;
        EXPECT_NE(row.detail.find(name), std::string::npos) << row.detail;
        EXPECT_NE(row.fix.find(fix), std::string::npos) << row.fix;
    }
    ASSERT_EQ(::setenv("ULSP_MEMORY_BUGDET", "1G", 1), 0);
    const auto misspelt = diagnose();
    ASSERT_EQ(::unsetenv("ULSP_MEMORY_BUGDET"), 0);
    EXPECT_EQ(misspelt.exit, Exit::ok);
    EXPECT_EQ(misspelt.checks.at("environment").status, "warn");
}

TEST_F(CliDoctor, EverythingWrongWithTheEnvironmentIsInItsRow) {
    const std::vector<std::pair<const char*, const char*>> set{
        {"ULSP_FOO", "1"}, {"ULSP_CACHE_TTL", "7"}, {"ULSP_MEMORY_BUDGET", "lots"}};
    for (const auto& [name, value] : set) {
        ASSERT_EQ(::setenv(name, value, 1), 0);
    }
    const auto d = diagnose();
    for (const auto& [name, value] : set) {
        ASSERT_EQ(::unsetenv(name), 0);
    }
    EXPECT_EQ(d.exit, Exit::verdict_false);
    const auto& row = d.checks.at("environment");
    EXPECT_EQ(row.status, "fail");
    for (const auto& [name, value] : set) {
        EXPECT_NE(row.detail.find(name), std::string::npos) << row.detail;
    }
    ASSERT_EQ(::setenv("ULSP_FOO", "1", 1), 0);
    const auto stranger = diagnose();
    ASSERT_EQ(::unsetenv("ULSP_FOO"), 0);
    EXPECT_EQ(stranger.exit, Exit::ok);
    EXPECT_EQ(stranger.checks.at("environment").status, "warn");
    EXPECT_NE(stranger.checks.at("environment").detail.find("ULSP_FOO is not read"),
              std::string::npos);
}
#endif

TEST_F(CliDoctor, TheDaemonsVersionIsHeldAgainstThisBinarys) {
    const auto with = [&](const std::string& answer) {
        outside_.ask_daemon = [answer](std::string_view) { return answer; };
        return diagnose().checks.at("daemon");
    };
    EXPECT_EQ(with("daemon: not running (/run/x.sock)\n").status, "ok");
    EXPECT_EQ(with("status: ok\nversion: " + std::string(version_string()) + "\n").status, "ok");
    const auto older = with("status: ok\nversion: 0.0.1\nuptime_s: 3\n");
    EXPECT_EQ(older.status, "warn");
    EXPECT_NE(older.detail.find("ulsp 0.0.1; this is " + std::string(version_string())),
              std::string::npos)
        << older.detail;
    EXPECT_EQ(older.fix, "ulsp daemon stop");
    EXPECT_EQ(with("daemon: no handshake reply\n").status, "fail");
}

TEST_F(CliDoctor, EveryClientThatIsSetUpHasARowAndTheOthersShareOne) {
    using State = cli::ClientSetup::State;
    outside_.clients = [] {
        return std::vector<cli::ClientSetup>{
            {"claude", State::current, "/h/.claude.json", {}},
            {"codex", State::outdated, "/h/.codex/config.toml", {}},
            {"cursor", State::by_hand, "/h/.cursor/mcp.json", {}},
            {"zed", State::unreadable, "/h/zed/settings.json", "it is not JSON"},
            {"opencode", State::absent, "/h/opencode.json", {}},
            {"vscode", State::absent, "/h/mcp.json", {}},
        };
    };
    const auto d = diagnose();
    EXPECT_EQ(d.exit, Exit::verdict_false) << "the unreadable one";
    EXPECT_EQ(d.checks.at("client claude").status, "ok");
    EXPECT_EQ(d.checks.at("client codex").fix, "ulsp install --client codex");
    EXPECT_EQ(d.checks.at("client cursor").status, "ok");
    EXPECT_EQ(d.checks.at("client zed").status, "fail");
    EXPECT_NE(d.checks.at("clients").detail.find("opencode, vscode"), std::string::npos);
}

// A config whose name an edit left vacant, and one beside which it left the older contents.
TEST_F(CliDoctor, WhatAnInterruptedEditLeftIsNamed) {
    using State = cli::ClientSetup::State;
    outside_.clients = [] {
        return std::vector<cli::ClientSetup>{
            {"claude", State::interrupted, "/h/.claude.json", {}, "/h/.ulsp-edit-1/previous"},
            {"cursor", State::current, "/h/mcp.json", {}, "/h/.ulsp-edit-2/previous"},
            {"zed", State::absent, "/h/zed.json", {}, "/h/.ulsp-edit-3/previous"},
        };
    };
    outside_.project = [](const fs::path& root) {
        return cli::ProjectEntry{
            cli::ProjectEntry::State::interrupted, root / ".mcp.json", {}, "/r/previous"};
    };
    const auto d = diagnose();
    EXPECT_EQ(d.exit, Exit::verdict_false);
    const auto row = [&](const std::string& check, const std::string& status, const std::string& at,
                         const std::string& fix) {
        EXPECT_EQ(d.checks.at(check).status, status);
        EXPECT_NE(d.checks.at(check).detail.find(at), std::string::npos)
            << d.checks.at(check).detail;
        EXPECT_TRUE(d.checks.at(check).fix.starts_with(fix)) << d.checks.at(check).fix;
    };
    row("client claude", "fail", "gone: an interrupted edit left it at /h/.ulsp-edit-1/previous",
        "ulsp install --client claude");
    row("client cursor", "warn", "/h/.ulsp-edit-2/previous", "ulsp install --client cursor");
    row("client zed", "warn", "/h/.ulsp-edit-3/previous", "ulsp install --client zed");
    row(".mcp.json", "fail", "/r/previous", "ulsp install --project --root=");
}

// Who the entry a repository shares works for. The bare one is what a person's own
// configuration may say, and what fails for the next person who clones it.
TEST_F(CliDoctor, TheEntryARepositorySharesIsHeldToWorkForEveryone) {
    using State = cli::ProjectEntry::State;
    State state = State::no_file;
    fs::path asked;
    outside_.project = [&](const fs::path& root) {
        asked = root;
        return cli::ProjectEntry{state, root / ".mcp.json", "line 1: no value"};
    };
    EXPECT_FALSE(diagnose().checks.contains(".mcp.json")) << "no file, nothing to say";
    EXPECT_EQ(asked, fs::canonical(repo()));
    for (const auto& [now, status, says] : {std::tuple{State::absent, "ok", "--project"},
                                            {State::shared, "ok", "fetches it"},
                                            {State::own, "ok", "its own"},
                                            {State::needs_ulsp, "warn", "fails for everyone"},
                                            {State::fetches, "warn", "network"},
                                            {State::reworded, "warn", "earlier"},
                                            {State::unreadable, "warn", "line 1"}}) {
        state = now;
        const auto d = diagnose();
        const auto& row = d.checks.at(".mcp.json");
        EXPECT_EQ(row.status, status) << row.detail;
        EXPECT_NE(row.detail.find(says), std::string::npos) << row.detail;
        EXPECT_EQ(d.exit, Exit::ok) << "it is somebody else's machine that fails";
        const bool command = row.fix.starts_with("ulsp install --project --root=");
        EXPECT_EQ(command,
                  now == State::needs_ulsp || now == State::fetches || now == State::reworded)
            << row.fix;
        EXPECT_EQ(std::ranges::find(d.next, row.fix) != d.next.end(), command);
    }
}

// The same line as `ulsp daemon status` has; what is in the way of it is a warning.
TEST_F(CliDoctor, UpdatesAreARowOfTheirOwn) {
    EXPECT_FALSE(diagnose().checks.contains("updates")) << "a program that has none";
    outside_.updates = [] {
        return cli::UpdateStanding{true, false, "automatic; no check yet", {}, {}};
    };
    EXPECT_EQ(diagnose().checks.at("updates").detail, "automatic; no check yet");
    outside_.updates = [] {
        return cli::UpdateStanding{true, true, "automatic; 2.0.0 is out", "ulsp update", {}};
    };
    const auto d = diagnose();
    EXPECT_EQ(d.exit, Exit::ok) << "a warning fails nothing";
    EXPECT_EQ(d.checks.at("updates").status, "warn");
    EXPECT_NE(std::ranges::find(d.next, "ulsp update"), d.next.end());
    outside_.updates = []() -> cli::UpdateStanding {
        throw core::IoError("test", "no such binary", "run it from a disk");
    };
    EXPECT_EQ(diagnose().checks.at("updates").detail, "no such binary");
}

// Following both of the README's setups: one name, two commands, and a warning of Claude Code's
// that says to remove one.
TEST_F(CliDoctor, TwoDifferentEntriesForClaudeAreNamedWithTheOneToKeep) {
    std::string own = "/opt/bin/ulsp serve --mcp";
    outside_.clients = [&own] {
        return std::vector<cli::ClientSetup>{
            {"claude", cli::ClientSetup::State::current, "/h/.claude.json", "", {}, own},
            {"zed", cli::ClientSetup::State::current, "/h/zed.json", ""}};
    };
    outside_.project = [](const fs::path& root) {
        return cli::ProjectEntry{cli::ProjectEntry::State::shared,
                                 root / ".mcp.json",
                                 "",
                                 {},
                                 "sh -c 'exec ulsp serve --mcp'"};
    };
    const auto two = diagnose();
    EXPECT_EQ(two.exit, Exit::ok) << "it works, and is worth knowing";
    ASSERT_TRUE(two.checks.contains("client claude here"));
    const auto& row = two.checks.at("client claude here");
    EXPECT_EQ(row.status, "warn");
    EXPECT_NE(row.detail.find("conflicting scopes"), std::string::npos) << row.detail;
    EXPECT_TRUE(row.fix.starts_with("keep the one in .mcp.json")) << row.fix;
    EXPECT_TRUE(two.next.empty()) << "which to remove is for the reader to say";
    own = "sh -c 'exec ulsp serve --mcp'"; // the same twice is no conflict
    EXPECT_FALSE(diagnose().checks.contains("client claude here"));
    own.clear();
    EXPECT_FALSE(diagnose().checks.contains("client claude here"));
}

} // namespace
} // namespace ulsp::test
