// A process that is killed while it writes a checkpoint, for real: nothing it holds is let go in
// order, no destructor runs, and what it has written lies there as it is. Whoever comes next has
// the index before or the one after, whole, and the leavings go with its own checkpoint.
//
// Every process here is a child: one that has threads must not be forked, and an index has some.
#include "engine/cache/checkpoint.hpp"
#include "index_fixture.hpp"

#include <sys/wait.h>
#include <unistd.h>

#include <csignal>
#include <exception>
#include <functional>
#include <iostream>
#include <memory>
#include <set>
#include <string>
#include <string_view>
#include <utility>

namespace ulsp::test {
namespace {

class KilledCheckpoint : public testing::Test {
protected:
    KilledCheckpoint() {
        copy_tree(ULSP_POLYGLOT_FIXTURE, repo());
        fs::create_directories(cache());
    }

    fs::path repo() const { return scratch_.path() / "repo"; }

    fs::path cache() const { return scratch_.path() / "cache"; }

    std::string told() const { return slurp(scratch_.path() / "told"); }

    /// Runs `body` in a process of its own; how that ended, as waitpid says it.
    static int in_child(const std::function<void()>& body) {
        const pid_t child = ::fork();
        if (child == 0) {
            int code = 0;
            try {
                body();
            } catch (const std::exception& e) {
                std::cerr << e.what() << "\n";
                code = 1;
            }
            ::_exit(testing::Test::HasFailure() ? 2 : code);
        }
        int status = -1;
        EXPECT_EQ(::waitpid(child, &status, 0), child);
        return status;
    }

    std::unique_ptr<indexer::WorkspaceIndex>
    open(core::BackgroundPool& pool, const core::Clock& clock, cache::FaultHook fault = {}) const {
        indexer::IndexOptions o;
        o.registry = registry_;
        o.pool = &pool;
        o.clock = &clock;
        o.cache_dir = cache();
        o.auto_base = false;
        o.checkpoint_fault = std::move(fault);
        return std::make_unique<indexer::WorkspaceIndex>(repo(), std::move(o));
    }

    /// Indexes what is there and saves it, killed before the `nth` step of that; 0: not.
    int save(int nth) const {
        return in_child([&] {
            core::BackgroundPool pool(2);
            const core::SystemClock clock;
            int seen = 0;
            const auto index = open(pool, clock, [&](std::string_view) {
                if (++seen == nth) {
                    ::kill(::getpid(), SIGKILL);
                    // Another thread may be the one it reaches first (macOS): kill returns then,
                    // and this one would take the step it is to be killed before.
                    for (;;) {
                        ::pause();
                    }
                }
            });
            index->settle();
            index->checkpoint();
        });
    }

    /// What the next process finds, before it looks at the disk: the functions called kill*.
    std::string find() const {
        EXPECT_EQ(in_child([&] {
                      core::BackgroundPool pool(2);
                      const core::SystemClock clock;
                      const auto index = open(pool, clock);
                      index->load_answers();
                      EXPECT_EQ(index->load_report().source, indexer::LoadReport::Source::own);
                      EXPECT_EQ(index->load_report().discarded, "");
                      std::set<std::string> names;
                      const auto snapshot = index->snapshot();
                      const auto& table = snapshot->symbols();
                      for (analysis::index::Row row = 0; row < table.size(); ++row) {
                          if (table.live(row) && table.name(row).starts_with("kill")) {
                              names.insert(std::string(table.name(row)));
                          }
                      }
                      std::string text;
                      for (const auto& name : names) {
                          text += name + " ";
                      }
                      spit(scratch_.path() / "told", text);
                  }),
                  0);
        return told();
    }

    std::shared_ptr<const analysis::parse::LanguageRegistry> registry_ =
        analysis::parse::borrowed(analysis::parse::LanguageRegistry::builtin());
    TempDir scratch_;
};

TEST_F(KilledCheckpoint, LeavesTheOneBeforeOrTheOneAfter) {
    spit(repo() / "go/kill.go", "package main\n\nfunc kill0() {}\n");
    ASSERT_EQ(save(0), 0);
    ASSERT_EQ(find(), "kill0 ");
    std::string before = "kill0 ";
    int after = 0;
    int step = 1;
    for (;; ++step) {
        ASSERT_LT(step, 50);
        SCOPED_TRACE("killed before step " + std::to_string(step));
        const std::string name = "kill" + std::to_string(step);
        spit(repo() / "go/kill.go", "package main\n\nfunc " + name + "() {}\n");
        const int ended = save(step);
        if (WIFEXITED(ended)) {
            ASSERT_EQ(ended, 0);
            before = name + " ";
            break; // there are no more steps
        }
        ASSERT_EQ(WTERMSIG(ended), SIGKILL);
        const std::string found = find();
        if (found != before) {
            EXPECT_EQ(found, name + " ");
            before = found;
            ++after;
        }
    }
    EXPECT_EQ(find(), before);
    EXPECT_EQ(after, 1) << "only what comes after the rename of the index";
    EXPECT_GE(step, 13) << "facts, a pack and the index, each with its steps";
    const auto named = cache::checkpoint_parts(cache());
    const std::set<std::string> parts(named.begin(), named.end());
    for (const auto& entry : fs::directory_iterator(cache())) {
        const std::string name = entry.path().filename().string();
        EXPECT_FALSE(name.ends_with(".tmp")) << name;
        if (name.ends_with(".ulf") || name.ends_with(".ulp")) {
            EXPECT_TRUE(parts.contains(name)) << name << " is of a process that was killed";
        }
    }
}

} // namespace
} // namespace ulsp::test
