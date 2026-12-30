// The pure parts of slice 16: demand selection, the memory budget, the
// daemon handshake, federation's manifest and import matching.
#include "../core/temp_dir.hpp"
#include "analysis/parse/language_registry.hpp"
#include "engine/core/path_encoding.hpp"
#include "engine/daemon/protocol.hpp"
#include "engine/session/demand.hpp"
#include "engine/session/federation.hpp"
#include "engine/session/memory_budget.hpp"
#include "engine/session/serve_settings.hpp"
#include "repo_fixture.hpp"

#include <gtest/gtest.h>

#include <filesystem>
#include <optional>
#include <system_error>
#include <vector>

namespace {

using namespace ulsp;
using namespace std::chrono_literals;
namespace fs = std::filesystem;

TEST(EngineDaemonUnits, QueryTokensAreIdentifiersOfThreeOrMoreUniqueInOrder) {
    EXPECT_EQ(session::query_tokens("parseConfig, a.b loadAll parseConfig $el"),
              (std::vector<std::string>{"parseConfig", "loadAll", "$el"}));
    EXPECT_TRUE(session::query_tokens("a b c").empty());
}

TEST(EngineDaemonUnits, SeedTakesNamedPathsThenFileNamesThenContents) {
    test::TempDir dir;
    test::write_file(dir.path() / "src/config.ts", "export const x = 1;\n");
    test::write_file(dir.path() / "src/other.ts", "callsParseConfigHere();\n");
    test::write_file(dir.path() / "src/none.ts", "nothing\n");
    test::write_file(dir.path() / "lib/named.ts", "\n");
    const std::vector<std::string> live = {"lib/named.ts", "src/config.ts", "src/none.ts",
                                           "src/other.ts"};
    core::BackgroundPool pool(2);
    const auto& languages = analysis::parse::LanguageRegistry::builtin();
    const session::Demand demand{{"named.ts:12"}, "Config ParseConfig"};
    const auto seed = session::select_seed(live, dir.path(), demand, session::DemandLimits{},
                                           languages, pool, {});
    EXPECT_EQ(seed, (session::PathSet{"lib/named.ts", "src/config.ts", "src/other.ts"}));

    session::DemandLimits one;
    one.max_files = 1;
    const auto capped =
        session::select_seed(live, dir.path(), {{}, "config"}, one, languages, pool, {});
    EXPECT_EQ(capped.size(), 1U);
}

TEST(EngineDaemonUnits, SeedOfATraceIsTheFilesItsFramesAreIn) {
    test::TempDir dir;
    const std::vector<std::string> live = {"a/src/main.ts", "b/src/main.ts", "c/src/main.ts",
                                           "c/src/store.ts", "lib/main.ts"};
    const auto root = fs::canonical(dir.path());
    core::BackgroundPool pool(1);
    const auto seed = [&](const std::string& path) {
        const session::Demand demand{
            .paths = {}, .query = {}, .trace = "Error: x\n    at f (" + path + ":2:3)\n"};
        return session::select_seed(live, root, demand, {},
                                    analysis::parse::LanguageRegistry::builtin(), pool, {});
    };
    using session::PathSet;
    EXPECT_EQ(seed(core::path_to_utf8(root / "b/src/main.ts")), PathSet{"b/src/main.ts"});
    EXPECT_EQ(seed(core::path_to_utf8(root / "src/main.ts")), PathSet{});
    EXPECT_EQ(seed("/ci/build/b/src/main.ts"), PathSet{"b/src/main.ts"});
    EXPECT_EQ(seed("/ci/build/src/store.ts"), PathSet{"c/src/store.ts"});
    EXPECT_EQ(seed("/usr/lib/store.ts"), PathSet{});
    EXPECT_EQ(seed("src/main.ts").size(), 2U) << "two tell that it is not clear which";
    EXPECT_EQ(seed("main.ts").size(), 2U);
#if !defined(_WIN32)
    test::TempDir other;
    fs::create_directory_symlink(root, other.path() / "link");
    EXPECT_EQ(seed((other.path() / "link/b/src/main.ts").string()), PathSet{"b/src/main.ts"});
    EXPECT_EQ(seed((other.path() / "link/src/main.ts").string()), PathSet{});
#endif
}

TEST(EngineDaemonUnits, PrioritizeOrdersByNearnessToTheFocusThenPath) {
    const std::vector<std::string> pending = {"a/x.ts", "b/c/y.ts", "b/c/d/z.ts", "b/w.ts"};
    EXPECT_EQ(session::prioritize(pending, {"b/c/d/q.ts"}),
              (std::vector<std::string>{"b/c/d/z.ts", "b/c/y.ts", "b/w.ts", "a/x.ts"}));
    EXPECT_EQ(session::prioritize(pending, {}),
              (std::vector<std::string>{"a/x.ts", "b/c/d/z.ts", "b/c/y.ts", "b/w.ts"}));
}

TEST(EngineDaemonUnits, BulkOrderHandsOutEveryPendingFileOnceNearestFirst) {
    using session::PathSet;
    PathSet pending{"a/x.ts", "b/c/y.ts", "b/c/d/z.ts", "b/w.ts"};
    session::BulkOrder order;
    order.focus({"b/c/d/q.ts"});
    const auto take = [&](std::size_t n) {
        const PathSet chunk = order.next(pending, n);
        for (const std::string& path : chunk) {
            pending.erase(path);
        }
        return chunk;
    };
    EXPECT_EQ(take(1), PathSet{"b/c/d/z.ts"});
    pending.erase("b/c/y.ts"); // a request took it
    pending.insert("b/c/d/new.ts");
    EXPECT_EQ(take(2), (PathSet{"a/x.ts", "b/w.ts"}));
    EXPECT_EQ(take(2), PathSet{"b/c/d/new.ts"}) << "what turned up comes after them";
    EXPECT_TRUE(take(2).empty());

    pending = {"a/x.ts", "b/w.ts", "c/v.ts"};
    EXPECT_EQ(take(1), PathSet{"b/w.ts"});
    order.focus({"c/u.ts"});
    EXPECT_EQ(take(1), PathSet{"c/v.ts"}) << "a new focus orders the rest again";
    pending.insert("b/w.ts"); // changed again: pending a second time
    EXPECT_EQ(take(5), PathSet{"a/x.ts"});
    EXPECT_EQ(take(5), PathSet{"b/w.ts"});
}

TEST(EngineDaemonUnits, DefaultBudgetIsAQuarterOfRamCappedAtFourGiB) {
    constexpr std::uint64_t gib = std::uint64_t{1} << 30;
    EXPECT_EQ(session::default_memory_budget(8 * gib, std::nullopt), 2 * gib);
    EXPECT_EQ(session::default_memory_budget(64 * gib, std::nullopt), 4 * gib);
    EXPECT_GT(session::memory_budget(nullptr), 0U);
}

// `docker run -m 1g` on a machine of 64 GiB: a budget of 4 GiB unloads nothing, and the kernel
// ends the daemon, with every session in it, at one.
TEST(EngineDaemonUnits, DefaultBudgetIsAtMostHalfOfWhatTheCgroupMayUse) {
    constexpr std::uint64_t gib = std::uint64_t{1} << 30;
    EXPECT_EQ(session::default_memory_budget(64 * gib, gib), gib / 2);
    EXPECT_EQ(session::default_memory_budget(8 * gib, 6 * gib), 2 * gib) << "the RAM is less";
    EXPECT_EQ(session::default_memory_budget(64 * gib, 32 * gib), 4 * gib);
}

TEST(EngineDaemonUnits, BudgetParsesBinaryUnitsAndRefusesGarbage) {
    EXPECT_EQ(session::memory_budget("1048576"), 1048576U);
    EXPECT_EQ(session::memory_budget("512M"), std::uint64_t{512} << 20);
    EXPECT_EQ(session::memory_budget("2GiB"), std::uint64_t{2} << 30);
    EXPECT_EQ(session::memory_budget("64kb"), std::uint64_t{64} << 10);
    for (const char* bad : {"", "0", "G", "12X", "-1", "99999999999999999999", "17179869184G"}) {
        EXPECT_THROW(static_cast<void>(session::memory_budget(bad)), core::ConfigError) << bad;
    }
}

TEST(EngineDaemonUnits, EvictionTakesIdleBeforeAttachedLeastRecentFirstUntilItFits) {
    const auto t = [](int s) {
        return std::chrono::steady_clock::time_point{std::chrono::seconds{s}};
    };
    const std::vector<session::EvictionCandidate> loaded = {
        {0, 100, t(1), 1}, {1, 100, t(5), 0}, {2, 100, t(2), 0}, {3, 100, t(0), 2}};
    EXPECT_EQ(session::choose_evictions(loaded, 400), (std::vector<std::size_t>{}));
    EXPECT_EQ(session::choose_evictions(loaded, 250), (std::vector<std::size_t>{2, 1}));
    EXPECT_EQ(session::choose_evictions(loaded, 50), (std::vector<std::size_t>{2, 1, 3, 0}));
}

TEST(EngineDaemonUnits, ProcessMemoryReportsAnonAndMappedApart) {
#if defined(__linux__)
    const auto memory = session::process_memory();
    ASSERT_TRUE(memory.has_value());
    const session::ProcessMemory got = memory.value_or(session::ProcessMemory{});
    EXPECT_GT(got.anon_rss + got.mapped_rss, 0U);
#else
    GTEST_SKIP() << "The memory breakdown reads Linux /proc accounting";
#endif
}

TEST(EngineDaemonUnits, HandshakeLinesRoundTrip) {
    const auto cwd = fs::current_path() / "a dir" / "with spaces";
    const daemon::Hello hello{"1.2.3", daemon::ClientKind::lsp, cwd};
    const std::string line = daemon::encode(hello);
    ASSERT_EQ(line.back(), '\n');
    const auto parsed = daemon::parse_hello(std::string_view(line).substr(0, line.size() - 1));
    ASSERT_TRUE(parsed);
    EXPECT_EQ(parsed.value().version, "1.2.3");
    EXPECT_EQ(parsed.value().kind, daemon::ClientKind::lsp);
    EXPECT_EQ(parsed.value().cwd, cwd);
    EXPECT_FALSE(parsed.value().resumes);

    const std::string reply = daemon::encode(daemon::Reply{false, "0.9", 42});
    const auto back = daemon::parse_reply(std::string_view(reply).substr(0, reply.size() - 1));
    ASSERT_TRUE(back);
    EXPECT_FALSE(back.value().ok);
    EXPECT_EQ(back.value().version, "0.9");
    EXPECT_EQ(back.value().pid, 42);
}

// After an update the shim is a released binary and the daemon a later one: what the first says
// and reads is fixed, byte for byte, from the release that has it on.
TEST(EngineDaemonUnits, WhatIsSaidBetweenTwoVersionsStays) {
    const auto cwd = fs::current_path();
    const std::string line = "ulsp/1 resume 1.2.3 mcp " + core::path_text(cwd);
    EXPECT_EQ(daemon::encode(daemon::Hello{"1.2.3", daemon::ClientKind::mcp, cwd, true}),
              line + "\n");
    const auto parsed = daemon::parse_hello(line);
    ASSERT_TRUE(parsed);
    EXPECT_TRUE(parsed.value().resumes);
    EXPECT_EQ(parsed.value().version, "1.2.3");
    EXPECT_EQ(parsed.value().cwd, cwd);
    EXPECT_EQ(daemon::encode(daemon::Reply{true, "1.3.0", 42}), "ulsp/1 ok 1.3.0 42\n");
    EXPECT_EQ(daemon::encode_ending(0), (std::string{'\0', '0', '\n'}));
}

// Its bytes come in whatever pieces the socket gives them.
TEST(EngineDaemonUnits, ASessionsEndIsItsExitCodeAndNoneOfItReachesTheClient) {
    const std::string sent = "{\"a\":\"\\u0000\"}\n" + daemon::encode_ending(1);
    const std::string clients = sent.substr(0, sent.find('\0'));
    for (std::size_t piece = 1; piece <= sent.size(); ++piece) {
        daemon::SessionEnd end;
        std::string got;
        for (std::size_t at = 0; at < sent.size(); at += piece) {
            EXPECT_EQ(end.exit_code(), std::nullopt) << piece << " at " << at;
            got += end.take(std::string_view(sent).substr(at, piece));
        }
        EXPECT_EQ(got, clients) << piece;
        EXPECT_EQ(end.exit_code(), 1) << piece;
    }
    daemon::SessionEnd without;
    EXPECT_EQ(without.take(clients), clients);
    EXPECT_EQ(without.exit_code(), std::nullopt);
}

TEST(EngineDaemonUnits, HandshakeRefusesWhatIsNotOurs) {
    for (const char* bad : {"", "GET / HTTP/1.1", "ulsp/1 hello 1.0 tcp /x", "ulsp/1 hello 1.0 mcp",
                            "ulsp/1 hello 1.0 mcp relative/dir", "ulsp/2 hello 1.0 mcp /x"}) {
        EXPECT_FALSE(daemon::parse_hello(bad)) << bad;
    }
    for (const char* bad :
         {"ulsp/1 ok 1.0", "ulsp/1 ok 1.0 x1", "ulsp/1 maybe 1.0 1", "ulsp/1 ok 1.0 1 extra"}) {
        EXPECT_FALSE(daemon::parse_reply(bad)) << bad;
    }
    EXPECT_THROW(daemon::encode(daemon::Hello{"1", daemon::ClientKind::mcp, "/a\nb"}),
                 core::InvariantError);
}

TEST(EngineDaemonUnits, DaemonPathsAreUnderTheRuntimeDirOrAPerUserTempDir) {
    const auto temp = fs::current_path() / "tmp";
    const auto runtime = fs::current_path() / "run" / "user" / "7";
    const auto xdg = daemon::daemon_paths(runtime.string(), 7, temp);
    EXPECT_EQ(xdg.socket, runtime / "ulsp" / "7.sock");
    EXPECT_EQ(xdg.instance_lock, runtime / "ulsp" / "7.lock");
    const auto fallback = daemon::daemon_paths(std::nullopt, 7, temp);
    EXPECT_EQ(fallback.dir, temp / "ulsp-7");
    EXPECT_EQ(daemon::daemon_paths(std::string("relative"), 7, temp).dir, fallback.dir);
}

/// What serving takes from an environment where only `name` is set.
session::ServeSettings with(std::string_view name, const char* value) {
    return session::serve_settings(
        [&](const char* asked) -> const char* { return name == asked ? value : nullptr; });
}

TEST(EngineDaemonUnits, ServingTakesItsDurationsWithAUnit) {
    EXPECT_EQ(with("ULSP_WORKSPACE_GRACE", "250ms").grace, 250ms);
    EXPECT_EQ(with("ULSP_WORKSPACE_IDLE", "2h").idle, 2h);
    EXPECT_EQ(with("ULSP_CACHE_TTL", "12h").cache_ttl, 12h);
    EXPECT_EQ(with("ULSP_MEMORY_BUDGET", "1G").memory_budget, std::uint64_t{1} << 30);
    EXPECT_EQ(with("ULSP_MAX_THREADS", "1").threads, 1U);
    for (const char* bad : {"", "0", "-5s", "1.5s", "250", "10 parsecs"}) {
        EXPECT_THROW(static_cast<void>(with("ULSP_WORKSPACE_GRACE", bad)), core::ConfigError)
            << bad;
    }
}

TEST(EngineDaemonUnits, IdleExitDefaultsToThirtyMinutesAndZeroMeansNever) {
    EXPECT_EQ(with("", nullptr).idle_exit, 30min);
    EXPECT_EQ(with("ULSP_DAEMON_IDLE_EXIT", "0").idle_exit, 0ms) << "never";
    EXPECT_EQ(with("ULSP_DAEMON_IDLE_EXIT", "60s").idle_exit, 1min);
    for (const char* bad : {"", "-1s", "00x", "never"}) {
        EXPECT_THROW(static_cast<void>(with("ULSP_DAEMON_IDLE_EXIT", bad)), core::ConfigError)
            << bad;
    }
}

TEST(EngineDaemonUnits, PackageNamesComeFromTheRootManifest) {
    test::TempDir dir;
    EXPECT_EQ(session::package_name(dir.path()), std::nullopt);
    test::write_file(dir.path() / "go" / "go.mod", "module example.com/a/b\n\ngo 1.22\n");
    EXPECT_EQ(session::package_name(dir.path() / "go"), "example.com/a/b");
    test::write_file(dir.path() / "rs" / "Cargo.toml",
                     "[workspace]\nname = \"no\"\n[package]\nname = \"my-crate\"\n");
    EXPECT_EQ(session::package_name(dir.path() / "rs"), "my-crate");
    test::write_file(dir.path() / "py" / "pyproject.toml", "[project]\nname = 'tool'\n");
    EXPECT_EQ(session::package_name(dir.path() / "py"), "tool");
    test::write_file(dir.path() / "js" / "package.json", "{\"name\": \"@s/pkg\"}");
    EXPECT_EQ(session::package_name(dir.path() / "js"), "@s/pkg");
    test::write_file(dir.path() / "bad" / "package.json", "{not json");
    EXPECT_EQ(session::package_name(dir.path() / "bad"), std::nullopt);
}

// The name is shown to whoever asks for federated uses: a repository whose package.json is a link
// would show that of any other JSON file its user can read.
TEST(EngineDaemonUnits, PackageNamesAreNotReadThroughALink) {
    const test::TempDir outside;
    test::write_file(outside.path() / "package.json", "{\"name\": \"not-yours\"}");
    test::write_file(outside.path() / "go.mod", "module not.yours/a\n");
    const test::TempDir dir;
    std::error_code ec;
    for (const char* name : {"package.json", "go.mod"}) {
        std::filesystem::create_symlink(outside.path() / name, dir.path() / name, ec);
    }
    if (ec) {
        GTEST_SKIP() << "this system makes no link for this user: " << ec.message();
    }
    EXPECT_EQ(session::package_name(dir.path()), std::nullopt);
    test::write_file(dir.path() / "Cargo.toml", "[package]\nname = \"mine\"\n");
    EXPECT_EQ(session::package_name(dir.path()), "mine") << "the next manifest still counts";
}

TEST(EngineDaemonUnits, ImportsMatchAPackageOrAPathUnderIt) {
    EXPECT_TRUE(session::imports_package("@s/pkg", "@s/pkg"));
    EXPECT_TRUE(session::imports_package("@s/pkg/sub/x", "@s/pkg"));
    EXPECT_TRUE(session::imports_package("my_crate::io", "my-crate"));
    EXPECT_TRUE(session::imports_package("tool.cli", "tool"));
    EXPECT_FALSE(session::imports_package("@s/pkgx", "@s/pkg"));
    EXPECT_FALSE(session::imports_package("./pkg", "pkg"));
    EXPECT_FALSE(session::imports_package("x", ""));
    EXPECT_EQ(session::moniker("@s/pkg", "a.b"), "@s/pkg#a.b");
}

} // namespace
