// A process that is killed while it writes a checkpoint, for real: nothing it holds is let go in
// order, no destructor runs, and what it has written lies there as it is. Whoever comes next has
// the index before or the one after, whole, and the leavings go with its own checkpoint.
//
// Every process here is a child: one that has threads must not be forked, and an index has some.
#include "../edit/linux_process.hpp"
#include "engine/cache/checkpoint.hpp"
#include "engine/cache/snapshot_export.hpp"
#include "engine/core/file_lock.hpp"
#include "engine/core/owned_file.hpp"
#include "index_fixture.hpp"

#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <csignal>
#include <exception>
#include <functional>
#include <iostream>
#include <memory>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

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

    static std::set<std::string> names_in(const fs::path& dir) {
        std::set<std::string> names;
        for (const auto& entry : fs::directory_iterator(dir)) {
            names.insert(entry.path().filename().string());
        }
        return names;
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

#if defined(__linux__)
// Somebody puts a file where a snapshot is about to have one, or saves one over what it has there,
// right before each change of the disk that the copy makes: it is not written to, and does not go
// with a snapshot that comes to nothing.
TEST_F(KilledCheckpoint, ASnapshotLeavesTheFilesThatComeInItsWay) {
    ASSERT_EQ(save(0), 0);
    auto names = cache::checkpoint_parts(cache());
    names.emplace_back(cache::index_file);
    const auto to = scratch_.path() / "snapshot";
    const auto save_over = [&](const std::string& name) {
        spit(to / "saved", "mine");
        fs::rename(to / "saved", to / name);
    };
    for (const auto& way : std::vector<std::pair<bool, bool>>{
             {true, false}, {false, false}, {true, true}, {false, true}}) {
        const bool links = way.first;
        const bool over = way.second;
        const auto body = [&] {
            if (!links && (!refuse(SYS_linkat, EPERM)
#if defined(SYS_link)
                           || !refuse(SYS_link, EPERM)
#endif
                               )) {
                return Went::nowhere;
            }
            try {
                const bool as_asked = cache::export_snapshot(cache(), to, {}).linked == links;
                return as_asked ? Went::well : Went::wrong;
            } catch (const core::FileExists&) {
                return Went::well;
            } catch (const core::Error& e) {
                std::cerr << (over ? "" : e.what());
                return over ? Went::well : Went::wrong; // what was saved is no part of an index
            }
        };
        std::size_t kept = 0;
        for (int nth = 1;; ++nth) {
            ASSERT_LT(nth, 100);
            SCOPED_TRACE((links ? "linked, before change " : "copied, before change ") +
                         std::to_string(nth));
            fs::remove_all(to);
            bool stopped = false;
            std::vector<std::string> mine;
            const auto ended = stop_before_change(nth, body, [&] {
                stopped = true;
                for (const auto& name : names) {
                    if (!fs::is_directory(to) || fs::exists(to / name) != over) {
                        continue;
                    }
                    over ? save_over(name) : spit(to / name, "mine");
                    mine.push_back(name);
                }
                return true;
            });
            if (ended == Ended::not_traced && nth == 1) {
                GTEST_SKIP()
                    << "this system lets no process be watched, or refuses no call for one";
            }
            ASSERT_EQ(ended, Ended::by_itself);
            for (const auto& name : mine) {
                EXPECT_EQ(slurp(to / name), "mine") << name;
            }
            kept += mine.size();
            if (!stopped) {
                break; // it makes no more changes
            }
        }
        EXPECT_GE(kept, names.size());
    }
}

// No snapshot comes of it, and right before each change that it makes then somebody saves over what
// it has there: no name that they can use too is taken away, nor is there one yet.
TEST_F(KilledCheckpoint, ASnapshotThatFailsTakesNoNameAway) {
    ASSERT_EQ(save(0), 0);
    fs::remove(cache() / cache::checkpoint_parts(cache()).front());
    const auto to = scratch_.path() / "snapshot";
    for (const bool links : {true, false}) {
        const auto body = [&] {
            if (!links && (!refuse(SYS_linkat, EPERM)
#if defined(SYS_link)
                           || !refuse(SYS_link, EPERM)
#endif
                               )) {
                return Went::nowhere;
            }
            try {
                static_cast<void>(cache::export_snapshot(cache(), to, {}));
                return Went::wrong;
            } catch (const core::Error&) {
                return Went::well;
            }
        };
        for (int nth = 1; nth <= 11; ++nth) { // two tries of its sixteen
            SCOPED_TRACE((links ? "linked, before change " : "copied, before change ") +
                         std::to_string(nth));
            fs::remove_all(to);
            bool saved = false;
            const auto ended = stop_before_change(nth, body, [&] {
                saved = fs::exists(to / cache::index_file);
                if (saved) {
                    spit(scratch_.path() / "saved", "mine");
                    fs::rename(scratch_.path() / "saved", to / cache::index_file);
                }
                return true;
            });
            if (ended == Ended::not_traced && nth == 1) {
                GTEST_SKIP()
                    << "this system lets no process be watched, or refuses no call for one";
            }
            ASSERT_EQ(ended, Ended::by_itself);
            EXPECT_FALSE(saved) << "it has its name before it is known to be whole";
            EXPECT_EQ(slurp(to / cache::index_file), saved ? "mine" : "");
        }
    }
}

// A checkpoint puts its index in the place of the one that is about to be linked, and takes a part
// of that away: the link is of the new one, and goes too when no snapshot comes of it.
TEST_F(KilledCheckpoint, ASnapshotThatComesToNothingLeavesNoIndex) {
    ASSERT_EQ(save(0), 0);
    const auto part = cache::checkpoint_parts(cache()).front();
    const auto index = cache() / cache::index_file;
    const auto to = scratch_.path() / "snapshot";
    const auto aside = scratch_.path() / "aside";
    const auto body = [&] {
        try {
            static_cast<void>(cache::export_snapshot(cache(), to, {}));
        } catch (const core::Error&) { // some part was there no more, each time that it looked
        }
        return Went::well;
    };
    int nothing = 0;
    for (int nth = 1;; ++nth) {
        ASSERT_LT(nth, 100);
        SCOPED_TRACE("before change " + std::to_string(nth));
        fs::remove_all(to);
        bool stopped = false;
        const auto ended = stop_before_change(nth, body, [&] {
            stopped = true;
            fs::copy_file(index, scratch_.path() / "newer");
            fs::rename(scratch_.path() / "newer", index);
            fs::rename(cache() / part, aside);
            return true;
        });
        if (ended == Ended::not_traced && nth == 1) {
            GTEST_SKIP() << "this system lets no process be watched";
        }
        ASSERT_EQ(ended, Ended::by_itself);
        if (!stopped) {
            break; // it makes no more changes
        }
        fs::rename(aside, cache() / part);
        if (!fs::exists(to / part)) {
            EXPECT_TRUE(fs::is_empty(to)) << "an index without all of its parts";
            ++nothing;
        }
    }
    EXPECT_GE(nothing, 2) << "before the index, and before that part";
}

// What it had made was there for good, and the next one refused the directory until somebody
// emptied it. The index has moved on since, so what was taken is no part of what comes.
TEST_F(KilledCheckpoint, ASnapshotAfterOneThatWasKilledIsWholeAndAlone) {
    ASSERT_EQ(save(0), 0);
    const auto older = scratch_.path() / "older";
    copy_tree(cache(), older);
    spit(repo() / "go/kill.go", "package main\n\nfunc kill1() {}\n");
    ASSERT_EQ(save(0), 0);
    const auto parts = cache::checkpoint_parts(cache());
    std::set<std::string> names(parts.begin(), parts.end());
    names.emplace(cache::index_file);
    const auto old_parts = cache::checkpoint_parts(older);
    const auto to = scratch_.path() / "snapshot";
    int half_way = 0;
    for (int nth = 1;; ++nth) {
        ASSERT_LT(nth, 100);
        SCOPED_TRACE("killed before change " + std::to_string(nth));
        fs::remove_all(to);
        const auto ended = kill_before_change(nth, [&] {
            static_cast<void>(cache::export_snapshot(older, to, {}));
            return Went::well;
        });
        if (ended == Ended::not_traced && nth == 1) {
            GTEST_SKIP() << "this system lets no process be watched";
        }
        if (ended == Ended::by_itself) {
            break; // it makes no more changes
        }
        ASSERT_EQ(ended, Ended::killed);
        if (fs::exists(to / cache::index_file)) {
            EXPECT_EQ(in_child([&] {
                          EXPECT_TRUE(cache::load_checkpoint(to, {}).missing_facts.empty());
                      }),
                      0)
                << "it has its name, and is not whole";
            continue;
        }
        half_way +=
            std::ranges::any_of(old_parts, [&](const auto& each) { return fs::exists(to / each); })
                ? 1
                : 0;
        ASSERT_EQ(in_child([&] { static_cast<void>(cache::export_snapshot(cache(), to, {})); }), 0);
        EXPECT_EQ(names_in(to), names);
    }
    EXPECT_GE(half_way, 1) << "with a part there, and no index";
}

// What was there before is no leaving of an export, whatever lies beside it.
TEST_F(KilledCheckpoint, ASnapshotRefusesADirectoryWithAFileOfSomebodyInIt) {
    ASSERT_EQ(save(0), 0);
    const auto to = scratch_.path() / "snapshot";
    const auto part = cache::checkpoint_parts(cache()).front();
    for (const auto& mine : {std::string("notes.txt"), part}) {
        fs::create_directories(to / ".ulsp-tmp-1"); // of one that was killed before it had an index
        spit(to / mine, "mine");
        EXPECT_THROW(static_cast<void>(cache::export_snapshot(cache(), to, {})), core::FileExists);
        EXPECT_EQ(slurp(to / mine), "mine");
        fs::remove_all(to);
    }
}

TEST_F(KilledCheckpoint, ASnapshotIsRefusedWhileAnotherIsMadeThere) {
    ASSERT_EQ(save(0), 0);
    const auto to = scratch_.path() / "snapshot";
    fs::create_directories(to / ".ulsp-tmp-1");
    const auto other = core::FileLock::try_lock(to / ".ulsp-tmp-lock");
    ASSERT_TRUE(other);
    EXPECT_THROW(static_cast<void>(cache::export_snapshot(cache(), to, {})), core::FileExists);
    EXPECT_TRUE(fs::exists(to / ".ulsp-tmp-1"));
    EXPECT_TRUE(other->is_of(to / ".ulsp-tmp-lock"));
}

// A disk that has no locks, as an NFS mount whose server keeps none: an empty directory is taken as
// ever. Whether what an export made is of one that still runs nobody can say there, so it stays.
TEST_F(KilledCheckpoint, ASnapshotWithoutLocksTakesAnEmptyDirectoryAlone) {
    ASSERT_EQ(save(0), 0);
    const auto parts = cache::checkpoint_parts(cache());
    std::set<std::string> names(parts.begin(), parts.end());
    names.emplace(cache::index_file);
    const auto to = scratch_.path() / "snapshot";
    const auto export_without_locks = [&](bool is_taken) {
        const auto body = [&] {
            if (!refuse(SYS_flock, ENOLCK)) {
                return Went::nowhere;
            }
            try {
                static_cast<void>(core::FileLock::try_lock(scratch_.path() / "probe"));
                return Went::wrong;          // the kernel locks all the same
            } catch (const core::IoError&) { // as it is told to
            }
            try {
                static_cast<void>(cache::export_snapshot(cache(), to, {}));
                return is_taken ? Went::well : Went::wrong;
            } catch (const core::FileExists& e) {
                const bool says_why = e.problem().find("no locks") != std::string::npos;
                return !is_taken && says_why ? Went::well : Went::wrong;
            } catch (const core::Error&) {
                return Went::wrong;
            }
        };
        return stop_before_change(1000, body, [] { return true; });
    };
    for (const bool is_there : {false, true}) {
        SCOPED_TRACE(is_there ? "an empty directory" : "a new one");
        fs::remove_all(to);
        if (is_there) {
            fs::create_directory(to);
        }
        const auto ended = export_without_locks(true);
        if (ended == Ended::not_traced) {
            GTEST_SKIP() << "this system lets no process be watched, or refuses no call for one";
        }
        ASSERT_EQ(ended, Ended::by_itself);
        EXPECT_EQ(names_in(to), names);
        EXPECT_EQ(
            in_child([&] { EXPECT_TRUE(cache::load_checkpoint(to, {}).missing_facts.empty()); }),
            0);
    }
    fs::remove_all(to);
    fs::create_directories(to / ".ulsp-tmp-1");
    EXPECT_EQ(export_without_locks(false), Ended::by_itself);
    EXPECT_EQ(names_in(to), std::set<std::string>{".ulsp-tmp-1"});
    // With locks it is known to be over.
    ASSERT_EQ(in_child([&] { static_cast<void>(cache::export_snapshot(cache(), to, {})); }), 0);
    EXPECT_EQ(names_in(to), names);
}
#endif

} // namespace
} // namespace ulsp::test
