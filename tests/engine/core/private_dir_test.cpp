#include "engine/core/error.hpp"
#include "engine/core/private_dir.hpp"
#include "temp_dir.hpp"
#include "umask.hpp"

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

#if defined(__APPLE__)
#include "engine/core/handles.hpp"

#include <membership.h>
#include <sys/acl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <type_traits>
#endif

namespace {

namespace fs = std::filesystem;
using ulsp::core::IoError;
using ulsp::core::PrivateDir;
using ulsp::test::TempDir;

class EnginePrivateDir : public ulsp::test::StagingUmaskTest {};

INSTANTIATE_TEST_SUITE_P(Umask, EnginePrivateDir, ulsp::test::umasks());

std::string read(const fs::path& path) {
    std::ifstream file(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(file), {}};
}

TEST_P(EnginePrivateDir, PublishesInTheStagingParentWithoutReplacingExistingFiles) {
    const TempDir parent;
    const auto existing = parent.write("existing", "original");
    fs::path stage;
    {
        const PrivateDir staging(existing.parent_path(), "stage-");
        stage = staging.path();
        const auto staged = stage / "payload";
        std::ofstream(staged, std::ios::binary) << "sample";
        EXPECT_THROW(staging.publish_new("payload", "existing"), IoError);
        EXPECT_EQ(read(existing), "original");
        EXPECT_EQ(read(staged), "sample");
        staging.publish_new("payload", "published");
        EXPECT_EQ(read(existing.parent_path() / "published"), "sample");
    }
    EXPECT_FALSE(fs::exists(stage));
}

TEST_P(EnginePrivateDir, OwnershipIsOfTheDirectoryItself) {
    const ulsp::test::TempDir mine;
    EXPECT_TRUE(ulsp::core::owned_by_user(mine.path()));
    EXPECT_FALSE(ulsp::core::owned_by_user(mine.path() / "missing"));
#if !defined(_WIN32)
    EXPECT_EQ(ulsp::core::owned_by_user("/"), ::geteuid() == 0);
#endif
}

TEST_P(EnginePrivateDir, PublicationRequiresTwoBasenames) {
    const TempDir parent;
    const auto existing = parent.write("existing", "original");
    const PrivateDir staging(existing.parent_path(), "stage-");
    const auto staged = staging.path() / "payload";
    std::ofstream(staged, std::ios::binary) << "sample";
    EXPECT_THROW(staging.publish_new(staged, "published"), IoError);
    EXPECT_THROW(staging.publish_new("payload", existing), IoError);
    EXPECT_EQ(read(staged), "sample");
    EXPECT_EQ(read(existing), "original");
}

#if !defined(_WIN32)
TEST_P(EnginePrivateDir, ReportsWhenPublicationNoLongerMatchesTheRequestedPath) {
    for (const bool reused : {false, true}) {
        SCOPED_TRACE(reused);
        const TempDir sandbox;
        const auto parent = sandbox.path() / "output";
        ASSERT_TRUE(fs::create_directory(parent));
        const PrivateDir staging(parent, "stage-");
        std::ofstream(staging.path() / "payload", std::ios::binary) << "export";
        const auto moved = parent.parent_path() / "moved";
        fs::rename(parent, moved);
        if (reused) {
            ASSERT_TRUE(fs::create_directory(parent));
            sandbox.write("output/published", "other file");
        }

        EXPECT_THROW(staging.publish_new("payload", "published"), IoError);
        EXPECT_EQ(read(moved / "published"), "export");
        if (reused) {
            EXPECT_EQ(read(parent / "published"), "other file");
        } else {
            EXPECT_FALSE(fs::exists(parent / "published"));
        }
    }
}

TEST_P(EnginePrivateDir, ReportsWhenTheRequestedDirectoryLinkIsRetargeted) {
    const TempDir sandbox;
    const auto first = sandbox.path() / "first";
    ASSERT_TRUE(fs::create_directory(first));
    const auto second = sandbox.path() / "second";
    ASSERT_TRUE(fs::create_directory(second));
    const auto link = sandbox.path() / "output";
    fs::create_directory_symlink(first, link);
    const PrivateDir staging(link, "stage-");
    std::ofstream(staging.path() / "payload", std::ios::binary) << "export";
    fs::remove(link);
    fs::create_directory_symlink(second, link);

    EXPECT_THROW(staging.publish_new("payload", "published"), IoError);
    EXPECT_EQ(read(first / "published"), "export");
    EXPECT_FALSE(fs::exists(second / "published"));
}

TEST_P(EnginePrivateDir, PublishesThroughAnUnchangedDirectoryLink) {
    const TempDir sandbox;
    const auto target = sandbox.path() / "target";
    ASSERT_TRUE(fs::create_directory(target));
    const auto link = sandbox.path() / "output";
    fs::create_directory_symlink(target, link);
    const PrivateDir staging(link, "stage-");
    std::ofstream(staging.path() / "payload", std::ios::binary) << "export";
    staging.publish_new("payload", "published");
    EXPECT_EQ(read(link / "published"), "export");
}

TEST_P(EnginePrivateDir, ReplaceCreatesAnAbsentFileAndKeepsTheModeOfAnExistingOne) {
    const TempDir parent;
    const auto dest = parent.write("existing", "original");
    fs::permissions(dest, fs::perms::owner_read | fs::perms::owner_write);
    const PrivateDir staging(dest.parent_path(), "stage-");
    const auto staged = staging.path() / "payload";
    std::ofstream(staged, std::ios::binary) << "new";
    staging.replace("payload", "created");
    EXPECT_EQ(read(dest.parent_path() / "created"), "new");
    std::ofstream(staged, std::ios::binary) << "replacement";
    staging.replace("payload", "existing");
    EXPECT_EQ(read(dest), "replacement");
    EXPECT_EQ(fs::status(dest).permissions(), fs::perms::owner_read | fs::perms::owner_write);
}

// A retargeted link or a directory put in the parent's place must not redirect
// the replacement onto an unrelated file.
TEST_P(EnginePrivateDir, ReplaceNeverFollowsAParentThatChanged) {
    for (const bool link : {true, false}) {
        SCOPED_TRACE(link);
        const TempDir sandbox;
        const auto first = sandbox.path() / "first";
        const auto second = sandbox.path() / "second";
        ASSERT_TRUE(fs::create_directory(first));
        ASSERT_TRUE(fs::create_directory(second));
        sandbox.write("first/config", "ours");
        sandbox.write("second/config", "unrelated");
        const auto parent = link ? sandbox.path() / "link" : first;
        if (link) {
            fs::create_directory_symlink(first, parent);
        }
        const PrivateDir staging(parent, "stage-");
        std::ofstream(staging.path() / "payload", std::ios::binary) << "new";
        if (link) {
            fs::remove(parent);
            fs::create_directory_symlink(second, parent);
        } else {
            fs::rename(first, sandbox.path() / "moved");
            fs::rename(second, first);
        }

        EXPECT_THROW(staging.replace("payload", "config"), IoError);
        EXPECT_EQ(read(parent / "config"), "unrelated");
        EXPECT_EQ(read((link ? first : sandbox.path() / "moved") / "config"), "ours");
    }
}

TEST_P(EnginePrivateDir, StagingCanOnlyBeOpenedByItsOwner) {
    const TempDir parent;
    const auto existing = parent.write("existing", "");
    const PrivateDir staging(existing.parent_path(), "stage-");
    constexpr auto nonowner = fs::perms::group_all | fs::perms::others_all;
    EXPECT_EQ(fs::status(staging.path()).permissions() & nonowner, fs::perms::none);
#if defined(__APPLE__)
    auto acl = ::acl_get_link_np(staging.path().c_str(), ACL_TYPE_EXTENDED);
    EXPECT_EQ(acl, nullptr);
    if (acl != nullptr) {
        ::acl_free(acl);
    }
#endif
}
#endif

#if defined(__APPLE__)
/// Gives `path` one extended entry for this user.
void set_acl(const fs::path& path, acl_tag_t tag, acl_perm_t permission, bool inherited) {
    auto acl = ::acl_init(1);
    ASSERT_NE(acl, nullptr);
    acl_entry_t entry = nullptr;
    const int created = ::acl_create_entry(&acl, &entry);
    const ulsp::core::Handle<std::remove_pointer_t<acl_t>, ::acl_free> owned(acl);
    ASSERT_EQ(created, 0);
    uuid_t owner{};
    ASSERT_EQ(::mbr_uid_to_uuid(::geteuid(), owner), 0);
    ASSERT_EQ(::acl_set_tag_type(entry, tag), 0);
    ASSERT_EQ(::acl_set_qualifier(entry, owner), 0);
    acl_permset_t permissions = nullptr;
    ASSERT_EQ(::acl_get_permset(entry, &permissions), 0);
    ASSERT_EQ(::acl_add_perm(permissions, permission), 0);
    if (inherited) {
        acl_flagset_t flags = nullptr;
        ASSERT_EQ(::acl_get_flagset_np(entry, &flags), 0);
        ASSERT_EQ(::acl_add_flag_np(flags, ACL_ENTRY_DIRECTORY_INHERIT), 0);
    }
    ASSERT_EQ(::acl_set_file(path.c_str(), ACL_TYPE_EXTENDED, owned.get()), 0);
}

TEST_P(EnginePrivateDir, RefusesInheritedEntriesBeforeOpeningAnExportFile) {
    const TempDir parent;
    const auto path = parent.write("existing", "").parent_path();
    ASSERT_NO_FATAL_FAILURE(set_acl(path, ACL_EXTENDED_ALLOW, ACL_READ_ATTRIBUTES, true));

    EXPECT_THROW((PrivateDir{path, "stage-"}), IoError);
    for (const auto& child : fs::directory_iterator(path)) {
        EXPECT_EQ(child.path().filename(), "existing");
    }
}

TEST_P(EnginePrivateDir, RefusesAnAncestorWhoseAclLetsItsChildrenBeReplaced) {
    const TempDir sandbox;
    const auto ancestor = sandbox.path() / "ancestor";
    ASSERT_TRUE(fs::create_directory(ancestor));
    const auto parent = ancestor / "parent";
    ASSERT_TRUE(fs::create_directory(parent));
    ::chmod(ancestor.c_str(), S_IRWXU);
    ASSERT_NO_FATAL_FAILURE(set_acl(ancestor, ACL_EXTENDED_ALLOW, ACL_DELETE_CHILD, false));

    EXPECT_THROW((PrivateDir{ancestor, "stage-"}), IoError);
    EXPECT_THROW((PrivateDir{parent, "stage-"}), IoError);
}

// macOS puts `everyone deny delete` on home directories.
TEST_P(EnginePrivateDir, AcceptsAParentWhoseAclOnlyDenies) {
    const TempDir sandbox;
    const auto parent = sandbox.path() / "parent";
    ASSERT_TRUE(fs::create_directory(parent));
    ASSERT_NO_FATAL_FAILURE(set_acl(parent, ACL_EXTENDED_DENY, ACL_DELETE, false));
    EXPECT_NO_THROW((PrivateDir{parent, "stage-"}));
    // Let TempDir remove it.
    const ulsp::core::Handle<std::remove_pointer_t<acl_t>, ::acl_free> none(::acl_init(1));
    ASSERT_EQ(::acl_set_file(parent.c_str(), ACL_TYPE_EXTENDED, none.get()), 0);
}
#endif

} // namespace
