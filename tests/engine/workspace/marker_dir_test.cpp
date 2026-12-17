// The markers a macOS flush waits for, in a TMPDIR others may write to: whatever is
// put where the directory was, nothing of this account is written or removed there.
#include "../core/temp_dir.hpp"
#include "engine/core/error.hpp"
#include "watch/marker_dir.hpp"

#include <gtest/gtest.h>

#include <fstream>
#include <iterator>
#include <optional>
#include <string>

namespace ulsp::test {
namespace {

namespace fs = std::filesystem;

class MarkerDirTest : public testing::Test {
protected:
    MarkerDirTest() {
        fs::create_directories(tmp());
        fs::permissions(tmp(), fs::perms::owner_all);
        fs::create_directories(precious());
        std::ofstream(precious() / "1") << "precious";
    }

    fs::path tmp() const { return scratch_.path() / "tmp"; }

    /// A directory of this account that nobody meant to hand out.
    fs::path precious() const { return scratch_.path() / "home"; }

    void expect_precious_untouched() const {
        std::ifstream in(precious() / "1");
        EXPECT_EQ(std::string(std::istreambuf_iterator<char>(in), {}), "precious");
        EXPECT_EQ(std::distance(fs::directory_iterator(precious()), fs::directory_iterator()), 1);
    }

    TempDir scratch_;
    std::optional<watch::MarkerDir> markers_;
};

TEST_F(MarkerDirTest, MarkersComeAndGoAndTheDirectoryGoesLast) {
    markers_.emplace(tmp());
    const fs::path at = markers_->path();
    EXPECT_EQ(at.parent_path(), fs::canonical(tmp()));
    EXPECT_EQ(fs::status(at).permissions(), fs::perms::owner_all);
    EXPECT_TRUE(markers_->put(1));
    EXPECT_TRUE(fs::is_regular_file(at / "1"));
    EXPECT_FALSE(markers_->put(1)) << "never over one that exists";
    markers_->remove(1);
    EXPECT_FALSE(fs::exists(at / "1"));
    EXPECT_TRUE(markers_->put(2));
    markers_->remove(2);
    markers_.reset();
    EXPECT_FALSE(fs::exists(at));
}

TEST_F(MarkerDirTest, ADirectorySomebodyRemovedIsNotMadeAgain) {
    markers_.emplace(tmp());
    const fs::path at = markers_->path();
    fs::remove(at);
    EXPECT_FALSE(markers_->put(1));
    EXPECT_FALSE(fs::exists(at));
    markers_.reset();
}

TEST_F(MarkerDirTest, ASymlinkInItsPlaceIsNotFollowed) {
    markers_.emplace(tmp());
    const fs::path at = markers_->path();
    fs::remove(at);
    fs::create_directory_symlink(precious(), at);
    EXPECT_FALSE(markers_->put(1));
    EXPECT_FALSE(markers_->put(2));
    markers_->remove(1);
    markers_.reset();
    expect_precious_untouched();
    EXPECT_TRUE(fs::is_symlink(at)) << "not ours to remove";
}

TEST_F(MarkerDirTest, AnotherDirectoryInItsPlaceIsLeftAlone) {
    markers_.emplace(tmp());
    const fs::path at = markers_->path();
    fs::remove(at);
    fs::rename(precious(), at);
    EXPECT_FALSE(markers_->put(2));
    markers_->remove(1);
    markers_.reset();
    ASSERT_TRUE(fs::exists(at));
    fs::rename(at, precious());
    expect_precious_untouched();
}

TEST_F(MarkerDirTest, AMarkerNameThatExistsIsNotWrittenThrough) {
    markers_.emplace(tmp());
    fs::create_symlink(precious() / "1", fs::path(markers_->path()) / "7");
    fs::create_symlink(precious() / "new", fs::path(markers_->path()) / "8");
    EXPECT_FALSE(markers_->put(7));
    EXPECT_FALSE(markers_->put(8)) << "nor is a dangling link followed";
    EXPECT_TRUE(markers_->put(9));
    expect_precious_untouched();
}

TEST_F(MarkerDirTest, WithoutATemporaryDirectoryItSaysWhatToCheck) {
    EXPECT_THROW(markers_.emplace(tmp() / "absent"), core::IoError);
}

// TMPDIR may be inside the checkout: what is beside the directory is the workspace's.
TEST_F(MarkerDirTest, OnlyWhatIsBeneathItIsItsOwn) {
    markers_.emplace(tmp());
    const std::string& at = markers_->path();
    EXPECT_TRUE(markers_->holds(at));
    EXPECT_TRUE(markers_->holds(at + "/12"));
    for (const std::string& beside : {at + ".ts", at + "12", at + "12/7", tmp().string()}) {
        EXPECT_FALSE(markers_->holds(beside)) << beside;
        EXPECT_EQ(markers_->number(beside), 0U) << beside;
    }
    EXPECT_EQ(markers_->number(at + "/12"), 12U);
    for (const std::string name : {"", "/", "/12.ts", "/x12", "/12/7", "/-1"}) {
        EXPECT_EQ(markers_->number(at + name), 0U) << name;
    }
}

TEST_F(MarkerDirTest, OthersMayWriteBesideItOnlyWhereTheyCannotReplaceIt) {
    using fs::perms;
    for (const perms others : {perms::group_write, perms::others_write}) {
        fs::permissions(tmp(), perms::owner_all | others);
        EXPECT_THROW(markers_.emplace(tmp()), core::IoError);
        fs::permissions(tmp(), perms::owner_all | others | perms::sticky_bit); // as /tmp
        EXPECT_NO_THROW(markers_.emplace(tmp()));
    }
}

TEST_F(MarkerDirTest, NoDirectoryOnTheWayMayBeOpenToOthers) {
    const fs::path open = tmp() / "open";
    fs::create_directories(open / "mine");
    fs::permissions(open / "mine", fs::perms::owner_all);
    fs::permissions(open, fs::perms::owner_all | fs::perms::others_write);
    EXPECT_THROW(markers_.emplace(open / "mine"), core::IoError) << "its parent is not";
    fs::permissions(open, fs::perms::owner_all | fs::perms::others_write | fs::perms::sticky_bit);
    EXPECT_NO_THROW(markers_.emplace(open / "mine"));
}

// A checkout is still served where nothing can be written: without markers.
TEST_F(MarkerDirTest, AWatcherDoesWithoutWhereNoneCanBeMade) {
    EXPECT_EQ(watch::marker_dir_in(tmp() / "absent"), nullptr);
    std::ofstream(tmp() / "file") << "not a directory";
    EXPECT_EQ(watch::marker_dir_in(tmp() / "file"), nullptr);
    const auto markers = watch::marker_dir_in(tmp());
    ASSERT_NE(markers, nullptr);
    EXPECT_TRUE(markers->put(1));
    markers->remove(1);
}

} // namespace
} // namespace ulsp::test
