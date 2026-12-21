// The dz contract (plan 101 slice 26), items 4-8, as tests: what the sibling
// repo developerz.ai relies on when it drives `ulsp` by exit code, stats the
// marker, snapshots under a live writer, indexes worktrees and runs us in CI
// sandboxes. A failure here breaks dz, whatever else is green.
#include "../cli/cli_fixture.hpp"
#include "engine/cache/marker.hpp"
#include "engine/cache/snapshot_export.hpp"

#include <exception>
#include <regex>
#include <set>
#include <thread>

namespace ulsp::test {
namespace {

using cli::Exit;

class DzContract : public CliFixture {};

std::set<std::string> tree(const fs::path& dir) {
    std::set<std::string> out;
    std::error_code ec;
    for (const auto& e : fs::recursive_directory_iterator(dir, ec)) {
        out.insert(fs::relative(e.path(), dir).generic_string());
    }
    return out;
}

// #4: `init` repairs; `sync` is cheap and prints the changed count; exit
// codes are verdicts. (`--version` printing bare X.Y.Z is the
// engine_cli_smoke.version test on the real binary.)
TEST_F(DzContract, Item4InitRepairsAHalfWrittenIndex) {
    ASSERT_EQ(run({"init"}).exit, Exit::ok);
    // A crash mid-checkpoint as dz would find it: a torn temp file and a
    // truncated index beside it.
    spit(cache_dir() / "index.ulix.tmp", "torn");
    const auto index = slurp(cache_dir() / cache::index_file);
    spit(cache_dir() / cache::index_file, index.substr(0, index.size() / 3));
    EXPECT_EQ(run({"status"}).exit, Exit::unusable);
    const auto repaired = run({"init"});
    EXPECT_EQ(repaired.exit, Exit::ok);
    EXPECT_NE(repaired.err.find("discarded the cached index"), std::string::npos);
    EXPECT_EQ(run({"status", "--strict"}).exit, Exit::ok);
    EXPECT_FALSE(fs::exists(cache_dir() / "index.ulix.tmp"));
}

TEST_F(DzContract, Item4SyncPrintsChangedCount) {
    ASSERT_EQ(run({"init"}).exit, Exit::ok);
    const std::regex changed("^changed [0-9]+ files\n$");
    const auto noop = run({"sync"});
    EXPECT_EQ(noop.exit, Exit::ok);
    EXPECT_TRUE(std::regex_match(noop.out, changed)) << noop.out;
    spit(repo() / "src/new.ts", "export const x = 1;\n");
    EXPECT_EQ(run({"sync"}).out, "changed 1 files\n");
}

// #5: a usable-index marker dz can stat, with stable fields, never committed.
TEST_F(DzContract, Item5MarkerIsWrittenOnlyByInitAndSync) {
    EXPECT_FALSE(fs::exists(cache::marker_path(repo())));
    ASSERT_EQ(run({"init"}).exit, Exit::ok);
    const auto doc = rpc::JsonDoc::parse(slurp(cache::marker_path(repo())));
    const auto m = doc.root();
    EXPECT_EQ(m.require("format").as_int(), 1);
    EXPECT_TRUE(m.require("engine_version").is_string());
    EXPECT_EQ(m.require("cache_dir").as_string(), cache_dir().string());
    EXPECT_GE(m.require("epoch").as_int(), 1);
    EXPECT_TRUE(m.require("complete").as_bool());
    EXPECT_EQ(slurp(repo() / ".ulsp" / ".gitignore"), "*\n");
    // Query verbs and settle never create or touch it.
    fs::remove_all(repo() / ".ulsp");
    run({"search", "x"});
    run({"settle"});
    run({"status"});
    EXPECT_FALSE(fs::exists(repo() / ".ulsp"));
    EXPECT_EQ(run({"status", "--strict"}).exit, Exit::verdict_false); // no marker: not usable
    run({"sync"});
    EXPECT_TRUE(cache::usable(cache::read_marker(repo())));
}

// #6: snapshot under a live writer, then a fast sync of another checkout.
TEST_F(DzContract, Item6SnapshotUnderALiveWriterThenFastSyncAnotherSha) {
    ASSERT_EQ(run({"init"}).exit, Exit::ok);
    std::exception_ptr writer_error;
    std::jthread writer([&](const std::stop_token& stop) {
        try {
            core::SystemClock clock;
            core::BackgroundPool pool(2);
            for (int i = 0; !stop.stop_requested(); ++i) {
                spit(repo() / "src/churn.ts", "export const n" + std::to_string(i) + " = 1;\n");
                indexer::IndexOptions o;
                o.registry =
                    analysis::parse::borrowed(analysis::parse::LanguageRegistry::builtin());
                o.pool = &pool;
                o.clock = &clock;
                o.cache_dir = cache_dir();
                o.auto_base = false;
                indexer::WorkspaceIndex index(repo(), std::move(o));
                index.settle();
                index.checkpoint();
            }
        } catch (...) {
            writer_error = std::current_exception();
        }
    });
    std::vector<fs::path> snapshots;
    for (int i = 0; i < 5; ++i) {
        const fs::path dir = scratch_.path() / ("snap" + std::to_string(i));
        const auto r = run({"index", "snapshot", dir.string(), "--json"});
        EXPECT_EQ(r.exit, Exit::ok) << r.out << r.err;
        snapshots.push_back(dir);
    }
    writer.request_stop();
    writer.join();
    ASSERT_NO_THROW({
        if (writer_error) {
            std::rethrow_exception(writer_error);
        }
    });
    // One more with the writer done: it holds the writer's last churn file.
    const fs::path last = scratch_.path() / "snap-last";
    ASSERT_EQ(run({"index", "snapshot", last.string()}).exit, Exit::ok);
    snapshots.push_back(last);
    for (const auto& dir : snapshots) {
        const auto loaded = cache::load_checkpoint(dir, {}); // consistent: loads whole
        EXPECT_TRUE(loaded.missing_facts.empty());
        EXPECT_EQ(fs::path(loaded.state.meta.root), fs::canonical(repo()));
    }

    // Another checkout at another sha: one file differs from the snapshot.
    const fs::path other = scratch_.path() / "review";
    copy_tree(ULSP_POLYGLOT_FIXTURE, other);
    spit(other / "pkg/store.py", slurp(other / "pkg/store.py") + "\n\ndef reviewed():\n"
                                                                 "    return 1\n");
    const auto sync = run({"sync", other.string(), "--base", snapshots.back().string(), "--json"});
    ASSERT_EQ(sync.exit, Exit::ok) << sync.out << sync.err;
    const auto sync_doc = sync.json();
    const auto data = sync_doc.root().require("data");
    EXPECT_EQ(data.require("loaded_from").as_string(), "base");
    // Changed relative to the snapshot: the edit, plus the writer's churn file
    // the review checkout does not have.
    EXPECT_EQ(data.require("changed").as_int(), 2);
    EXPECT_EQ(data.require("parsed").as_int(), 1); // only the edited file was parsed
    EXPECT_EQ(run({"symbol", "reviewed", "--root", other.string()}).exit, Exit::ok);
}

// #7: worktrees get an index, overlaid on the main checkout's.
TEST_F(DzContract, Item7WorktreeOverlaysTheMainCheckoutIndex) {
    // main checkout = repo(), with a .git directory; a linked worktree beside it.
    fs::create_directories(repo() / ".git" / "worktrees" / "wt");
    spit(repo() / ".git" / "HEAD", "ref: refs/heads/main\n");
    spit(repo() / ".git" / "worktrees" / "wt" / "commondir", "../..\n");
    const fs::path wt = scratch_.path() / "wt";
    copy_tree(ULSP_POLYGLOT_FIXTURE, wt);
    spit(wt / ".git", "gitdir: " + (repo() / ".git" / "worktrees" / "wt").string() + "\n");
    spit(wt / "go/main.go", "package main\n\nfunc greet(name string) string {\n\treturn name\n}\n\n"
                            "func wave() {}\n\nfunc main() {\n\twave()\n}\n");

    ASSERT_EQ(run({"init"}).exit, Exit::ok);
    const auto r = run({"init", wt.string(), "--json"});
    ASSERT_EQ(r.exit, Exit::ok) << r.out << r.err;
    const auto doc = r.json();
    const auto data = doc.root().require("data");
    EXPECT_EQ(data.require("loaded_from").as_string(), "base");
    EXPECT_EQ(data.require("parsed").as_int(), 1); // go/main.go, nothing else

    // Answers in the worktree equal a fresh index of the edited tree.
    const auto overlay = run({"relations", "go/main.go:main", "--root", wt.string()});
    const fs::path fresh = scratch_.path() / "fresh";
    copy_tree(wt, fresh);
    fs::remove(fresh / ".git");
    ASSERT_EQ(run({"init", fresh.string()}).exit, Exit::ok);
    EXPECT_EQ(run({"relations", "go/main.go:main", "--root", fresh.string()}).out, overlay.out);
    EXPECT_NE(overlay.out.find("wave"), std::string::npos);

    // The worktree's own checkpoint stores only its delta: the facts of the
    // one file that differs, not the main checkout's.
    const auto facts_bytes = [](const fs::path& dir) {
        std::uintmax_t n = 0;
        for (const auto& e : fs::directory_iterator(dir)) {
            n += e.path().filename().string().starts_with("facts-") ? e.file_size() : 0;
        }
        return n;
    };
    const auto wt_bytes = facts_bytes(cache::cache_dir_for(wt, cache_env()));
    const auto main_bytes = facts_bytes(cache_dir());
    EXPECT_GT(wt_bytes, 0U);
    EXPECT_LT(wt_bytes * 3, main_bytes);
}

// #8 (runner side): batch verbs create nothing outside the cache directory
// and the marker — no $HOME registry, no pid files, no stray logs. The
// stdin-EOF exit of `serve --no-daemon` is engine_cli_smoke.serve_*.
TEST_F(DzContract, Item8VerbsWriteOnlyTheCacheDirAndTheMarker) {
    const auto repo_before = tree(repo());
    const fs::path home = scratch_.path() / "home";
    fs::create_directories(home);
    for (const auto& args : std::vector<std::vector<std::string_view>>{
             {"init"}, {"sync"}, {"status"}, {"search", "x"}, {"impact", "serve"}, {"doctor"}}) {
        run(args);
    }
    auto repo_after = tree(repo());
    for (const auto& added : {".ulsp", ".ulsp/.gitignore", ".ulsp/index.json"}) {
        EXPECT_EQ(repo_after.erase(added), 1U) << added;
    }
    EXPECT_EQ(repo_after, repo_before);
    EXPECT_TRUE(fs::is_empty(home));
    for (const auto& entry : tree(xdg())) {
        EXPECT_TRUE(entry.starts_with("ulsp")) << entry;
    }
}

} // namespace
} // namespace ulsp::test
