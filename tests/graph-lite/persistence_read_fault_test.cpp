// Loads of a file the system will not give back whole: a read it refuses, a page
// of the mapping it cannot supply, a file cut short by somebody else before the
// load asked for the part. None is a verdict on the file, and none may end the
// process. Linked with the failure-injection shim, like persistence_crash_test.cpp.
#include "graph-lite.h"

#include "model_test_support.h"

#include <gtest/gtest.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cstdlib>
#include <filesystem>
#include <stdexcept>
#include <string>
#include <utility>

extern "C" void graph_lite_test_fail_at_step(long target);
extern "C" void graph_lite_test_interrupt_at_step(long target);
extern "C" void graph_lite_test_fault_at_step(long target);
extern "C" bool graph_lite_test_meddle(const char* name, long nth, void (*act)());
extern "C" const char* graph_lite_test_faulted_call();

namespace {

struct TempDirectory {
    TempDirectory() {
        std::string pattern = (std::filesystem::temp_directory_path() / "gl_reads_XXXXXX").string();
        if (!::mkdtemp(pattern.data()))
            throw std::runtime_error("cannot create temp directory");
        path = pattern;
    }

    ~TempDirectory() { std::filesystem::remove_all(path); }

    TempDirectory(const TempDirectory&) = delete;
    TempDirectory& operator=(const TempDirectory&) = delete;

    std::string path;
};

GraphPtr small_graph() {
    GraphPtr g = make_graph();
    const auto a = add_node(g.get(), 1);
    add_edge(g.get(), a, a, 2);
    return g;
}

// A load that cannot read the file says so. It used to take a refused read of
// the first bytes for a file that has none, and call it CORRUPT: an embedder
// that rebuilds what is corrupt then throws a good file away.
TEST(GraphLitePersistenceReads, ARefusedReadIsNoVerdictOnTheFile) {
    TempDirectory directory;
    const std::string path = directory.path + "/snapshot.bin";
    ASSERT_EQ(graph_lite_save(small_graph().get(), path.c_str(), nullptr), GRAPH_LITE_OK);
    const auto load = [&path] {
        graph_lite_graph* raw = nullptr;
        const graph_lite_status status = graph_lite_load(path.c_str(), &raw, nullptr);
        EXPECT_EQ(raw != nullptr, status == GRAPH_LITE_OK);
        graph_lite_graph_destroy(raw);
        return status;
    };
    // Mapped (one read, the header) and, once anyone may write it, copied (two).
    for (const auto extra : {std::filesystem::perms::none, std::filesystem::perms::group_write}) {
        std::filesystem::permissions(path, extra, std::filesystem::perm_options::add);
        int reads = 0;
        int pages = 0;
        bool finished = false;
        for (long step = 1; step < 100 && !finished; ++step) {
            graph_lite_test_fail_at_step(step);
            const graph_lite_status status = load();
            const char* hit = graph_lite_test_faulted_call();
            graph_lite_test_fail_at_step(0);
            finished = hit == nullptr;
            if (!finished && std::string(hit) == "madvise_populate") {
                ++pages;
                EXPECT_EQ(status, GRAPH_LITE_OK) << "a kernel without the call says EINVAL, or so";
                graph_lite_test_fault_at_step(step);
                EXPECT_EQ(load(), GRAPH_LITE_ERR_IO) << "pages " << pages;
                graph_lite_test_interrupt_at_step(step);
                EXPECT_EQ(load(), GRAPH_LITE_OK) << "pages " << pages << ", interrupted";
                graph_lite_test_fail_at_step(0);
            }
            if (finished || std::string(hit) != "pread")
                continue;
            ++reads;
            EXPECT_EQ(status, GRAPH_LITE_ERR_IO) << "read " << reads;
            graph_lite_test_interrupt_at_step(step);
            EXPECT_EQ(load(), GRAPH_LITE_OK) << "read " << reads << ", interrupted";
            graph_lite_test_fail_at_step(0);
        }
        EXPECT_TRUE(finished);
        EXPECT_EQ(reads, extra == std::filesystem::perms::none ? 1 : 2);
        EXPECT_GT(pages, 0);
    }
}

// Loads `path` in a child, which a fault on a lost page would kill: the status,
// or 128 plus the signal. `meddle` runs in it before the `nth` call of `call`;
// false in *ran when the load made fewer. A child that a signal ended counts as
// meddled with: its crash must not pass for the end of the calls.
int load_in_child(const std::string& path, const char* call, long nth, void (*meddle)(),
                  bool* ran) {
    constexpr int kNeverRan = 64;
    const pid_t child = ::fork();
    if (child < 0)
        throw std::runtime_error("fork failed");
    if (child == 0) {
        (void)graph_lite_test_meddle(call, nth, meddle);
        graph_lite_graph* raw = nullptr;
        const int status = graph_lite_load(path.c_str(), &raw, nullptr);
        const bool happened = graph_lite_test_meddle(call, 0, nullptr);
        ::_exit(status | (happened ? 0 : kNeverRan));
    }
    int status = 0;
    if (::waitpid(child, &status, 0) != child)
        throw std::runtime_error("waitpid failed");
    if (WIFSIGNALED(status)) {
        *ran = true;
        return 128 + WTERMSIG(status);
    }
    *ran = (WEXITSTATUS(status) & kNeverRan) == 0;
    return WEXITSTATUS(status) & ~kNeverRan;
}

std::string cut_path;
size_t cut_length = 0;

void cut_short() {
    if (::truncate(cut_path.c_str(), static_cast<off_t>(cut_length)) != 0)
        ::_exit(127);
}

// A file somebody cuts short while it is mapped, or a disk that cannot give a
// page of it back, is a refused read like any other. It used to be a SIGBUS in
// whoever called load.
TEST(GraphLitePersistenceReads, AFileCutShortUnderALoadIsARefusedRead) {
    TempDirectory directory;
    const std::string path = directory.path + "/snapshot.bin";
    const GraphPtr graph = small_graph();
    const std::string text(3 << 20, 't'); // several of the parts a load asks for at a time
    ASSERT_EQ(graph_lite_set_string(graph.get(), GRAPH_LITE_NODE, 1, "text", text.c_str()),
              GRAPH_LITE_OK);
    cut_path = path;
    const auto page = static_cast<size_t>(::sysconf(_SC_PAGESIZE));
    const auto after = [&](const char* call, long nth, size_t length) {
        EXPECT_EQ(graph_lite_save(graph.get(), path.c_str(), nullptr), GRAPH_LITE_OK);
        cut_length = length;
        bool ran = false;
        const int status = load_in_child(path, call, nth, cut_short, &ran);
        return std::pair{status, ran};
    };
    ASSERT_EQ(graph_lite_save(graph.get(), path.c_str(), nullptr), GRAPH_LITE_OK);
    const size_t whole = std::filesystem::file_size(path);
    // Right after it was mapped, at any length that loses a page.
    for (const size_t length : {size_t{0}, page, 2 * page, whole / 2, whole - page}) {
        SCOPED_TRACE(length);
        EXPECT_EQ(after("close_file", 1, length), (std::pair{int{GRAPH_LITE_ERR_IO}, true}));
    }
    // With a part of them checked.
    long nth = 2;
    for (;; ++nth) {
        SCOPED_TRACE(nth);
        const auto [status, ran] = after("madvise_populate", nth, whole - page);
        if (!ran)
            break;
        EXPECT_EQ(status, GRAPH_LITE_ERR_IO);
    }
    EXPECT_GE(nth, 4) << "a file of megabytes is asked for in parts";
}

} // namespace
