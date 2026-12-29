#include "engine/cache/location.hpp"
#include "engine/cache/usage.hpp"
#include "engine/index/history.hpp"
#include "exports_history_fixture.hpp"

#include <set>
#include <string_view>
#include <tuple>

namespace ulsp::test {
namespace {

using namespace std::string_view_literals;

TEST_F(ExportsHistory, CoChangeFromGitLog) {
    const auto log = indexer::parse_cochange("\0aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa\n\n"
                                             "src/config.ts\nsrc/main.ts\nnot/indexed.c\n\n"
                                             "\0bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb\n\n"
                                             "src/config.ts\r\ntest/config.test.ts\n"
                                             "src/main.ts\n\n"
                                             "\0cccccccccccccccccccccccccccccccccccccccc\n"
                                             "\nsrc/log.ts\n"sv,
                                             *snap_, "");
    EXPECT_EQ(log.commits, 3U);
    EXPECT_EQ((log.pairs.at({"src/config.ts", "src/main.ts"})), 2U);
    EXPECT_EQ((log.pairs.at({"src/config.ts", "test/config.test.ts"})), 1U);
    EXPECT_EQ(log.pairs.size(), 3U);
    indexer::History::save(cache(), log);
    const auto h = indexer::History::load(cache());
    const auto with = h.cochanges("src/config.ts", 5);
    ASSERT_EQ(with.size(), 2U);
    EXPECT_EQ(with[0], (std::pair<std::string, std::uint32_t>{"src/main.ts", 2}));
    EXPECT_TRUE(h.cochanges("go/main.go", 5).empty());
}

TEST_F(ExportsHistory, CoChangeReadsOnlyFileLinesOfGitLog) {
    // Git's format emits a NUL-prefixed hash followed by file names, C-quoted
    // when they contain non-ASCII bytes.
    spit(repo() / fs::path(u8"src/caf\u00e9.ts"), "export const x = 1;\n");
    index_ = open();
    snap_ = index_->settle().snapshot;
    constexpr std::string_view utf8_path = "src/caf\xC3\xA9.ts";
    ASSERT_TRUE(snap_->file_index(utf8_path));
    const auto log = indexer::parse_cochange("\0aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa\n\n"
                                             "\"src/caf\\303\\251.ts\"\nsrc/log.ts\n"sv,
                                             *snap_, "");
    EXPECT_EQ(log.commits, 1U);
    ASSERT_EQ(log.pairs.size(), 1U);
    EXPECT_EQ((log.pairs.at({std::string(utf8_path), "src/log.ts"})), 1U);

    // No file with a control character in its name is indexed, and `\f` is one: not the
    // letter of the file beside it.
    spit(repo() / "src/formffeed.ts", "export const f = 1;\n");
    index_ = open();
    snap_ = index_->settle().snapshot;
    ASSERT_TRUE(snap_->file_index("src/formffeed.ts"));
    const auto control = indexer::parse_cochange("\0aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa\n\n"
                                                 "\"src/form\\ffeed.ts\"\nsrc/log.ts\n"sv,
                                                 *snap_, "");
    EXPECT_EQ(control.commits, 1U);
    EXPECT_TRUE(control.pairs.empty());

    // A file named like a header or a commit line is still a file.
    spit(repo() / "commit deadbeef notes.ts", "export const n = 1;\n");
    index_ = open();
    snap_ = index_->settle().snapshot;
    const auto odd =
        indexer::parse_cochange("\0cccccccccccccccccccccccccccccccccccccccc\n\n"
                                "src/main.ts\ncommit deadbeef notes.ts\nsrc/log.ts\n"sv,
                                *snap_, "");
    EXPECT_EQ(odd.commits, 1U);
    EXPECT_EQ(odd.pairs.size(), 3U) << "three files, three pairs";
    EXPECT_EQ((odd.pairs.at({"src/log.ts", "src/main.ts"})), 1U);
    EXPECT_THROW(
        static_cast<void>(indexer::parse_cochange("commit deadbeef\n\nsrc/log.ts\n", *snap_, "")),
        core::ConfigError);

    // A commit over the cap counts every changed path, indexed or not.
    std::string big("\0bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb\n\nsrc/config.ts\nsrc/main.ts\n"sv);
    for (int i = 0; i < 70; ++i) {
        big += "gen/f" + std::to_string(i) + ".ts\n";
    }
    const auto skipped = indexer::parse_cochange(big, *snap_, "");
    EXPECT_EQ(skipped.skipped_commits, 1U);
    EXPECT_TRUE(skipped.pairs.empty());
}

TEST_F(ExportsHistory, CoChangePathsAreRepositoryRelative) {
    // The workspace is `app/` in its repository: `app/src/config.ts` is ours,
    // the sibling `tools/src/config.ts` is not, whatever its suffix.
    const auto log = indexer::parse_cochange("\0aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa\n\n"
                                             "app/src/config.ts\napp/src/main.ts\n"
                                             "tools/src/config.ts\nsrc/log.ts\n"sv,
                                             *snap_, "app/");
    EXPECT_EQ(log.pairs.size(), 1U);
    EXPECT_EQ((log.pairs.at({"src/config.ts", "src/main.ts"})), 1U);
}

TEST_F(ExportsHistory, BlameNamesTheNewestLineOfEachDefinition) {
    const std::string porcelain = "1111111111111111111111111111111111111111 1 6 1\nauthor "
                                  "Ann\nauthor-time 200\ncommitter-time 100\n"
                                  "filename repo-root/pkg/store.py\n\tdef open_store():\n"
                                  "2222222222222222222222222222222222222222 2 7 1\nauthor "
                                  "Bob\nauthor-time 50\ncommitter-time 200\n"
                                  "filename repo-root/pkg/store.py\n\t    return Store()\n";
    const auto store = snap_->file_index("pkg/store.py");
    if (!store) {
        ADD_FAILURE() << "pkg/store.py was not indexed";
        return;
    }
    const auto blame =
        indexer::parse_blame(porcelain, *snap_, *store, slurp(repo() / "pkg/store.py"));
    ASSERT_EQ(blame.size(), 1U);
    EXPECT_EQ(blame[0].name, "open_store");
    EXPECT_EQ(blame[0].author, "Bob");
    EXPECT_EQ(blame[0].time, 200);
    indexer::History::save(cache(), blame, "pkg/store.py");
    const auto history = indexer::History::load(cache());
    const auto* b = history.blame(handle("open_store"));
    ASSERT_NE(b, nullptr);
    EXPECT_EQ(b->commit, "2222222222222222222222222222222222222222");

    // SHA-256 object ids; another file's ingest keeps this file's rows.
    const std::string sha256(64, 'a');
    const auto service_file = snap_->file_index("pkg/service.py");
    if (!service_file) {
        ADD_FAILURE() << "pkg/service.py was not indexed";
        return;
    }
    const auto service = indexer::parse_blame(
        sha256 +
            " 4 4 1\nauthor Cy\nauthor-time 300\nfilename old/name.py\n\tdef serve(store=None):\n",
        *snap_, *service_file, slurp(repo() / "pkg/service.py"));
    ASSERT_EQ(service.size(), 1U) << "the line's final position, whatever file it came from";
    EXPECT_EQ(service[0].name, "serve");
    indexer::History::save(cache(), service, "pkg/service.py");
    const auto both = indexer::History::load(cache());
    EXPECT_NE(both.blame(handle("open_store")), nullptr);
    ASSERT_NE(both.blame(handle("serve")), nullptr);
    EXPECT_EQ(both.blame(handle("serve"))->commit, sha256);

    // Since then another symbol came whose handle begins the same, or one went.
    const auto full = snap_->symbols().key(indexer::resolve_symbol(*snap_, "serve")[0]).handle(32);
    ASSERT_NE(both.blame(full.substr(0, 9)), nullptr);
    EXPECT_EQ(both.blame(full.substr(0, 9))->commit, sha256);
    auto longer = service;
    longer[0].handle = full.substr(0, 9);
    indexer::History::save(cache(), longer, "pkg/service.py");
    const auto regrown = indexer::History::load(cache());
    ASSERT_NE(regrown.blame(handle("serve")), nullptr);
    EXPECT_EQ(regrown.blame(handle("serve"))->commit, sha256);
}

TEST_F(ExportsHistory, FoldedProfilesUseTheWholeParenthesizedLocation) {
    spit(repo() / "my lib/store.ts", "export function full() {}\n");
    spit(repo() / "lib/store.ts", "export function suffix() {}\n");
    index_ = open();
    snap_ = index_->settle().snapshot;
    const auto profile = indexer::parse_folded("serve (my lib/store.ts:1) 9\n", *snap_);
    ASSERT_EQ(profile.rows.size(), 1U);
    EXPECT_EQ(profile.rows[0].name, "full");
    EXPECT_EQ(profile.rows[0].self, 9U);
}

TEST_F(ExportsHistory, FoldedProfilesCountSelfAndTotalPerDefinition) {
    const auto profile = indexer::parse_folded("main;serve;open_store 30\n"
                                               "main;serve 10\n"
                                               "main;libc_read 5\n"
                                               "serve (pkg/service.py:5);Store.get 7\n"
                                               "garbage line\n",
                                               *snap_);
    EXPECT_EQ(profile.samples, 52U);
    EXPECT_EQ(profile.unmapped, 5U) << "libc_read is not in the workspace";
    ASSERT_FALSE(profile.rows.empty());
    EXPECT_EQ(profile.rows[0].name, "serve");
    EXPECT_EQ(profile.rows[0].total, 47U);
    EXPECT_EQ(profile.rows[0].self, 10U);
    indexer::History::save(cache(), profile);
    const auto h = indexer::History::load(cache());
    EXPECT_EQ(h.hottest(1), std::vector<std::string>{handle("serve")});
    ASSERT_NE(h.samples(handle("open_store")), nullptr);
    EXPECT_EQ(h.samples(handle("open_store"))->self, 30U);
}

TEST_F(ExportsHistory, ACorruptHistoryFileNamesTheIngestThatRewritesIt) {
    spit(cache() / "history" / "samples.tsv", "not\ta\trow\n");
    try {
        static_cast<void>(indexer::History::load(cache()));
        FAIL() << "expected ConfigError";
    } catch (const core::ConfigError& e) {
        EXPECT_NE(std::string(e.what()).find("ulsp ingest-profile"), std::string::npos);
    }
    EXPECT_TRUE(indexer::History::load(scratch_.path() / "nowhere").empty());

    // Each blamed file is stored apart: re-ingesting one repairs it, and the
    // other files' blame (written concurrently or not) is never rewritten.
    indexer::History::save(cache(), {{"#keep", "pkg/service.py", "serve", "Ann", 5, "c0ffee"}},
                           "pkg/service.py");
    indexer::History::save(cache(), {{"#old", "pkg/store.py", "open_store", "Al", 1, "dead"}},
                           "pkg/store.py");
    for (const auto& e : fs::directory_iterator(cache() / "history" / "blame")) {
        if (slurp(e.path()).find("#old") != std::string::npos) {
            spit(e.path(), "broken row\n");
        }
    }
    EXPECT_THROW(static_cast<void>(indexer::History::load(cache(), indexer::History::Part::blame)),
                 core::ConfigError);
    indexer::History::save(cache(), {{"#new", "pkg/store.py", "open_store", "Bo", 9, "beef"}},
                           "pkg/store.py");
    const auto repaired = indexer::History::load(cache(), indexer::History::Part::blame);
    ASSERT_NE(repaired.blame("#keep"), nullptr);
    ASSERT_NE(repaired.blame("#new"), nullptr);

    // Cells round-trip whatever a path holds.
    indexer::History::save(cache(), {{"#tab", "odd\tname\\x.py", "f", "A\nB", 2, "c"}},
                           "odd\tname\\x.py");
    const auto stored = indexer::History::load(cache(), indexer::History::Part::blame);
    const auto* odd = stored.blame("#tab"); // a pointer into `stored`: kept alive above
    ASSERT_NE(odd, nullptr);
    EXPECT_EQ(odd->path, "odd\tname\\x.py");
    EXPECT_EQ(odd->author, "A\nB");
    // ...and reach a terminal without their control characters.
    const auto shown = indexer::History::load(cache(), indexer::History::Part::blame)
                           .describe("#tab", "odd\tname\\x.py", "");
    EXPECT_NE(shown.find(" by A?B (c)"), std::string::npos) << shown;
}

// Every engine version has a cache directory of its own. The index in it is
// built again from the source; what was piped in cannot be.
TEST_F(ExportsHistory, AnUpgradeKeepsWhatWasPipedIn) {
    const cache::CacheEnv env{(scratch_.path() / "xdg").string(), std::nullopt, std::nullopt};
    const fs::path own = cache::cache_dir_for(repo(), env);
    const auto beside = [&](std::string_view suffix) {
        const auto name = cache::parse_cache_name(own.filename().string());
        return own.parent_path() / (name.value().root + std::string(suffix));
    };
    const auto ingest = [&](const fs::path& dir, const char* author, cache::WallTime used,
                            const fs::path& root) {
        fs::create_directories(dir);
        cache::write_usage(dir, fs::canonical(root), cache::root_identity(root).value(), used);
        indexer::History::save(dir, {{"#h", "pkg/store.py", "open_store", author, 7, "c0"}},
                               "pkg/store.py");
    };
    const auto author = [&] {
        const auto h = indexer::History::load(own);
        const auto* blame = h.blame("#h");
        return blame == nullptr ? std::string() : blame->author;
    };
    using namespace std::chrono_literals;
    const auto now = std::chrono::system_clock::now();
    ingest(beside(""), "older", now - 48h, repo());
    ingest(beside("-0.9.9-f1"), "newer", now - 1h, repo());
    const fs::path elsewhere = scratch_.path() / "elsewhere";
    fs::create_directories(elsewhere);
    ingest(beside("-0.9.8-f1"), "another tree's", now, elsewhere);
    fs::create_directories(beside("-0.9.7-f1")); // it never ingested anything

    { const auto index = open(options(own)); }
    EXPECT_EQ(author(), "newer");

    // Its own history, once there is any, is never replaced.
    indexer::History::save(own, {{"#h", "pkg/store.py", "open_store", "own", 9, "c1"}},
                           "pkg/store.py");
    { const auto index = open(options(own)); }
    EXPECT_EQ(author(), "own");
}

} // namespace
} // namespace ulsp::test
