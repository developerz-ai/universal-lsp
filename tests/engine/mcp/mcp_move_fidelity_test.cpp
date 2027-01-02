#include "engine/core/error.hpp"
#include "engine/edit/move_files.hpp"
#include "moved_files.hpp"

#if defined(__linux__) || defined(__APPLE__)
#include <sys/xattr.h>

#include <cerrno>
#endif

namespace ulsp::test {
namespace {
namespace fs = std::filesystem;

class MoveFidelity : public FileMoves {};

TEST_F(MoveFidelity, StationaryHardLinkBlocksAllWrites) {
    const std::map<std::string, std::string> files{
        {"src/till.ts", "export {};\n"},
        {"main.ts", "import './src/till';\n"},
    };
    write_only(files);
    const auto user = repo() / "main.ts";
    const auto alias = repo() / "original.txt";
    fs::create_hard_link(user, alias);
    start();
    const auto result = move("src/till.ts", "lib/till.ts", R"(,"apply":true)");
    EXPECT_TRUE(result.text.starts_with("status: refused\n")) << result.text;
    expect_all(files, result.text);
    EXPECT_FALSE(fs::exists(repo() / "lib"));
    EXPECT_TRUE(fs::equivalent(user, alias));
    EXPECT_EQ(fs::hard_link_count(user), 2U);
    EXPECT_EQ(slurp(alias), files.at("main.ts"));
}

TEST_F(MoveFidelity, LateStationaryHardLinkRollsBack) {
    write_only({{"old.txt", "source\n"}, {"first.txt", "old\n"}, {"user.txt", "old\n"}});
    const auto old = repo() / "old.txt";
    const auto now = repo() / "new.txt";
    const auto user = repo() / "user.txt";
    const auto alias = repo() / "alias.txt";
    const edit::FileMove request{old, now, std::nullopt, std::nullopt};
    const std::vector<edit::Replacement> edits{{repo() / "first.txt", "old\n", "new\n"},
                                               {user, "old\n", "new\n"}};
    bool injected = false;
    const auto result = edit::move_files(repo(), {&request, 1}, edits, {}, [&](const auto& path) {
        if (path == user && !injected) {
            fs::create_hard_link(user, alias);
            injected = true;
        }
    });
    ASSERT_TRUE(injected);
    EXPECT_FALSE(result.moved);
    EXPECT_FALSE(result.blocked.empty());
    EXPECT_TRUE(result.left.empty());
    EXPECT_FALSE(fs::exists(now));
    EXPECT_EQ(slurp(old), "source\n");
    EXPECT_EQ(slurp(edits.front().path), "old\n");
    EXPECT_EQ(slurp(user), "old\n");
    EXPECT_EQ(slurp(alias), "old\n");
    EXPECT_TRUE(fs::equivalent(user, alias));
    EXPECT_EQ(fs::hard_link_count(user), 2U);
    EXPECT_EQ(std::distance(fs::directory_iterator(repo()), fs::directory_iterator{}), 4);
}

#if defined(__linux__) || defined(__APPLE__)
TEST_F(MoveFidelity, StationaryXattrBlocksAllWrites) {
    write_only({{"old.txt", "source\n"}, {"user.txt", "old\n"}});
    const auto old = repo() / "old.txt";
    const auto now = repo() / "new.txt";
    const auto user = repo() / "user.txt";
    constexpr auto attribute = "user.ulsp-fidelity";
#if defined(__APPLE__)
    const int set = ::setxattr(user.c_str(), attribute, "x", 1, 0, 0);
#else
    const int set = ::setxattr(user.c_str(), attribute, "x", 1, 0);
#endif
    if (set < 0 && (errno == ENOTSUP || errno == EOPNOTSUPP)) {
        GTEST_SKIP() << "extended attributes unavailable on the fixture filesystem";
    }
    ASSERT_EQ(set, 0);
    const edit::FileMove request{old, now, std::nullopt, std::nullopt};
    const edit::Replacement replacement{user, "old\n", "new\n"};
    const auto result = edit::move_files(repo(), {&request, 1}, {&replacement, 1});
    EXPECT_FALSE(result.moved);
    EXPECT_FALSE(result.blocked.empty());
    EXPECT_FALSE(fs::exists(now));
    EXPECT_EQ(slurp(old), "source\n");
    EXPECT_EQ(slurp(user), "old\n");
    char value = '\0';
#if defined(__APPLE__)
    EXPECT_EQ(::getxattr(user.c_str(), attribute, &value, 1, 0, 0), 1);
#else
    EXPECT_EQ(::getxattr(user.c_str(), attribute, &value, 1), 1);
#endif
    EXPECT_EQ(value, 'x');
}
#endif

TEST_F(MoveFidelity, CleanupFaultLeavesBothNamesUntilRetry) {
    write_only({{"old.txt", "one\n"}, {"independent.txt", "one\n"}});
    const auto old = repo() / "old.txt";
    const auto now = repo() / "new.txt";
    const edit::FileMove request{old, now, std::nullopt, std::nullopt};
    const auto blocked = edit::move_files(repo(), {&request, 1}, {}, {}, [&](const auto& path) {
        if (path == old) {
            throw core::IoError("move cleanup fixture", "injected sharing violation",
                                "release the handle");
        }
    });
    ASSERT_TRUE(blocked.moved);
    ASSERT_EQ(blocked.left.size(), 1U);
    EXPECT_EQ(blocked.left.front().path, old);
    ASSERT_TRUE(fs::equivalent(old, now));
    EXPECT_EQ(fs::hard_link_count(now), 2U);
    const auto done = edit::move_files(repo(), {&request, 1}, {});
    EXPECT_TRUE(done.moved);
    EXPECT_TRUE(done.left.empty());
    EXPECT_FALSE(fs::exists(old));
    EXPECT_EQ(fs::hard_link_count(now), 1U);
    EXPECT_EQ(slurp(now), "one\n");
    EXPECT_EQ(slurp(repo() / "independent.txt"), "one\n");
    EXPECT_FALSE(fs::equivalent(now, repo() / "independent.txt"));
    EXPECT_EQ(std::distance(fs::directory_iterator(repo()), fs::directory_iterator{}), 2);
}

} // namespace
} // namespace ulsp::test
