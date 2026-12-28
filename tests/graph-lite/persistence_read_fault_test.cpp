// Loads of a file the system will not give back whole: a read it refuses, a page
// of the mapping it cannot supply, a file cut short by somebody else before the
// load asked for the part. None is a verdict on the file, and none may end the
// process. Linked with the failure-injection shim, like persistence_crash_test.cpp.
#include "graph-lite.h"

#include "model_test_support.h"
#include "persistence_image.h"

#include <gtest/gtest.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cerrno>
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
extern "C" long graph_lite_test_count(const char* name);
extern "C" void graph_lite_test_refuse_stats(int error);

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
// meddled with: its crash must not pass for the end of the calls. No status is
// returned for a load that gives a graph and a refusal, or neither.
int load_in_child(const std::string& path, const char* call, long nth, void (*meddle)(),
                  bool* ran) {
    constexpr int kNeverRan = 64;
    constexpr int kWrongGraph = 32;
    const pid_t child = ::fork();
    if (child < 0)
        throw std::runtime_error("fork failed");
    if (child == 0) {
        (void)graph_lite_test_meddle(call, nth, meddle);
        graph_lite_graph* raw = nullptr;
        const int status = graph_lite_load(path.c_str(), &raw, nullptr);
        const bool happened = graph_lite_test_meddle(call, 0, nullptr);
        const bool right = (raw != nullptr) == (status == GRAPH_LITE_OK);
        ::_exit(status | (happened ? 0 : kNeverRan) | (right ? 0 : kWrongGraph));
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

size_t page_size() {
    return static_cast<size_t>(::sysconf(_SC_PAGESIZE));
}

// Whether this kernel can be asked for a page before it is read (Linux 5.14).
bool pages_can_be_asked_for() {
    constexpr int kPopulateRead = 22; // MADV_POPULATE_READ, which older C libraries do not name
    void* const own = ::mmap(nullptr, page_size(), PROT_READ, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (own == MAP_FAILED)
        throw std::runtime_error("cannot map a page");
    const bool unknown = ::madvise(own, page_size(), kPopulateRead) != 0 && errno == EINVAL;
    ::munmap(own, page_size());
    return !unknown;
}

// A file that takes several of the parts a load asks for at a time, saved anew
// for every load that cuts it short.
class CutFile {
public:
    CutFile() : path_(directory_.path + "/snapshot.bin"), graph_(small_graph()) {
        const std::string text(3 << 20, 't');
        EXPECT_EQ(graph_lite_set_string(graph_.get(), GRAPH_LITE_NODE, 1, "text", text.c_str()),
                  GRAPH_LITE_OK);
        save();
        whole_ = std::filesystem::file_size(path_);
    }

    [[nodiscard]] size_t whole() const { return whole_; }

    // The status of a load that finds the file cut to `length` at its `nth` call
    // of `call`, and whether it made that many.
    std::pair<int, bool> cut_at(const char* call, long nth, size_t length,
                                std::filesystem::perms extra = std::filesystem::perms::none) {
        save();
        std::filesystem::permissions(path_, extra, std::filesystem::perm_options::add);
        cut_path = path_;
        cut_length = length;
        bool ran = false;
        const int status = load_in_child(path_, call, nth, cut_short, &ran);
        return {status, ran};
    }

private:
    // Without the file of the cut before: a save replaces none that others may write.
    void save() {
        std::filesystem::remove(path_);
        EXPECT_EQ(graph_lite_save(graph_.get(), path_.c_str(), nullptr), GRAPH_LITE_OK);
    }

    TempDirectory directory_;
    std::string path_;
    GraphPtr graph_;
    size_t whole_ = 0;
};

constexpr std::pair kRefused{int{GRAPH_LITE_ERR_IO}, true};

// A file somebody cuts short while it is mapped, or a disk that cannot give a
// page of it back, is a refused read like any other. It used to be a SIGBUS in
// whoever called load.
TEST(GraphLitePersistenceReads, AFileCutShortUnderALoadIsARefusedRead) {
    if (!pages_can_be_asked_for())
        GTEST_SKIP() << "before Linux 5.14 a lost page is a signal: no MADV_POPULATE_READ";
    CutFile file;
    const size_t page = page_size();
    // Before a page of it was read, at any length that loses one.
    for (const size_t length :
         {size_t{0}, page, page + 1, 2 * page, file.whole() / 2, file.whole() - page}) {
        SCOPED_TRACE(length);
        EXPECT_EQ(file.cut_at("madvise_populate", 1, length), kRefused);
    }
    // With a part of them checked.
    long nth = 2;
    for (;; ++nth) {
        SCOPED_TRACE(nth);
        const auto [status, ran] = file.cut_at("madvise_populate", nth, file.whole() - page);
        if (!ran)
            break;
        EXPECT_EQ(status, GRAPH_LITE_ERR_IO);
    }
    EXPECT_GE(nth, 4) << "a file of megabytes is asked for in parts";
}

// What a cut leaves of the last page is still there, with zeros behind it: no
// page is refused, and the bytes are not the file's. Nor is it a verdict that
// what was checked before the cut was right.
TEST(GraphLitePersistenceReads, AFileCutInsideItsLastPageIsARefusedReadToo) {
    CutFile file;
    const size_t last_page = (file.whole() - 1) / page_size() * page_size();
    ASSERT_LT(last_page + 1, file.whole());
    for (const size_t length : {file.whole() - 1, last_page + 1}) {
        long nth = 1;
        for (;; ++nth) {
            SCOPED_TRACE(std::to_string(length) + " bytes left at call " + std::to_string(nth));
            const auto [status, ran] = file.cut_at("madvise_populate", nth, length);
            if (!ran)
                break;
            EXPECT_EQ(status, GRAPH_LITE_ERR_IO);
        }
        EXPECT_GE(nth, 4);
    }
}

// Cut before the header is read, which is before anything is mapped or copied.
TEST(GraphLitePersistenceReads, AFileCutShortBeforeItsHeaderIsReadIsARefusedRead) {
    CutFile file;
    for (const auto extra : {std::filesystem::perms::none, std::filesystem::perms::group_write})
        for (const size_t length : {size_t{0}, size_t{1}, size_t{63}}) {
            SCOPED_TRACE(length);
            EXPECT_EQ(file.cut_at("pread", 1, length, extra), kRefused);
        }
}

// Cut when all was checked and the graph is there: it is taken back.
TEST(GraphLitePersistenceReads, AFileCutShortAfterItsLastCheckIsARefusedReadToo) {
    CutFile file;
    for (const size_t length : {file.whole() - 1, size_t{0}}) {
        SCOPED_TRACE(length);
        EXPECT_EQ(file.cut_at("fstat", 2, length), kRefused);
    }
}

// A size that cannot be told may be a smaller one.
TEST(GraphLitePersistenceReads, AFileWhoseSizeIsNotToldAgainIsARefusedRead) {
    TempDirectory directory;
    const std::string path = directory.path + "/snapshot.bin";
    ASSERT_EQ(graph_lite_save(small_graph().get(), path.c_str(), nullptr), GRAPH_LITE_OK);
    bool ran = false;
    EXPECT_EQ(load_in_child(
                  path, "fstat", 2, [] { graph_lite_test_refuse_stats(EIO); }, &ran),
              GRAPH_LITE_ERR_IO);
    EXPECT_TRUE(ran);
}

// A file others may write is copied, and the copy is whole: a cut after that
// takes nothing from the graph.
TEST(GraphLitePersistenceReads, AFileCutShortAfterItWasCopiedLoads) {
    CutFile file;
    EXPECT_EQ(file.cut_at("madvise_populate", 1, 0, std::filesystem::perms::group_write),
              (std::pair{int{GRAPH_LITE_OK}, true}));
}

// The system is asked for pages, and a file of a few megabytes can hold tens of
// thousands of sections, each with a gap before it.
TEST(GraphLitePersistenceReads, AGapBetweenSectionsIsNotACallOfItsOwn) {
    TempDirectory directory;
    const std::string path = directory.path + "/snapshot.bin";
    ASSERT_EQ(graph_lite_save(small_graph().get(), path.c_str(), nullptr), GRAPH_LITE_OK);
    v2::Image image = v2::parse(v2::read_file(path));
    constexpr size_t kSections = 40000;
    image.sections.insert(image.sections.end(), kSections,
                          v2::Section{4242, 0, 1, v2::Bytes(1, 0xAB)}); // optional, unknown
    const v2::Bytes bytes = v2::build(image);
    const std::string crafted = directory.path + "/crafted.bin";
    v2::write_file(crafted, bytes);
    graph_lite_graph* raw = nullptr;
    (void)graph_lite_test_count("madvise_populate");
    const graph_lite_status status = graph_lite_load(crafted.c_str(), &raw, nullptr);
    const long calls = graph_lite_test_count(nullptr);
    const GraphPtr graph(raw);
    EXPECT_EQ(status, GRAPH_LITE_OK);
    EXPECT_GT(calls, 0);
    EXPECT_LE(static_cast<size_t>(calls), bytes.size() / 4096) << "one for a page, at the most";
}

} // namespace
