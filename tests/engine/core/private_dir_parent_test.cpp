// Which directories a PrivateDir may stage under, and how ulsp creates its own.
#if !defined(_WIN32)
#include "core/private_dir_parent.hpp"
#include "engine/core/error.hpp"
#include "engine/core/private_dir.hpp"
#include "temp_dir.hpp"
#include "umask.hpp"

#include <gtest/gtest.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cstdint>
#include <filesystem>
#include <string>
#if defined(__linux__)
#include <sys/xattr.h>
#endif

namespace {

namespace fs = std::filesystem;
using ulsp::core::IoError;
using ulsp::core::detail::AccountFiles;

constexpr mode_t home_modes[] = {0700, 0750, 0755};

unsigned mode_of(const fs::path& path) {
    struct stat info {};

    EXPECT_EQ(::lstat(path.c_str(), &info), 0) << path;
    return info.st_mode & 07777U;
}

class EnginePrivateDirParent : public ulsp::test::UmaskTest {
protected:
    /// Directly under the sticky /tmp and open to everybody, as a home in /home is.
    void SetUp() override {
        ASSERT_EQ(::chmod(root_.path().c_str(), 0755), 0);

        struct stat info {};

        ASSERT_EQ(::lstat(root_.path().c_str(), &info), 0);
        uid_ = std::to_string(info.st_uid);
        gid_ = std::to_string(info.st_gid);
        me_ = "me:x:" + uid_ + ":" + gid_ + "::/:/bin/sh\n";
        mine_ = "mine:x:" + gid_ + ":\n";
    }

    fs::path directory(const fs::path& name, mode_t mode) const {
        const auto path = root_.path() / name;
        fs::create_directories(path);
        EXPECT_EQ(::chmod(path.c_str(), mode), 0);
        return path;
    }

    /// Nothing of the machine's own: no nsswitch.conf, sssd or userdb.
    AccountFiles accounts(const std::string& passwd, const std::string& group) const {
        return {root_.write("passwd", passwd),
                root_.write("group", group),
                root_.path() / "nsswitch.conf",
                root_.path() / "sss",
                {root_.path() / "userdb"}};
    }

    /// What refuses `path` given these account files, or "" when it is accepted.
    std::string refusal(const fs::path& path, const std::string& passwd,
                        const std::string& group) const {
        return refusal(path, accounts(passwd, group));
    }

    static std::string refusal(const fs::path& path, const AccountFiles& files) {
        try {
            ulsp::core::detail::require_stable_parent(path, files);
        } catch (const IoError& error) {
            return error.what();
        }
        return "";
    }

    ulsp::test::TempDir root_{fs::canonical("/tmp")};
    std::string uid_;
    std::string gid_;
    std::string me_;   // this user's line in passwd
    std::string mine_; // its private group's line in group
};

INSTANTIATE_TEST_SUITE_P(Umask, EnginePrivateDirParent, ulsp::test::umasks());

TEST_P(EnginePrivateDirParent, AcceptsWhatTheUmaskMakesInAnyHomeOfAPrivateGroup) {
    for (const mode_t mode : home_modes) {
        const auto home = directory("home" + std::to_string(mode), mode);
        fs::create_directories(home / ".local" / "share");
        EXPECT_EQ(refusal(home / ".local" / "share", me_, mine_), "");
    }
}

TEST_P(EnginePrivateDirParent, RefusesWhatTheUmaskOpensToASharedGroupEvenInAClosedHome) {
    for (const mode_t mode : home_modes) {
        const auto home = directory("home" + std::to_string(mode), mode);
        fs::create_directories(home / ".local");
        const bool writable = (mode_of(home / ".local") & S_IWGRP) != 0;
        const auto refused = refusal(home / ".local", me_, "mine:x:" + gid_ + ":friend\n");
        EXPECT_EQ(refused.empty(), !writable) << refused;
    }
}

TEST_P(EnginePrivateDirParent, AGroupIsPrivateOnlyWhenTheAccountFilesShowIt) {
    const auto config = directory("config", 0775);
    const std::string system = "# system\n\nsystem:x:" + uid_ + "9:" + gid_ + "9::/:/bin/sh\n";
    const std::string alias = "alias:x:" + uid_ + ":" + gid_ + "::/:/bin/sh\n";
    EXPECT_EQ(refusal(config, system + me_, mine_), "");
    EXPECT_EQ(refusal(config, me_, "mine:x:" + gid_ + ":me\n"), "");
    EXPECT_EQ(refusal(config, me_ + alias, "mine:x:" + gid_ + ":alias,me\n"), "");

    const struct {
        const char* why;
        std::string passwd;
        std::string group;
    } shared[] = {
        {"another member", me_, "mine:x:" + gid_ + ":me,friend\n"},
        {"another name of the group has a member", me_, mine_ + "too:x:" + gid_ + ":friend\n"},
        {"another account's primary group",
         me_ + "friend:x:" + uid_ + "9:" + gid_ + "::/:/bin/sh\n", mine_},
        {"not the user's primary group", "me:x:" + uid_ + ":" + gid_ + "9::/:/bin/sh\n", mine_},
        {"the user is not a local account", system, mine_},
        {"the group is not a local one", me_, "other:x:" + gid_ + "9:\n"},
        {"NIS adds accounts", me_ + "+::::::\n", mine_},
        {"NIS adds groups", me_, mine_ + "+:::\n"},
        {"a line without a primary group", me_ + "friend:x:77\n", mine_},
        {"empty files", "", ""},
    };

    for (const auto& [why, passwd, group] : shared) {
        EXPECT_NE(refusal(config, passwd, group), "") << why;
    }
    for (const auto missing : {&AccountFiles::passwd, &AccountFiles::group}) {
        auto files = accounts(me_, mine_);
        files.*missing = root_.path() / "absent";
        EXPECT_NE(refusal(config, files), "");
    }
}

TEST_P(EnginePrivateDirParent, AGroupIsNotPrivateWhenAccountsMayLiveElsewhere) {
    const auto config = directory("config", 0775);
    auto files = accounts(me_, mine_);

    const struct {
        const char* text;
        bool local;
        bool local_with_sssd;
    } cases[] = {
        {"passwd: files systemd\ngroup: files [SUCCESS=merge] systemd\n", true, true},
        {"# passwd: ldap\n\n passwd:\tcompat # ldap\nhosts: files dns\n", true, true},
        {"passwd: files sss\ngroup: files\n", true, false},
        {"passwd: files\ngroup: files\ninitgroups: files [NOTFOUND=return] sss\n", true, false},
        {"passwd: files ldap\n", false, false},
        {"passwd: files\ngroup: winbind files\n", false, false},
        {"passwd: files\ngroup: files\ninitgroups: ldap\n", false, false},
        {"passwd: compat\npasswd_compat: ldap\n", false, false},
        {"passwd:ldap\n", false, false},
    };

    for (const auto& [text, local, local_with_sssd] : cases) {
        files.nsswitch = root_.write("nsswitch.conf", text);
        fs::remove(files.sss_socket);
        EXPECT_EQ(refusal(config, files).empty(), local) << text;
        files.sss_socket = root_.write("sss", "");
        EXPECT_EQ(refusal(config, files).empty(), local_with_sssd) << text;
    }
    files.nsswitch = root_.path(); // exists, and cannot be read
    EXPECT_NE(refusal(config, files).find("chmod g-w "), std::string::npos);
}

TEST_P(EnginePrivateDirParent, SystemdCountsOnlyWhereItHasRecords) {
    const auto config = directory("config", 0775);
    auto files = accounts(me_, mine_);
    files.nsswitch = root_.write("nsswitch.conf", "passwd: files systemd\ngroup: files systemd\n");
    EXPECT_EQ(refusal(config, files), "");
    const auto userdb = directory("userdb", 0755);
    files.userdb = {root_.path() / "absent", userdb};
    root_.write("userdb/local.public", ""); // homed's key, not an account
    EXPECT_EQ(refusal(config, files), "");
    for (const char* record :
         {"friend.user", "mine.group", "friend:mine.membership", "friend.identity"}) {
        const auto file = root_.write(std::string("userdb/") + record, "{}");
        EXPECT_NE(refusal(config, files).find("chmod g-w "), std::string::npos) << record;
        fs::remove(file);
    }
    EXPECT_EQ(refusal(config, files), "");
    files.userdb = {root_.write("not-a-directory", "")}; // cannot be listed
    EXPECT_NE(refusal(config, files), "");
    files.nsswitch = root_.write("nsswitch.conf", "passwd: files\ngroup: files\n");
    EXPECT_EQ(refusal(config, files), "") << "userdb is not asked";
}

TEST_P(EnginePrivateDirParent, TheRefusalNamesTheDirectoryItsModeAndTheCommand) {
    const auto config = directory("my config", 0775);
    const auto refused = refusal(config, me_, "mine:x:" + gid_ + ":friend\n");
    EXPECT_NE(refused.find("unsafe staging parent " + config.string() + " (mode 0775)"),
              std::string::npos)
        << refused;
    EXPECT_NE(refused.find("run `chmod g-w '" + config.string() + "'`"), std::string::npos)
        << refused;
    ASSERT_EQ(::chmod(config.c_str(), 0755), 0);
    EXPECT_EQ(refusal(config, me_, "mine:x:" + gid_ + ":friend\n"), "");
}

TEST_P(EnginePrivateDirParent, OtherWritableNeedsTheStickyBit) {
    const auto open = directory("open", 0777);
    EXPECT_NE(refusal(open, me_, mine_).find("chmod o-w "), std::string::npos);
    EXPECT_NE(refusal(open, me_, "").find("chmod go-w "), std::string::npos);
    EXPECT_NE(refusal(directory("open/below", 0700), me_, mine_), "");
    EXPECT_NE(refusal(directory("write-only", 0702), me_, mine_), "");
    EXPECT_EQ(refusal(directory("sticky", 01777), me_, mine_), "");
    EXPECT_EQ(refusal(directory("sticky", 01775), me_, ""), "");
    // Another account may be inside since before the directory above was closed.
    directory("closed", 0700);
    EXPECT_NE(refusal(directory("closed/open", 0777), me_, mine_).find("chmod o-w "),
              std::string::npos);
}

TEST_P(EnginePrivateDirParent, RootMayOwnADirectoryAndNoOtherAccountMay) {
    EXPECT_EQ(refusal(fs::canonical("/usr"), me_, mine_), "");
    const auto theirs = directory("closed/theirs", 0700);
    directory("closed", 0700);
    if (::chown(theirs.c_str(), 1, static_cast<gid_t>(-1)) != 0) {
        GTEST_SKIP() << "only root can give a directory away";
    }
    // Another account's directory below a closed one: a container's volume.
    EXPECT_NE(refusal(theirs, me_, mine_).find("belongs to uid 1"), std::string::npos);
}

#if defined(__linux__)
TEST_P(EnginePrivateDirParent, AnAclMakesTheGroupBitsSpeakForOthers) {
    const auto config = directory("config", 0775);

    struct Entry {
        std::uint16_t tag;
        std::uint16_t permissions;
        std::uint32_t id;
    };

    constexpr std::uint32_t none = 0xffffffff;

    const struct {
        std::uint32_t version = 2;
        // owner rwx, uid 1 rwx, group r-x, mask rwx, other r-x
        Entry entries[5] = {{1, 7, none}, {2, 7, 1}, {4, 5, none}, {16, 7, none}, {32, 5, none}};
    } acl;

    if (::setxattr(config.c_str(), "system.posix_acl_access", &acl, sizeof(acl), 0) != 0) {
        GTEST_SKIP() << "no access control lists in /tmp";
    }
    EXPECT_NE(refusal(config, me_, mine_).find("chmod g-w "), std::string::npos);
    ASSERT_EQ(::chmod(config.c_str(), 0755), 0);
    EXPECT_EQ(refusal(config, me_, mine_), "");
}
#endif

TEST_P(EnginePrivateDirParent, UlspsOwnDirectoriesAreOwnerOnlyAndExistingOnesKeepTheirMode) {
    const auto state = directory("state", 0755);
    ASSERT_FALSE(ulsp::core::create_private_directories(state / "ulsp" / "install"));
    EXPECT_EQ(mode_of(state), 0755U);
    EXPECT_EQ(mode_of(state / "ulsp"), 0700U);
    EXPECT_EQ(mode_of(state / "ulsp" / "install"), 0700U);
    const auto loose = directory("state/loose", 0775);
    ASSERT_FALSE(ulsp::core::create_private_directories(loose));
    EXPECT_EQ(mode_of(loose), 0775U);
    {
        const ulsp::test::UmaskScope nothing(0777);
        ASSERT_FALSE(ulsp::core::create_private_directories(state / "masked" / "below"));
    }
    EXPECT_EQ(mode_of(state / "masked"), 0700U);
    EXPECT_EQ(mode_of(state / "masked" / "below"), 0700U);
    root_.write("state/file", "");
    EXPECT_TRUE(ulsp::core::create_private_directories(state / "file"));
    EXPECT_TRUE(ulsp::core::create_private_directories(state / "file" / "below"));
}

} // namespace
#endif
