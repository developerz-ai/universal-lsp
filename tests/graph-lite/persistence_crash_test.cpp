// Crash consistency: a save killed at ANY filesystem step leaves the
// destination holding the old snapshot or the new one, complete and loadable
// — never a third thing. The child process saves through the
// failure-injection shim armed to SIGKILL itself before its Nth filesystem
// call; the sweep raises N until a save runs to the end.
#include "graph-lite.h"

#include "model_test_support.h"

#include <dlfcn.h>
#include <gtest/gtest.h>
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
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

extern "C" void graph_lite_test_kill_at_step(long target);
extern "C" void graph_lite_test_fail_at_step(long target);
extern "C" const char* graph_lite_test_faulted_call();

namespace {
struct TempDirectory {
    TempDirectory() {
        std::string pattern = (std::filesystem::temp_directory_path() / "gl_crash_XXXXXX").string();
        if (!::mkdtemp(pattern.data()))
            throw std::runtime_error("cannot create temp directory");
        path = pattern;
    }

    ~TempDirectory() { std::filesystem::remove_all(path); }

    TempDirectory(const TempDirectory&) = delete;
    TempDirectory& operator=(const TempDirectory&) = delete;

    std::string path;
};

std::vector<unsigned char> read_file(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

GraphPtr old_graph() {
    GraphPtr g = make_graph();
    const auto a = add_node(g.get(), 1);
    add_edge(g.get(), a, a, 2);
    return g;
}

// Differs from old_graph() in every section, so old and new are told apart.
GraphPtr new_graph() {
    GraphPtr g = make_graph();
    Ids nodes;
    for (int i = 0; i < 50; ++i)
        nodes.push_back(add_node(g.get(), static_cast<graph_lite_tag>(i % 4)));
    for (size_t i = 0; i + 1 < nodes.size(); ++i)
        add_edge(g.get(), nodes[i], nodes[i + 1], 9);
    EXPECT_EQ(graph_lite_set_string(g.get(), GRAPH_LITE_NODE, nodes[0], "k", "new"), GRAPH_LITE_OK);
    return g;
}

std::string preload() {
    std::string value = GRAPH_LITE_FAILURE_INJECTION;
#if defined(GRAPH_LITE_TEST_ASAN)
    Dl_info info{};
    if (::dladdr(::dlsym(RTLD_DEFAULT, "__asan_init"), &info) == 0)
        ::_exit(126);
    value = std::string(info.dli_fname) + ":" + value;
#endif
    return value;
}

// Runs one child save killed at `step`. True if the kill fired.
bool killed_save(const std::string& path, long step) {
    const pid_t child = ::fork();
    if (child < 0)
        throw std::runtime_error("fork failed");
    if (child == 0) {
        ::setenv("LD_PRELOAD", preload().c_str(), 1);
        ::setenv("GRAPH_LITE_TEST_CRASH_PATH", path.c_str(), 1);
        ::setenv("GRAPH_LITE_TEST_CRASH_STEP", std::to_string(step).c_str(), 1);
        ::execl("/proc/self/exe", "graph_lite_persistence_crash_test",
                "--gtest_filter=GraphLitePersistenceCrash.KilledSaveChild", nullptr);
        ::_exit(127);
    }
    int status = 0;
    if (::waitpid(child, &status, 0) != child)
        throw std::runtime_error("waitpid failed");
    if (WIFSIGNALED(status) && WTERMSIG(status) == SIGKILL)
        return true;
    EXPECT_TRUE(WIFEXITED(status) && WEXITSTATUS(status) == 0) << "step " << step;
    return false;
}
} // namespace

TEST(GraphLitePersistenceCrash, KilledAtEveryStepLeavesOldOrNew) {
    TempDirectory directory;
    const std::string path = directory.path + "/snapshot.bin";
    const std::string expected = directory.path + "/expected.bin";
    ASSERT_EQ(graph_lite_save(new_graph().get(), expected.c_str(), nullptr), GRAPH_LITE_OK);
    const auto new_bytes = read_file(expected);
    GraphPtr old = old_graph();
    ASSERT_EQ(graph_lite_save(old.get(), path.c_str(), nullptr), GRAPH_LITE_OK);
    const auto old_bytes = read_file(path);

    int saw_old = 0;
    int saw_new = 0;
    long step = 1;
    for (; step < 1000; ++step) {
        SCOPED_TRACE(step);
        // Every iteration starts from the old snapshot and an otherwise clean
        // directory: a killed save leaves its staging directory behind.
        for (const auto& entry : std::filesystem::directory_iterator(directory.path))
            if (entry.path() != expected)
                std::filesystem::remove_all(entry.path());
        ASSERT_EQ(graph_lite_save(old.get(), path.c_str(), nullptr), GRAPH_LITE_OK);
        const bool killed = killed_save(path, step);
        const auto bytes = read_file(path);
        ASSERT_TRUE(bytes == old_bytes || bytes == new_bytes) << "a torn or third state";
        if (!killed) { // the save ran past its last filesystem call: it must have published
            EXPECT_EQ(bytes, new_bytes) << "an uninterrupted save left the old state";
        } else {
            (bytes == old_bytes ? saw_old : saw_new) += 1; // kills only: where each landed
        }
        graph_lite_graph* raw = nullptr;
        ASSERT_EQ(graph_lite_load(path.c_str(), &raw, nullptr), GRAPH_LITE_OK);
        graph_lite_graph_destroy(raw);
        if (!killed)
            break; // the save ran past its last filesystem call
    }
    ASSERT_LT(step, 1000) << "the save never completed";
    // open, mkdirat, openat, write, fsync, close, rename, unlinkat, directory
    // fsync: a sweep shorter than this is not interposing.
    EXPECT_GE(step, 10) << "the shim saw too few filesystem calls";
    std::printf("crash sweep: %ld kill points\n", step - 1);
    EXPECT_GT(saw_old, 0) << "no kill landed before publication";
    EXPECT_GT(saw_new, 0) << "no kill landed after publication";
}

TEST(GraphLitePersistenceCrash, KilledSaveChild) {
    const char* path = std::getenv("GRAPH_LITE_TEST_CRASH_PATH");
    const char* step = std::getenv("GRAPH_LITE_TEST_CRASH_STEP");
    if (!path || !step)
        GTEST_SKIP() << "runs only as the crash sweep's child";
    GraphPtr graph = new_graph();
    graph_lite_test_kill_at_step(std::atol(step));
    const graph_lite_status status = graph_lite_save(graph.get(), path, nullptr);
    graph_lite_test_kill_at_step(0);
    EXPECT_EQ(status, GRAPH_LITE_OK);
}

namespace {
std::vector<std::string> names_in(const std::string& directory) {
    std::vector<std::string> names;
    for (const auto& entry : std::filesystem::directory_iterator(directory))
        names.push_back(entry.path().filename().string());
    std::sort(names.begin(), names.end());
    return names;
}
} // namespace

// The other way a step can go: it fails and the process lives on. Whatever the
// step, nothing the save opened outlives it, and exactly three kinds of failure
// do not leave the destination as it was with the error reported:
//   - the directory sync, the last step: reported, but the new file is there;
//   - a refused cleanup, or closing a directory: the save stands;
//   - the first destination lookup, which only guards against a name collision
//     the second one, made with the staged file in hand, would refuse.
TEST(GraphLitePersistenceCrash, FailedAtEveryStepLeavesNothingBehind) {
    TempDirectory expected_directory;
    const std::string expected = expected_directory.path + "/expected.bin";
    const GraphPtr fresh = new_graph();
    ASSERT_EQ(graph_lite_save(fresh.get(), expected.c_str(), nullptr), GRAPH_LITE_OK);
    const auto new_bytes = read_file(expected);
    const GraphPtr old = old_graph();
    for (const bool replace : {false, true}) {
        bool finished = false;
        std::map<std::string, int> hits;
        for (long step = 1; step < 1000 && !finished; ++step) {
            TempDirectory directory;
            const std::string path = directory.path + "/snapshot.bin";
            std::vector<unsigned char> old_bytes; // absent reads as empty
            if (replace) {
                ASSERT_EQ(graph_lite_save(old.get(), path.c_str(), nullptr), GRAPH_LITE_OK);
                old_bytes = read_file(path);
            }
            const size_t descriptors = names_in("/proc/self/fd").size();
            graph_lite_test_fail_at_step(step);
            const graph_lite_status status = graph_lite_save(fresh.get(), path.c_str(), nullptr);
            const char* hit = graph_lite_test_faulted_call();
            graph_lite_test_fail_at_step(0);
            const std::string call = hit == nullptr ? "" : hit;
            const int nth = ++hits[call];
            SCOPED_TRACE((replace ? "replace, step " : "create, step ") + std::to_string(step) +
                         " " + call);
            finished = hit == nullptr;
            ASSERT_FALSE(finished && step == 1) << "the shim saw no filesystem call";

            const bool stands = finished || call == "unlinkat" || call == "close" ||
                                (call == "fstatat" && nth == 1);
            const bool published = stands || call == "fsync_directory";
            EXPECT_EQ(status, stands ? GRAPH_LITE_OK : GRAPH_LITE_ERR_IO);
            EXPECT_EQ(read_file(path), published ? new_bytes : old_bytes);
            EXPECT_EQ(names_in("/proc/self/fd").size(), descriptors) << "a leaked descriptor";

            std::vector<std::string> left = names_in(directory.path);
            if (call == "unlinkat") { // the staging directory, emptied, beside the new file
                ASSERT_EQ(left.size(), 2U);
                EXPECT_EQ(left[0].size(), 8U);
                EXPECT_EQ(left[0][0], 'G');
                EXPECT_TRUE(std::filesystem::is_empty(directory.path + "/" + left[0]));
                left.erase(left.begin());
            }
            EXPECT_EQ(left, published || replace ? std::vector<std::string>{"snapshot.bin"}
                                                 : std::vector<std::string>{});
        }
        EXPECT_TRUE(finished);
        // One of each, or the sweep above never tested what it claims to.
        for (const char* call : {"mkdirat", "openat", "write", "fsync_file", "close_file",
                                 "fsync_directory", "unlinkat", "close"})
            EXPECT_GE(hits[call], 1) << call;
        EXPECT_EQ(hits["fstatat"], 2);
        // Publication: a plain rename over the old file, renameat2 onto a free name.
        EXPECT_EQ(hits[replace ? "renameat" : "syscall"], 1);
    }
}
