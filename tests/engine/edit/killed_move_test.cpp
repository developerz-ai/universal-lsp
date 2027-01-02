// A move that is killed before each of its changes of the disk, one after the other: every import
// finds a file then, no text is gone, and the same call ends it and leaves nothing behind. ADR 0036
// has the states. On Linux, whose processes can be watched so; the code is the same elsewhere.
#include "edit_files.hpp"
#include "engine/core/error.hpp"
#include "engine/edit/move_files.hpp"
#include "linux_process.hpp"
#include "stopped_calls.hpp"

#include <gtest/gtest.h>

#if defined(__linux__)
#include <signal.h>
#include <sys/syscall.h>

#include <algorithm>
#include <cerrno>
#include <cstddef>
#include <filesystem>
#include <optional>
#include <ostream>
#include <string>
#include <vector>

namespace {

namespace fs = std::filesystem;
using ulsp::edit::DirectoryMove;
using ulsp::edit::FileMove;
using ulsp::edit::Replacement;
using ulsp::test::Ended;
using ulsp::test::slurp;
using ulsp::test::TempDir;
using ulsp::test::Went;

struct Way {
    std::string name;
    bool links = true;     // a file can have a second name
    bool exclusive = true; // and be renamed where nothing is, or be swapped with another one
    bool ends = true;      // the last importer can be written, so nothing is taken back
};

std::ostream& operator<<(std::ostream& out, const Way& way) {
    return out << way.name;
}

const std::string kUtil = "import './rest'\n";
const std::string kUtilMoved = "import '../src/rest'\n";
const std::string kKeep = "export {}\n";
const std::string kLog = "one\n"; // not indexed: whoever has it open may write to it
const std::string kUser = "import '../src/util'\n";
const std::string kUserMoved = "import '../lib/util'\n";

class EngineKilledMove : public ::testing::TestWithParam<Way> {
protected:
    fs::path at(const std::string& path) const { return dir_->path() / path; }

    void begin() {
        dir_.emplace();
        dir_->write("src/util.ts", kUtil);
        dir_->write("src/keep.ts", kKeep);
        dir_->write("src/dev.log", kLog);
        dir_->write("app/main.ts", kUser);
        dir_->write("app/other.ts", kUser);
    }

    /// What a plan of the disk as it is now has.
    std::vector<FileMove> moves() const {
        std::vector<FileMove> out;
        const auto add = [&](const std::string& name, const std::optional<std::string>& before,
                             const std::optional<std::string>& after) {
            if (fs::exists(at("src/" + name))) {
                out.push_back({at("src/" + name), at("lib/" + name), before, after});
            }
        };
        add("dev.log", std::nullopt, std::nullopt);
        add("keep.ts", kKeep, std::nullopt);
        add("util.ts", kUtil, kUtilMoved);
        return out;
    }

    std::vector<Replacement> edits() const {
        std::vector<Replacement> out;
        for (const auto* user : {"app/main.ts", "app/other.ts"}) {
            if (slurp(at(user)) == kUser) {
                out.push_back({at(user), kUser, kUserMoved});
            }
        }
        return out;
    }

    ulsp::edit::MoveOutcome move(const ulsp::edit::ReplaceFault& fault = {}) const {
        const std::vector<DirectoryMove> directories{{at("src"), at("lib")}};
        return ulsp::edit::move_files(dir_->path(), moves(), edits(), directories, fault);
    }

    /// How many files called `name` hold `text`, wherever they are.
    std::ptrdiff_t count(const std::string& name, const std::string& text) const {
        return std::ranges::count_if(
            fs::recursive_directory_iterator(dir_->path()), [&](const fs::directory_entry& each) {
                return each.is_regular_file() && each.path().filename() == name &&
                       slurp(each.path()) == text;
            });
    }

    /// As each call that writes does it first. Only a file that is written in steps has no name for
    /// a moment.
    void give_back() const {
        const auto stopped = ulsp::edit::put_back_stopped(dir_->path());
        EXPECT_TRUE(stopped.stuck.empty());
        EXPECT_TRUE(stopped.back.empty() || (GetParam().links && !GetParam().exclusive))
            << stopped.back.front();
    }

    void expect_that_it_works() const {
        for (const auto* user : {"app/main.ts", "app/other.ts"}) {
            const auto text = slurp(at(user));
            ASSERT_TRUE(text == kUser || text == kUserMoved) << user << ": " << text;
            EXPECT_EQ(slurp(at(text == kUser ? "src/util.ts" : "lib/util.ts")),
                      text == kUser ? kUtil : kUtilMoved)
                << user << " imports it";
        }
        EXPECT_GE(count("dev.log", kLog), 1);
        EXPECT_GE(count("keep.ts", kKeep), 1);
        EXPECT_GE(count("util.ts", kUtil) + count("util.ts", kUtilMoved), 1);
    }

    /// As `rename` with `apply` does it.
    void expect_that_the_next_call_ends_it() const {
        const auto resumed = ulsp::edit::finish_move(dir_->path(), at("src"), at("lib"));
        EXPECT_TRUE(resumed.back.empty());
        EXPECT_TRUE(resumed.pending.empty()) << ::testing::PrintToString(resumed.pending);
        if (fs::exists(at("src"))) {
            const auto out = move();
            EXPECT_TRUE(out.moved) << (out.blocked.empty() ? "" : out.blocked[0].problem);
            EXPECT_TRUE(out.left.empty()) << out.left[0].path << " " << out.left[0].why;
        }
        EXPECT_FALSE(fs::exists(at("src")));
        EXPECT_EQ(slurp(at("lib/util.ts")), kUtilMoved);
        EXPECT_EQ(slurp(at("lib/keep.ts")), kKeep);
        EXPECT_EQ(slurp(at("lib/dev.log")), kLog);
        EXPECT_EQ(slurp(at("app/main.ts")), kUserMoved);
        EXPECT_EQ(slurp(at("app/other.ts")), kUserMoved);
        const auto stagings = ulsp::test::stagings_below(dir_->path());
        EXPECT_TRUE(ulsp::edit::clear_stopped(dir_->path(), stagings).empty());
        EXPECT_TRUE(ulsp::test::stagings_below(dir_->path()).empty());
    }

    std::optional<TempDir> dir_;
};

// Else a move that comes to the wrong end, or to none, is taken for a system that cannot watch it.
TEST(EngineKilledProcess, SaysWhetherItWentWrongOrCouldNotBegin) {
    const auto ends = [](const auto& body) { return ulsp::test::kill_before_change(1, body); };
    if (ends([] { return Went::well; }) == Ended::not_traced) {
        GTEST_SKIP() << "this system lets no process be watched";
    }
    EXPECT_EQ(ends([] { return Went::well; }), Ended::by_itself);
    EXPECT_EQ(ends([] { return Went::wrong; }), Ended::failed);
    EXPECT_EQ(ends([] { return Went::nowhere; }), Ended::not_traced);
    EXPECT_EQ(ends([] {
                  ::raise(SIGTERM); // as a fault does, it ends who has no handler for it
                  return Went::well;
              }),
              Ended::failed);
}

TEST(EngineKilledMoveReceipt, RetiresOnlyAnEmptyReceiptOfACompletedMove) {
    for (const bool directory : {false, true}) {
        TempDir dir;
        const auto old = dir.path() / "src/util.ts";
        const auto kept = dir.path() / "lib/util.ts";
        dir.write("lib/util.ts", kUtilMoved);
        const auto receipt = kept.parent_path() /
                             ulsp::test::new_name(kUtil, kUtilMoved, "util.ts", "../src/util.ts");
        fs::create_directories(receipt);
        const auto finish = [&] {
            return ulsp::edit::finish_move(dir.path(), directory ? old.parent_path() : old,
                                           directory ? kept.parent_path() : kept);
        };
        dir.write("src/util.ts", kUtil);
        EXPECT_TRUE(finish().pending.empty());
        EXPECT_TRUE(fs::exists(receipt)) << "source still needs the receipt";
        fs::remove(old);
        dir.write("lib/util.ts", "saved since\n");
        EXPECT_TRUE(finish().pending.empty());
        EXPECT_TRUE(fs::exists(receipt)) << "destination no longer matches";
        dir.write("lib/util.ts", kUtilMoved);
        dir.write((receipt / "notes").lexically_relative(dir.path()).string(), "mine");
        EXPECT_TRUE(finish().pending.empty());
        EXPECT_TRUE(fs::exists(receipt / "notes"));
        fs::remove(receipt / "notes");
        EXPECT_TRUE(finish().pending.empty());
        EXPECT_FALSE(fs::exists(receipt));
        EXPECT_EQ(slurp(kept), kUtilMoved);
    }
}

TEST_P(EngineKilledMove, BeforeEachChangeOfTheDisk) {
    const auto body = [&] {
        if ((!GetParam().links && !ulsp::test::refuse(SYS_linkat, EPERM)) ||
            (!GetParam().exclusive && !ulsp::test::refuse(SYS_renameat2, EINVAL))) {
            return Went::nowhere;
        }
        const auto out = move([&](const fs::path& path) {
            if (!GetParam().ends && path == at("app/other.ts")) {
                throw ulsp::core::IoError("test", "the disk is full", "make room");
            }
        });
        return out.moved == GetParam().ends ? Went::well : Went::wrong;
    };
    constexpr int far_more_than_it_makes = 1000;
    int nth = 1;
    for (; nth < far_more_than_it_makes && !HasFailure(); ++nth) {
        SCOPED_TRACE("killed before change " + std::to_string(nth));
        begin();
        const auto ended = ulsp::test::kill_before_change(nth, body);
        if (ended == Ended::not_traced && nth == 1) {
            GTEST_SKIP() << "this system lets no process be watched, or refuses no call for one";
        }
        ASSERT_TRUE(ended == Ended::killed || ended == Ended::by_itself)
            << "it came to something else, or crashed";
        give_back();
        expect_that_it_works();
        expect_that_the_next_call_ends_it();
        if (ended == Ended::by_itself) {
            break;
        }
    }
    EXPECT_GT(nth, 20) << "it has more to do than that";
    EXPECT_LT(nth, far_more_than_it_makes);
}

INSTANTIATE_TEST_SUITE_P(
    Ways, EngineKilledMove,
    ::testing::Values(Way{"Usual"}, Way{"WithoutLinks", false}, Way{"GivingUp", true, true, false},
                      Way{"GivingUpWithoutLinks", false, true, false},
                      Way{"WithoutExclusiveRenames", true, false},
                      Way{"GivingUpWithoutExclusiveRenames", true, false, false}),
    [](const auto& way) { return way.param.name; });

} // namespace
#endif
