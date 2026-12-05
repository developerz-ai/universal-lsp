#include "graph-lite.h"

#include "model_test_support.h"

#include <dlfcn.h>
#include <gtest/gtest.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/wait.h>
#ifdef __linux__
#include <sys/xattr.h>
#endif
#include <unistd.h>

#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <string>
#include <vector>

#if defined(__has_feature)
#if __has_feature(address_sanitizer)
#define GRAPH_LITE_TEST_ASAN 1
#endif
#endif
#if defined(__SANITIZE_ADDRESS__) && !defined(GRAPH_LITE_TEST_ASAN)
#define GRAPH_LITE_TEST_ASAN 1
#endif

extern "C" void graph_lite_test_enable_interposition();

namespace {
struct TempFile {
    explicit TempFile(const char* name) {
        std::string pattern =
            (std::filesystem::temp_directory_path() / "gl_failure_XXXXXX").string();
        char* p = ::mkdtemp(pattern.data());
        if (!p)
            throw std::runtime_error("cannot create temp directory");
        directory = p;
        path = (std::filesystem::path(directory) / name).string();
    }

    ~TempFile() { std::filesystem::remove_all(directory); }

    std::string directory, path;
};

std::vector<unsigned char> read_file(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
}

void write_file(const std::string& path, const std::vector<unsigned char>& bytes) {
    std::ofstream f(path, std::ios::binary);
    f.write(reinterpret_cast<const char*>(bytes.data()),
            static_cast<std::streamsize>(bytes.size()));
}

GraphPtr populated() {
    auto g = make_graph();
    add_node(g.get(), 1);
    return g;
}
} // namespace

TEST(GraphLitePersistence, RejectsFifoWithoutBlocking) {
    TempFile file("fifo");
    ASSERT_EQ(::mkfifo(file.path.c_str(), 0600), 0);
    const pid_t child = ::fork();
    ASSERT_GE(child, 0);
    if (child == 0) {
        ::alarm(2);
        graph_lite_graph* raw = nullptr;
        ::_exit(graph_lite_load(file.path.c_str(), &raw, nullptr) == GRAPH_LITE_ERR_IO ? 0 : 1);
    }
    int status = 0;
    ASSERT_EQ(::waitpid(child, &status, 0), child);
    ASSERT_TRUE(WIFEXITED(status));
    EXPECT_EQ(WEXITSTATUS(status), 0);
}

TEST(GraphLitePersistence, RejectsReplacementInSharedDirectory) {
    TempFile file("snapshot");
    GraphPtr graph = populated();
    ASSERT_EQ(graph_lite_save(graph.get(), file.path.c_str(), nullptr), GRAPH_LITE_OK);
    const auto original = read_file(file.path);
    ASSERT_EQ(::chmod(file.directory.c_str(), 0777), 0);
    add_node(graph.get(), 2);
    EXPECT_EQ(graph_lite_save(graph.get(), file.path.c_str(), nullptr), GRAPH_LITE_ERR_IO);
    EXPECT_EQ(read_file(file.path), original);
}

TEST(GraphLitePersistence, CompetingCreatorsCannotOverwritePublishedSnapshot) {
    graph_lite_test_enable_interposition();
    TempFile file("snapshot");
    ASSERT_EQ(::chmod(file.directory.c_str(), 0777), 0);
    int gate[2], ready[2];
    ASSERT_EQ(::pipe(gate), 0);
    ASSERT_EQ(::pipe(ready), 0);
    pid_t children[2];
    for (int i = 0; i < 2; ++i) {
        children[i] = ::fork();
        ASSERT_GE(children[i], 0);
        if (children[i] == 0) {
            ::alarm(5);
            ::close(gate[1]);
            ::close(ready[0]);
            const std::string ready_fd = std::to_string(ready[1]);
            const std::string gate_fd = std::to_string(gate[0]);
            ::setenv("GRAPH_LITE_TEST_BARRIER_READY", ready_fd.c_str(), 1);
            ::setenv("GRAPH_LITE_TEST_BARRIER_RELEASE", gate_fd.c_str(), 1);
            GraphPtr graph = make_graph();
            add_node(graph.get(), static_cast<unsigned>(i + 1));
            const auto result = graph_lite_save(graph.get(), file.path.c_str(), nullptr);
            ::_exit(result == GRAPH_LITE_OK ? 0 : result == GRAPH_LITE_ERR_IO ? 1 : 2);
        }
    }
    ::close(gate[0]);
    ::close(ready[1]);
    char token;
    ASSERT_EQ(::read(ready[0], &token, 1), 1);
    ASSERT_EQ(::read(ready[0], &token, 1), 1);
    ::close(ready[0]);
    ASSERT_EQ(::write(gate[1], "xx", 2), 2);
    ::close(gate[1]);
    int wins = 0;
    int winner = -1;
    for (int i = 0; i < 2; ++i) {
        int status = 0;
        ASSERT_EQ(::waitpid(children[i], &status, 0), children[i]);
        ASSERT_TRUE(WIFEXITED(status));
        ASSERT_LE(WEXITSTATUS(status), 1);
        wins += WEXITSTATUS(status) == 0;
        if (WEXITSTATUS(status) == 0)
            winner = i;
    }
    EXPECT_EQ(wins, 1);
    graph_lite_graph* raw = nullptr;
    ASSERT_EQ(graph_lite_load(file.path.c_str(), &raw, nullptr), GRAPH_LITE_OK);
    GraphPtr loaded(raw);
    graph_lite_tag tag = 0;
    ASSERT_EQ(graph_lite_node_tag(loaded.get(), 1, &tag), GRAPH_LITE_OK);
    EXPECT_EQ(tag, static_cast<graph_lite_tag>(winner + 1));
}

#ifdef __linux__
TEST(GraphLitePersistence, RejectsReplacementWithNamedUserWriteAcl) {
    TempFile file("snapshot");
    GraphPtr graph = populated();
    ASSERT_EQ(graph_lite_save(graph.get(), file.path.c_str(), nullptr), GRAPH_LITE_OK);
    const auto original = read_file(file.path);
    unsigned char acl[] = {2, 0,   0,   0,   1,   0,   7,  0, 255, 255, 255, 255, 2,   0,  3,
                           0, 254, 255, 255, 255, 4,   0,  0, 0,   255, 255, 255, 255, 16, 0,
                           3, 0,   255, 255, 255, 255, 32, 0, 0,   0,   255, 255, 255, 255};
    ASSERT_EQ(::setxattr(file.directory.c_str(), "system.posix_acl_access", acl, sizeof(acl), 0),
              0);
    add_node(graph.get(), 2);
    EXPECT_EQ(graph_lite_save(graph.get(), file.path.c_str(), nullptr), GRAPH_LITE_ERR_IO);
    EXPECT_EQ(read_file(file.path), original);
}
#endif

TEST(GraphLitePersistence, RejectsSparseTailBeforeAllocation) {
    TempFile file("sparse");
    GraphPtr graph = populated();
    ASSERT_EQ(graph_lite_save(graph.get(), file.path.c_str(), nullptr), GRAPH_LITE_OK);
    std::filesystem::resize_file(file.path, uint64_t{1} << 40);
    graph_lite_graph* raw = nullptr;
    uint64_t offset = 0;
    EXPECT_EQ(graph_lite_load(file.path.c_str(), &raw, &offset), GRAPH_LITE_ERR_CORRUPT);
    EXPECT_EQ(raw, nullptr);
    EXPECT_EQ(offset, 16u);
}

TEST(GraphLitePersistence, RejectsNoncanonicalBoolean) {
    TempFile file("bad-bool.bin");
    GraphPtr graph = make_graph();
    const auto node = add_node(graph.get(), 1);
    ASSERT_EQ(graph_lite_set_bool(graph.get(), GRAPH_LITE_NODE, node, "key", 1), GRAPH_LITE_OK);
    ASSERT_EQ(graph_lite_save(graph.get(), file.path.c_str(), nullptr), GRAPH_LITE_OK);
    auto bytes = read_file(file.path);
    const size_t record = 64 + 16;
    bytes.at(record + 18) = 2;
    const auto put_hash = [&](size_t offset, size_t from, size_t to) {
        uint64_t hash = 14695981039346656037ULL;
        for (size_t i = from; i < to; ++i)
            hash = (hash ^ bytes[i]) * 1099511628211ULL;
        for (unsigned i = 0; i < 8; ++i)
            bytes.at(offset + i) = static_cast<unsigned char>(hash >> (8 * i));
    };
    put_hash(bytes.size() - 24, record, record + 26);
    put_hash(bytes.size() - 8, 0, bytes.size() - 8);
    write_file(file.path, bytes);
    graph_lite_graph* raw = nullptr;
    uint64_t offset = 0;
    EXPECT_EQ(graph_lite_load(file.path.c_str(), &raw, &offset), GRAPH_LITE_ERR_CORRUPT);
    EXPECT_EQ(raw, nullptr);
    EXPECT_EQ(offset, record + 18);
}

TEST(GraphLitePersistence, IntegrityLocatesMutationsBeforeStructuralChecks) {
    TempFile file("integrity.bin");
    GraphPtr graph = make_graph();
    auto a = add_node(graph.get(), 1);
    auto b = add_node(graph.get(), 2);
    graph_lite_id edge = 0;
    ASSERT_EQ(graph_lite_add_edge(graph.get(), a, b, 3, &edge), GRAPH_LITE_OK);
    ASSERT_EQ(graph_lite_set_int(graph.get(), GRAPH_LITE_NODE, a, "key", 42), GRAPH_LITE_OK);
    ASSERT_EQ(graph_lite_save(graph.get(), file.path.c_str(), nullptr), GRAPH_LITE_OK);
    const auto original = read_file(file.path);
    for (size_t offset :
         {size_t{72}, size_t{80}, size_t{120}, size_t{146}, size_t{154}, size_t{157}}) {
        SCOPED_TRACE(offset);
        auto damaged = original;
        damaged[offset] ^= 3;
        write_file(file.path, damaged);
        graph_lite_graph* raw = nullptr;
        uint64_t error_offset = 0;
        EXPECT_EQ(graph_lite_load(file.path.c_str(), &raw, &error_offset), GRAPH_LITE_ERR_CORRUPT);
        EXPECT_EQ(raw, nullptr);
        EXPECT_EQ(error_offset, offset);
    }
}

#if !defined(GRAPH_LITE_TEST_ASAN)
TEST(GraphLitePersistence, LargeCorruptStringReportsOffsetUnderMemoryLimit) {
    TempFile file("large-corrupt.bin");
    {
        GraphPtr graph = make_graph();
        const auto node = add_node(graph.get(), 1);
        const std::string value(16 * 1024 * 1024, 'x');
        ASSERT_EQ(graph_lite_set_string(graph.get(), GRAPH_LITE_NODE, node, "key", value.c_str()),
                  GRAPH_LITE_OK);
        ASSERT_EQ(graph_lite_save(graph.get(), file.path.c_str(), nullptr), GRAPH_LITE_OK);
    }
    const auto damaged = std::filesystem::file_size(file.path) - 56 - 100;
    {
        std::fstream stream(file.path, std::ios::binary | std::ios::in | std::ios::out);
        ASSERT_TRUE(stream.good());
        stream.seekp(static_cast<std::streamoff>(damaged));
        stream.put('y');
    }
    const pid_t child = ::fork();
    ASSERT_GE(child, 0);
    if (child == 0) {
        const struct rlimit limit = {96 * 1024 * 1024, 96 * 1024 * 1024};
        if (::setrlimit(RLIMIT_AS, &limit) != 0)
            ::_exit(2);
        graph_lite_graph* raw = nullptr;
        uint64_t offset = 0;
        const auto result = graph_lite_load(file.path.c_str(), &raw, &offset);
        ::_exit(result == GRAPH_LITE_ERR_CORRUPT && raw == nullptr && offset == damaged ? 0 : 1);
    }
    int status = 0;
    ASSERT_EQ(::waitpid(child, &status, 0), child);
    ASSERT_TRUE(WIFEXITED(status));
    EXPECT_EQ(WEXITSTATUS(status), 0);
}
#endif

#ifdef GRAPH_LITE_FAILURE_INJECTION
std::string injection_preload() {
    std::string preload = GRAPH_LITE_FAILURE_INJECTION;
#if defined(GRAPH_LITE_TEST_ASAN)
    Dl_info info{};
    if (::dladdr(::dlsym(RTLD_DEFAULT, "__asan_init"), &info) == 0)
        ::_exit(126);
    preload = std::string(info.dli_fname) + ":" + preload;
#endif
    return preload;
}

TEST(GraphLitePersistence, StagingSwapNeverDeletesExistingFile) {
    TempFile file("target");
    const std::string victim = file.directory + "/victim";
    ASSERT_TRUE(std::filesystem::create_directory(victim));
    const std::vector<unsigned char> original = {'s', 'a', 'f', 'e'};
    write_file(victim + "/snapshot", original);
    const pid_t child = ::fork();
    ASSERT_GE(child, 0);
    if (child == 0) {
        ::setenv("GRAPH_LITE_TEST_FAILURE", "swap_staging", 1);
        ::setenv("GRAPH_LITE_TEST_VICTIM", victim.c_str(), 1);
        ::setenv("LD_PRELOAD", injection_preload().c_str(), 1);
        ::setenv("GRAPH_LITE_TEST_CHILD_PATH", file.path.c_str(), 1);
        ::execl("/proc/self/exe", "graph_lite_persistence_test",
                "--gtest_filter=GraphLitePersistence.InjectedSaveChild", nullptr);
        ::_exit(127);
    }
    int status = 0;
    ASSERT_EQ(::waitpid(child, &status, 0), child);
    ASSERT_TRUE(WIFEXITED(status));
    EXPECT_EQ(WEXITSTATUS(status), 0);
    EXPECT_EQ(read_file(victim + "/snapshot"), original);
}

TEST(GraphLitePersistence, InterruptedCreationDoesNotCreateDestination) {
    TempFile file("unused");
    const pid_t child = ::fork();
    ASSERT_GE(child, 0);
    if (child == 0) {
        const std::string path = file.directory + "/snapshot.bin";
        ::setenv("GRAPH_LITE_TEST_FAILURE", "interrupt_creation", 1);
        ::setenv("LD_PRELOAD", injection_preload().c_str(), 1);
        ::setenv("GRAPH_LITE_TEST_CHILD_PATH", path.c_str(), 1);
        ::execl("/proc/self/exe", "graph_lite_persistence_test",
                "--gtest_filter=GraphLitePersistence.InjectedSaveChild", nullptr);
        ::_exit(127);
    }
    int status = 0;
    ASSERT_EQ(::waitpid(child, &status, 0), child);
    ASSERT_TRUE(WIFEXITED(status));
    ASSERT_EQ(WEXITSTATUS(status), 42);
    const std::string path = file.directory + "/snapshot.bin";
    EXPECT_FALSE(std::filesystem::exists(path));
    GraphPtr graph = populated();
    EXPECT_EQ(graph_lite_save(graph.get(), path.c_str(), nullptr), GRAPH_LITE_OK);
}

TEST(GraphLitePersistence, InterruptedCreationDoesNotCreateCaseFoldedDestination) {
    TempFile file("unused");
    const pid_t child = ::fork();
    ASSERT_GE(child, 0);
    if (child == 0) {
        const std::string path = file.directory + "/snapshot.bin";
        ::setenv("GRAPH_LITE_TEST_FAILURE", "interrupt_creation", 1);
        ::setenv("LD_PRELOAD", injection_preload().c_str(), 1);
        ::setenv("GRAPH_LITE_TEST_CHILD_PATH", path.c_str(), 1);
        ::execl("/proc/self/exe", "graph_lite_persistence_test",
                "--gtest_filter=GraphLitePersistence.InjectedSaveChild", nullptr);
        ::_exit(127);
    }
    int status = 0;
    ASSERT_EQ(::waitpid(child, &status, 0), child);
    ASSERT_TRUE(WIFEXITED(status));
    ASSERT_EQ(WEXITSTATUS(status), 42);
    const std::string collision = file.directory + "/.graph-lite-" + std::to_string(child) + "-0";
    ASSERT_TRUE(std::filesystem::is_directory(collision));
    GraphPtr graph = populated();
    EXPECT_EQ(graph_lite_save(graph.get(), collision.c_str(), nullptr), GRAPH_LITE_ERR_IO);
    EXPECT_EQ(
        graph_lite_save(graph.get(),
                        (file.directory + "/.GRAPH-LITE-" + std::to_string(child) + "-0").c_str(),
                        nullptr),
        GRAPH_LITE_ERR_IO);
}

TEST(GraphLitePersistence, SaveUsesPinnedDirectoryAfterParentIsMoved) {
    TempFile file("snapshot.bin");
    const std::string parent = file.directory + "/parent";
    const std::string moved = file.directory + "/moved";
    ASSERT_TRUE(std::filesystem::create_directory(parent));
    const std::string path = parent + "/snapshot.bin";
    GraphPtr graph = populated();
    ASSERT_EQ(graph_lite_save(graph.get(), path.c_str(), nullptr), GRAPH_LITE_OK);
    const auto old_bytes = read_file(path);
    const pid_t child = ::fork();
    ASSERT_GE(child, 0);
    if (child == 0) {
        ::setenv("GRAPH_LITE_TEST_FAILURE", "move_parent", 1);
        ::setenv("GRAPH_LITE_TEST_PARENT", parent.c_str(), 1);
        ::setenv("GRAPH_LITE_TEST_MOVED", moved.c_str(), 1);
        std::string preload = GRAPH_LITE_FAILURE_INJECTION;
#if defined(GRAPH_LITE_TEST_ASAN)
        Dl_info info{};
        if (::dladdr(::dlsym(RTLD_DEFAULT, "__asan_init"), &info) == 0)
            ::_exit(126);
        preload = std::string(info.dli_fname) + ":" + preload;
#endif
        ::setenv("LD_PRELOAD", preload.c_str(), 1);
        ::setenv("GRAPH_LITE_TEST_CHILD_PATH", path.c_str(), 1);
        ::execl("/proc/self/exe", "graph_lite_persistence_test",
                "--gtest_filter=GraphLitePersistence.InjectedSaveChild", nullptr);
        ::_exit(127);
    }
    int status = 0;
    ASSERT_EQ(::waitpid(child, &status, 0), child);
    ASSERT_TRUE(WIFEXITED(status));
    EXPECT_EQ(WEXITSTATUS(status), 0);
    EXPECT_FALSE(std::filesystem::exists(path));
    EXPECT_NE(read_file(moved + "/snapshot.bin"), old_bytes);
}

TEST(GraphLitePersistence, ReplacementDoesNotExpandAclPermissions) {
    TempFile file("acl.bin");
    GraphPtr graph = populated();
    ASSERT_EQ(graph_lite_save(graph.get(), file.path.c_str(), nullptr), GRAPH_LITE_OK);
    // Linux POSIX ACL xattr: owner rw, named user rw, group rw, mask none, other none.
    unsigned char acl[] = {
        2, 0,   0,   0,   1,   0,   6,  0, 255, 255, 255, 255, 2,   0,   6,
        0, 254, 255, 255, 255, 4,   0,  6, 0,   255, 255, 255, 255, 16,  0,
        0, 0,   255, 255, 255, 255, 32, 0, 0,   0,   255, 255, 255, 255,
    };
    for (int owner : {0, 4, 6}) {
        for (int mask : {0, 4, 6}) {
            for (int other : {0, 4}) {
                SCOPED_TRACE(static_cast<int>(owner) * 100 + static_cast<int>(mask) * 10 + other);
                acl[6] = static_cast<unsigned char>(owner);
                acl[30] = static_cast<unsigned char>(mask);
                acl[38] = static_cast<unsigned char>(other);
                ASSERT_EQ(
                    ::setxattr(file.path.c_str(), "system.posix_acl_access", acl, sizeof(acl), 0),
                    0);

                struct stat before {};

                ASSERT_EQ(::stat(file.path.c_str(), &before), 0);
                const auto status = graph_lite_save(graph.get(), file.path.c_str(), nullptr);
                if ((before.st_mode & 0077) != 0) {
                    EXPECT_EQ(status, GRAPH_LITE_ERR_IO);
                    continue;
                }
                ASSERT_EQ(status, GRAPH_LITE_OK);

                struct stat after {};

                ASSERT_EQ(::stat(file.path.c_str(), &after), 0);
                EXPECT_EQ(after.st_uid, before.st_uid);
                EXPECT_EQ(after.st_mode & 0777, before.st_mode & 0600);
                unsigned char result[128]{};
                const ssize_t size = ::getxattr(file.path.c_str(), "system.posix_acl_access",
                                                result, sizeof(result));
                if (size >= 0) {
                    ASSERT_GE(size, 4);
                    for (ssize_t i = 4; i + 8 <= size; i += 8) {
                        const unsigned tag =
                            result[i] | (static_cast<unsigned>(result[i + 1]) << 8);
                        if (tag == 16 || tag == 32) {
                            EXPECT_EQ(result[i + 2] | result[i + 3], 0);
                        }
                    }
                } else {
                    EXPECT_EQ(errno, ENODATA);
                }
            }
        }
    }
}

TEST(GraphLitePersistence, SaveFailureStagesPreserveCompleteSnapshots) {
    TempFile file("failure.bin");
    TempFile expected_file("expected.bin");
    GraphPtr old_graph = populated();
    GraphPtr new_graph = make_graph();
    add_node(new_graph.get(), 99);
    ASSERT_EQ(graph_lite_save(old_graph.get(), file.path.c_str(), nullptr), GRAPH_LITE_OK);
    ASSERT_EQ(graph_lite_save(new_graph.get(), expected_file.path.c_str(), nullptr), GRAPH_LITE_OK);
    const auto old_bytes = read_file(file.path);
    const auto new_bytes = read_file(expected_file.path);
    for (const char* stage : {"different_owner", "write", "short_write", "file_sync", "rename",
                              "directory_open", "directory_sync"}) {
        SCOPED_TRACE(stage);
        write_file(file.path, old_bytes);
        const pid_t child = ::fork();
        ASSERT_GE(child, 0);
        if (child == 0) {
            ::setenv("GRAPH_LITE_TEST_FAILURE", stage, 1);
            std::string preload = GRAPH_LITE_FAILURE_INJECTION;
#if defined(GRAPH_LITE_TEST_ASAN)
            Dl_info info{};
            if (::dladdr(::dlsym(RTLD_DEFAULT, "__asan_init"), &info) == 0)
                ::_exit(126);
            preload = std::string(info.dli_fname) + ":" + preload;
#endif
            ::setenv("LD_PRELOAD", preload.c_str(), 1);
            ::setenv("GRAPH_LITE_TEST_CHILD_PATH", file.path.c_str(), 1);
            ::execl("/proc/self/exe", "graph_lite_persistence_test",
                    "--gtest_filter=GraphLitePersistence.InjectedSaveChild", nullptr);
            ::_exit(127);
        }
        int status = 0;
        ASSERT_EQ(::waitpid(child, &status, 0), child);
        ASSERT_TRUE(WIFEXITED(status));
        ASSERT_EQ(WEXITSTATUS(status), 0);
        const bool renamed = std::string(stage) == "directory_sync";
        EXPECT_EQ(read_file(file.path), renamed ? new_bytes : old_bytes);
        graph_lite_graph* raw = nullptr;
        ASSERT_EQ(graph_lite_load(file.path.c_str(), &raw, nullptr), GRAPH_LITE_OK);
        GraphPtr loaded(raw);
    }
}

TEST(GraphLitePersistence, InjectedSaveChild) {
    const char* path = std::getenv("GRAPH_LITE_TEST_CHILD_PATH");
    if (!path)
        return;
    GraphPtr graph = make_graph();
    add_node(graph.get(), 99);
    const bool moved = std::string(std::getenv("GRAPH_LITE_TEST_FAILURE")) == "move_parent";
    EXPECT_EQ(graph_lite_save(graph.get(), path, nullptr),
              moved ? GRAPH_LITE_OK : GRAPH_LITE_ERR_IO);
}
#endif
