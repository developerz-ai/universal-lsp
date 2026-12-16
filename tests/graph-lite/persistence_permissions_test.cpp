// Destination-directory permission policy for POSIX saves, under the umask
// most Linux distributions ship (0002, user-private groups): a directory the
// caller creates is group-writable by the caller's own primary group, and a
// save into it must succeed.
#include "graph-lite.h"

#include "model_test_support.h"

#include <gtest/gtest.h>
#include <sys/stat.h>
#include <unistd.h>

#ifdef __APPLE__
#include "persistence_acl_mac.hpp"

#include <fcntl.h>
#include <membership.h>
#include <sys/acl.h>
#endif

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
// Sets a umask for one scope and restores the previous one.
class ScopedUmask {
public:
    explicit ScopedUmask(mode_t mask) : previous_(::umask(mask)) {}

    ~ScopedUmask() { ::umask(previous_); }

    ScopedUmask(const ScopedUmask&) = delete;
    ScopedUmask& operator=(const ScopedUmask&) = delete;

private:
    mode_t previous_;
};

struct TempDirectory {
    TempDirectory() {
        std::string pattern = (std::filesystem::temp_directory_path() / "gl_perm_XXXXXX").string();
        if (!::mkdtemp(pattern.data()))
            throw std::runtime_error("cannot create temp directory");
        path = pattern;
    }

    ~TempDirectory() { std::filesystem::remove_all(path); }

    TempDirectory(const TempDirectory&) = delete;
    TempDirectory& operator=(const TempDirectory&) = delete;

    std::string path;
};

GraphPtr one_node() {
    GraphPtr graph = make_graph();
    add_node(graph.get(), 7);
    return graph;
}

// A directory created the ordinary way, so its mode comes from the umask.
std::string make_child(const TempDirectory& root) {
    const std::string child = root.path + "/dir";
    if (::mkdir(child.c_str(), 0777) != 0)
        throw std::runtime_error("mkdir failed");
    return child;
}

mode_t mode_of(const std::string& path) {
    struct stat info {};

    if (::stat(path.c_str(), &info) != 0)
        throw std::runtime_error("stat failed");
    return info.st_mode & 07777;
}

#ifdef __APPLE__
// The extended ACL of `path` as text, "" when it has none.
std::string acl_of(const std::string& path) {
    const acl_t acl = ::acl_get_file(path.c_str(), ACL_TYPE_EXTENDED);
    if (acl == nullptr)
        return "";
    char* const text = ::acl_to_text(acl, nullptr);
    std::string copy = text == nullptr ? "" : text;
    ::acl_free(text);
    ::acl_free(acl);
    return copy;
}

// Gives `path` an extended ACL that lets the caller's group read it.
bool let_the_group_read(const std::string& path) {
    uuid_t group{};
    acl_t acl = ::acl_init(1);
    if (acl == nullptr)
        return false;
    acl_entry_t entry{};
    acl_permset_t permissions{};
    const bool set =
        ::mbr_gid_to_uuid(::getegid(), group) == 0 && ::acl_create_entry(&acl, &entry) == 0 &&
        ::acl_set_tag_type(entry, ACL_EXTENDED_ALLOW) == 0 &&
        ::acl_set_qualifier(entry, group) == 0 && ::acl_get_permset(entry, &permissions) == 0 &&
        ::acl_add_perm(permissions, ACL_READ_DATA) == 0 &&
        ::acl_set_file(path.c_str(), ACL_TYPE_EXTENDED, acl) == 0;
    ::acl_free(acl);
    return set;
}

// Works in `path` for one scope.
class ScopedWorkingDirectory {
public:
    explicit ScopedWorkingDirectory(const std::string& path)
        : previous_(std::filesystem::current_path()) {
        std::filesystem::current_path(path);
    }

    ~ScopedWorkingDirectory() { std::filesystem::current_path(previous_); }

    ScopedWorkingDirectory(const ScopedWorkingDirectory&) = delete;
    ScopedWorkingDirectory& operator=(const ScopedWorkingDirectory&) = delete;

private:
    std::filesystem::path previous_;
};
#endif
} // namespace

#ifndef __APPLE__
// Not on macOS, whose accounts usually share the primary group `staff`: there the
// same directory is open to them all (next test).
TEST(GraphLitePermissions, SavesIntoDirectoryCreatedUnderUmask0002) {
    const ScopedUmask mask(0002);
    TempDirectory root;
    const std::string directory = make_child(root);
    ASSERT_EQ(mode_of(directory), 0775u);
    const std::string path = directory + "/snapshot.bin";
    GraphPtr graph = one_node();
    ASSERT_EQ(graph_lite_save(graph.get(), path.c_str(), nullptr), GRAPH_LITE_OK);
    // The snapshot itself stays owner-only whatever the umask allows.
    EXPECT_EQ(mode_of(path), 0600u);
    // Replacement in the same directory works too.
    add_node(graph.get(), 8);
    ASSERT_EQ(graph_lite_save(graph.get(), path.c_str(), nullptr), GRAPH_LITE_OK);
    graph_lite_graph* loaded = nullptr;
    ASSERT_EQ(graph_lite_load(path.c_str(), &loaded, nullptr), GRAPH_LITE_OK);
    EXPECT_EQ(graph_lite_node_count(loaded), 2u);
    graph_lite_graph_destroy(loaded);
}
#else
TEST(GraphLitePermissions, RefusesDirectoryWritableByTheSharedPrimaryGroup) {
    constexpr gid_t staff = 20;
    if (::getegid() != staff)
        GTEST_SKIP() << "the caller's primary group is not the one accounts usually share";
    const ScopedUmask mask(0002);
    TempDirectory root;
    const std::string directory = make_child(root);
    ASSERT_EQ(::chown(directory.c_str(), static_cast<uid_t>(-1), staff), 0);
    ASSERT_EQ(mode_of(directory), 0775u);
    const std::string path = directory + "/snapshot.bin";
    GraphPtr graph = one_node();
    EXPECT_EQ(graph_lite_save(graph.get(), path.c_str(), nullptr), GRAPH_LITE_ERR_IO);
    EXPECT_TRUE(std::filesystem::is_empty(directory));
    // Closed to the group, it takes the save and its replacement.
    ASSERT_EQ(::chmod(directory.c_str(), 0755), 0);
    ASSERT_EQ(graph_lite_save(graph.get(), path.c_str(), nullptr), GRAPH_LITE_OK);
    EXPECT_EQ(mode_of(path), 0600u);
    ASSERT_EQ(graph_lite_save(graph.get(), path.c_str(), nullptr), GRAPH_LITE_OK);
}

// The mode says owner-only and the list says otherwise; a replacement would
// drop the list. An unreadable file is asked about like any other.
TEST(GraphLitePermissions, RefusesToReplaceAFileWithAnExtendedAcl) {
    TempDirectory root;
    const std::string path = root.path + "/snapshot.bin";
    GraphPtr graph = one_node();
    ASSERT_EQ(graph_lite_save(graph.get(), path.c_str(), nullptr), GRAPH_LITE_OK);
    ASSERT_EQ(graph_lite_save(graph.get(), path.c_str(), nullptr), GRAPH_LITE_OK); // no list yet
    ASSERT_TRUE(let_the_group_read(path));
    const std::string list = acl_of(path);
    ASSERT_NE(list, "");

    struct stat before {};

    ASSERT_EQ(::stat(path.c_str(), &before), 0);
    for (const mode_t mode : {mode_t{0600}, mode_t{0000}}) {
        ASSERT_EQ(::chmod(path.c_str(), mode), 0);
        EXPECT_EQ(graph_lite_save(graph.get(), path.c_str(), nullptr), GRAPH_LITE_ERR_IO) << mode;

        struct stat after {};

        ASSERT_EQ(::stat(path.c_str(), &after), 0);
        EXPECT_EQ(after.st_ino, before.st_ino) << mode;
        EXPECT_EQ(after.st_mode & 07777, mode);
        EXPECT_EQ(acl_of(path), list) << mode;
    }
}

// The caller's path may be relative and another thread may change the working
// directory during a save: the directory that was opened is the one asked.
TEST(GraphLitePermissions, AsksTheOpenDirectoryForTheAclWhateverTheWorkingDirectory) {
    using graph_lite::internal::no_extended_acl_at;
    TempDirectory opened;
    TempDirectory elsewhere;
    for (const TempDirectory* directory : {&opened, &elsewhere})
        ASSERT_TRUE(std::ofstream(directory->path + "/snapshot.bin").is_open());
    const ScopedWorkingDirectory start(opened.path);
    const graph_lite::internal::Fd directory(::open(".", O_RDONLY | O_DIRECTORY | O_CLOEXEC));
    ASSERT_TRUE(directory);

    struct stat expected {};

    ASSERT_EQ(::stat("snapshot.bin", &expected), 0);
    ASSERT_TRUE(let_the_group_read(elsewhere.path + "/snapshot.bin"));
    const ScopedWorkingDirectory moved(elsewhere.path);
    EXPECT_EQ(no_extended_acl_at(directory.get(), "snapshot.bin", expected), 0);
    ASSERT_TRUE(let_the_group_read(opened.path + "/snapshot.bin"));
    EXPECT_EQ(no_extended_acl_at(directory.get(), "snapshot.bin", expected), EPERM);
}

// No list on either file: the refusal is for the file's identity alone.
TEST(GraphLitePermissions, RefusesAFileSwappedInAfterItWasChecked) {
    using graph_lite::internal::no_extended_acl_at;
    TempDirectory root;
    const std::string path = root.path + "/snapshot.bin";
    ASSERT_TRUE(std::ofstream(path).is_open());
    const graph_lite::internal::Fd directory(
        ::open(root.path.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC));
    ASSERT_TRUE(directory);

    struct stat expected {};

    ASSERT_EQ(::stat(path.c_str(), &expected), 0);
    ASSERT_EQ(no_extended_acl_at(directory.get(), "snapshot.bin", expected), 0);
    // Renamed, not removed: its inode number must not come back.
    ASSERT_EQ(::rename(path.c_str(), (root.path + "/aside").c_str()), 0);
    ASSERT_TRUE(std::ofstream(path).is_open());
    EXPECT_EQ(no_extended_acl_at(directory.get(), "snapshot.bin", expected), EPERM);
}
#endif

TEST(GraphLitePermissions, RefusesWorldWritableDirectory) {
    const ScopedUmask mask(0002);
    TempDirectory root;
    const std::string directory = make_child(root);
    ASSERT_EQ(::chmod(directory.c_str(), 0777), 0);
    GraphPtr graph = one_node();
    EXPECT_EQ(graph_lite_save(graph.get(), (directory + "/snapshot.bin").c_str(), nullptr),
              GRAPH_LITE_ERR_IO);
    EXPECT_TRUE(std::filesystem::is_empty(directory));
}

// Group write is tolerated only for the caller's own primary group — the
// user-private-group scheme umask 0002 assumes. A directory shared through
// another group lets its other members rename entries under a running save.
TEST(GraphLitePermissions, RefusesDirectoryWritableBySupplementaryGroup) {
    const gid_t primary = ::getegid();
    std::vector<gid_t> groups(static_cast<size_t>(::getgroups(0, nullptr)));
    groups.resize(static_cast<size_t>(::getgroups(static_cast<int>(groups.size()), groups.data())));
    gid_t other = primary;
    for (const gid_t group : groups)
        if (group != primary)
            other = group;
    if (other == primary)
        GTEST_SKIP() << "the caller belongs to no supplementary group";
    const ScopedUmask mask(0002);
    TempDirectory root;
    const std::string directory = make_child(root);
    ASSERT_EQ(::chown(directory.c_str(), static_cast<uid_t>(-1), other), 0);
    ASSERT_EQ(::chmod(directory.c_str(), 0775), 0);
    GraphPtr graph = one_node();
    EXPECT_EQ(graph_lite_save(graph.get(), (directory + "/snapshot.bin").c_str(), nullptr),
              GRAPH_LITE_ERR_IO);
}
