// A machine that stops right after an edit has the old text or the new one, never an empty
// file: the new text is on the disk before it takes the name, and the name before the old text
// is let go. Seen by standing in for fsync, so Linux alone; the code is the same on macOS.
#include "edit_files.hpp"
#include "engine/edit/text_edit.hpp"

#include <gtest/gtest.h>

#if defined(__linux__)
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>

#include <algorithm>
#include <functional>
#include <string>
#include <vector>

namespace {

/// Called at each fsync of this process with its descriptor.
std::function<void(int)>& on_fsync() {
    static std::function<void(int)> hook;
    return hook;
}

} // namespace

// The one of the test wins over the C library's, for the engine's calls too.
extern "C" int fsync(int fd) {
    if (const auto& hook = on_fsync()) {
        hook(fd);
    }
    const auto result = static_cast<int>(::syscall(SYS_fsync, fd));
    EXPECT_EQ(result, 0) << "a descriptor that cannot be synced";
    return result;
}

namespace {

namespace fs = std::filesystem;
using ulsp::test::slurp;

/// What `fd` is, and what `watched` held when it was brought to the disk.
std::vector<std::string> synced(const fs::path& watched, const std::function<void()>& edit) {
    std::vector<std::string> out;
    on_fsync() = [&](int fd) {
        struct stat info {};

        ASSERT_EQ(::fstat(fd, &info), 0);
        const auto old_ones =
            std::ranges::count_if(fs::directory_iterator(watched.parent_path()), [](const auto& e) {
                return e.path().filename().string().starts_with(".ulsp-tmp-") &&
                       !fs::is_empty(e.path());
            });
        out.push_back(std::string(S_ISDIR(info.st_mode) ? "directory" : "file") + " while it is " +
                      slurp(watched) + ", " + std::to_string(old_ones) + " beside it");
    };
    edit();
    on_fsync() = {};
    return out;
}

TEST(EngineEditDurability, TheNewTextIsOnTheDiskBeforeTheOldOneGoes) {
    const ulsp::test::TempDir dir;
    const fs::path file = dir.write("a.py", "old");
    const std::vector<ulsp::edit::Replacement> edits{{file, "old", "new"}};
    const auto seen =
        synced(file, [&] { EXPECT_EQ(ulsp::edit::replace_files(edits).written, 1U); });
    const std::vector<std::string> expected{"file while it is old, 1 beside it",
                                            "directory while it is new, 1 beside it"};
    EXPECT_EQ(seen, expected);
    EXPECT_EQ(slurp(file), "new");
}

TEST(EngineEditDurability, AWriteOverWhateverIsThereIsSyncedToo) {
    const ulsp::test::TempDir dir;
    const fs::path file = dir.write("history", "old");
    const auto seen = synced(file, [&] { ulsp::edit::atomic_write(file, "new"); });
    const std::vector<std::string> expected{"file while it is old, 1 beside it",
                                            "directory while it is new, 0 beside it"};
    EXPECT_EQ(seen, expected);
}

} // namespace
#endif
