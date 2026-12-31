// Another process moves or removes the file that a call is moving. Each of the two finds the old
// name gone and could take that for its own work, and the file is at two places then: so it is
// said, with where the other one has put it.
#include "edit_files.hpp"
#include "engine/edit/move_files.hpp"
#include "stopped_calls.hpp"

#include <gtest/gtest.h>

#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace {

namespace fs = std::filesystem;
using ulsp::edit::DirectoryMove;
using ulsp::edit::FileMove;
using ulsp::edit::move_files;
using ulsp::edit::MoveOutcome;
using ulsp::edit::Replacement;
using ulsp::test::slurp;
using ulsp::test::TempDir;

const std::string kUtil = "import './log'\n";

class EngineTakenMeanwhile : public ::testing::Test {
protected:
    void SetUp() override { begin(); }

    void begin() {
        dir_.emplace();
        dir_->write("src/util.ts", kUtil);
        dir_->write("main.ts", "import './src/util'\n");
    }

    fs::path at(const std::string& path) const { return dir_->path() / path; }

    FileMove util(const std::string& to, const std::optional<std::string>& after = {}) const {
        return {at("src/util.ts"), at(to), kUtil, after};
    }

    /// Moves src/util.ts to lib/util.ts. While its importer is written, `other` is done.
    MoveOutcome moved(const std::function<void()>& other,
                      const std::optional<std::string>& after = {},
                      const std::vector<DirectoryMove>& directories = {}) const {
        const std::vector<FileMove> one{util("lib/util.ts", after)};
        const std::vector<Replacement> main{
            {at("main.ts"), "import './src/util'\n", "import './lib/util'\n"}};
        bool done = false;
        auto out = move_files(dir_->path(), one, main, directories, [&](const fs::path& path) {
            if (path == at("main.ts") && !std::exchange(done, true)) {
                other();
            }
        });
        EXPECT_TRUE(out.moved);
        EXPECT_TRUE(out.left.empty());
        EXPECT_EQ(slurp(at("main.ts")), "import './lib/util'\n");
        EXPECT_FALSE(fs::exists(at("src/util.ts")));
        EXPECT_TRUE(ulsp::test::stagings_below(dir_->path()).empty());
        EXPECT_EQ(out.gone.size(), 1U);
        if (out.gone.empty()) {
            out.gone.emplace_back(); // and the test has failed
        }
        return out;
    }

    std::optional<TempDir> dir_;
};

// Two servers: whether the text changes or not, the old file is the other one's by now.
TEST_F(EngineTakenMeanwhile, ToAnotherPlaceByAnotherCall) {
    for (const std::optional<std::string>& after :
         {std::optional<std::string>{}, std::optional<std::string>("import '../src/log'\n")}) {
        begin();
        const auto gone = moved(
                              [&] {
                                  const std::vector<FileMove> elsewhere{util("desk/util.ts")};
                                  const auto out = move_files(dir_->path(), elsewhere, {});
                                  EXPECT_TRUE(out.moved);
                                  EXPECT_TRUE(out.gone.empty()) << "it took the name away itself";
                              },
                              after)
                              .gone.front();
        EXPECT_EQ(gone.move, 0U);
        EXPECT_EQ(gone.now, at("desk/util.ts"));
        EXPECT_FALSE(gone.new_too);
        EXPECT_EQ(slurp(at("lib/util.ts")), after.value_or(kUtil));
        EXPECT_EQ(slurp(at("desk/util.ts")), kUtil);
    }
}

TEST_F(EngineTakenMeanwhile, WithTheDirectoryItIsIn) {
    const auto gone =
        moved([&] { fs::rename(at("src"), at("old")); }, {}, {{at("src"), at("lib")}}).gone.front();
    EXPECT_EQ(gone.now, at("old/util.ts"));
}

TEST_F(EngineTakenMeanwhile, RemovedAndNowhereElse) {
    const auto gone = moved([&] { fs::remove(at("src/util.ts")); }).gone.front();
    EXPECT_EQ(gone.now, fs::path());
    EXPECT_FALSE(gone.new_too);
    EXPECT_EQ(slurp(at("lib/util.ts")), kUtil);
}

TEST_F(EngineTakenMeanwhile, TheNewOneToo) {
    const auto gone = moved([&] {
                          fs::rename(at("lib/util.ts"), at("mine.ts"));
                          fs::remove(at("src/util.ts"));
                      }).gone.front();
    EXPECT_TRUE(gone.new_too);
    EXPECT_EQ(gone.now, at("mine.ts"));
    EXPECT_FALSE(fs::exists(at("lib/util.ts")));
}

// Which of its names somebody has just made, nobody knows: no other place is claimed.
TEST_F(EngineTakenMeanwhile, AFileThatHadOneMoreNameBefore) {
    fs::create_hard_link(at("src/util.ts"), at("twin.ts"));
    EXPECT_EQ(moved([&] { fs::remove(at("src/util.ts")); }).gone.front().now, fs::path());
}

} // namespace
