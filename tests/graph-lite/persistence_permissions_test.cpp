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
#include <sys/acl.h>
#endif

#include <cerrno>
#include <cstdlib>
#include <filesystem>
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
// The directory and published file must have no write-granting ACL: that is
// the state no_extended_acl has to classify as safe for the save to succeed.
void expect_no_extended_acl(const std::string& path) {
    const acl_t acl = ::acl_get_file(path.c_str(), ACL_TYPE_EXTENDED);
    if (acl != nullptr) {
        acl_entry_t entry = nullptr;
        EXPECT_NE(::acl_get_entry(acl, ACL_FIRST_ENTRY, &entry), 0)
            << path << ": an empty ACL grants nothing but hides regression coverage";
        ::acl_free(acl);
        return;
    }
    const int error = errno;
    EXPECT_TRUE(error == ENOENT || error == EINVAL || error == ENOTSUP)
        << path << ": unexpected ACL lookup error " << error;
}
#endif
} // namespace

TEST(GraphLitePermissions, SavesIntoDirectoryCreatedUnderUmask0002) {
    const ScopedUmask mask(0002);
    TempDirectory root;
    const std::string directory = make_child(root);
    ASSERT_EQ(mode_of(directory), 0775u);
#ifdef __APPLE__
    expect_no_extended_acl(directory);
#endif
    const std::string path = directory + "/snapshot.bin";
    GraphPtr graph = one_node();
    ASSERT_EQ(graph_lite_save(graph.get(), path.c_str(), nullptr), GRAPH_LITE_OK);
    // The snapshot itself stays owner-only whatever the umask allows.
    EXPECT_EQ(mode_of(path), 0600u);
#ifdef __APPLE__
    expect_no_extended_acl(path);
#endif
    // Replacement in the same directory works too.
    add_node(graph.get(), 8);
    ASSERT_EQ(graph_lite_save(graph.get(), path.c_str(), nullptr), GRAPH_LITE_OK);
    graph_lite_graph* loaded = nullptr;
    ASSERT_EQ(graph_lite_load(path.c_str(), &loaded, nullptr), GRAPH_LITE_OK);
    EXPECT_EQ(graph_lite_node_count(loaded), 2u);
    graph_lite_graph_destroy(loaded);
}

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
