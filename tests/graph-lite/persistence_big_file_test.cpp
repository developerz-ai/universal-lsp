// Files past v1's 256 MiB cap load, and a load costs resident memory only for
// what the graph keeps reading: the bytes are verified in place through the
// mapping, never copied into the heap, and sections the graph never reads
// again are released afterwards. Integration-labelled: it writes ~300 MiB.
#include "graph-lite.h"

#include "model_test_support.h"
#include "persistence_image.h"
#include "persistence_temp_file.h"
#include "sanitizers.h"

#include <gtest/gtest.h>
#include <unistd.h>

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>

namespace {
constexpr uint64_t kPadding = 300ULL * 1024 * 1024;

// Resident set of this process, from /proc/self/statm.
uint64_t resident_bytes() {
    std::ifstream statm("/proc/self/statm");
    uint64_t size = 0, resident = 0;
    statm >> size >> resident;
    return resident * static_cast<uint64_t>(::sysconf(_SC_PAGESIZE));
}

// Bytes the resident set grew by. A load may also shrink it (the sanitizer
// runtime returns freed builder buffers to the OS meanwhile): that is no growth,
// and an unsigned difference would read it as ~2^64.
uint64_t resident_growth(uint64_t before, uint64_t after) {
    return after > before ? after - before : 0;
}

v2::Bytes small_graph_image() {
    GraphPtr g = make_graph();
    const auto a = add_node(g.get(), 1), b = add_node(g.get(), 2);
    add_edge(g.get(), a, b, 3);
    EXPECT_EQ(graph_lite_set_string(g.get(), GRAPH_LITE_NODE, a, "k", "v"), GRAPH_LITE_OK);
    TempFile file("small.bin");
    EXPECT_EQ(graph_lite_save(g.get(), file.path.c_str(), nullptr), GRAPH_LITE_OK);
    return v2::read_file(file.path);
}
} // namespace

TEST(GraphLitePersistenceBigFile, AShrinkingResidentSetIsNoGrowth) {
    EXPECT_EQ(resident_growth(100, 40), 0u);
    EXPECT_EQ(resident_growth(40, 100), 60u);
}

TEST(GraphLitePersistenceBigFile, LoadsPastTheOldCapWithoutCopyingIntoMemory) {
    TempFile file("big.bin");
    const auto space = std::filesystem::space(file.directory);
    if (space.available < 3 * kPadding)
        GTEST_SKIP() << "needs " << 3 * kPadding << " bytes free in " << file.directory;
    const v2::Bytes small = small_graph_image();
    {
        // An optional section this reader does not know: verified, skipped.
        v2::Image image = v2::parse(small);
        image.sections.insert(image.sections.begin(),
                              v2::Section{9000, 0, 1, v2::Bytes(kPadding, 0x5A)});
        v2::write_file(file.path, v2::build(image));
    } // the 600 MiB of builder buffers are gone before anything is measured
    ASSERT_GT(std::filesystem::file_size(file.path), 256ULL * 1024 * 1024);

    const uint64_t before = resident_bytes();
    graph_lite_graph* raw = nullptr;
    uint64_t offset = 0;
    ASSERT_EQ(graph_lite_load(file.path.c_str(), &raw, &offset), GRAPH_LITE_OK);
    GraphPtr loaded(raw);
    const uint64_t growth = resident_growth(before, resident_bytes());
    EXPECT_EQ(offset, std::filesystem::file_size(file.path));
#if defined(GRAPH_LITE_TEST_TSAN) // its record of every byte that is read is resident: 600 MiB here
    (void)growth;
#else
    EXPECT_LT(growth, 16ULL * 1024 * 1024) << "resident growth " << growth << " bytes";
#endif

    TempFile again("again.bin");
    ASSERT_EQ(graph_lite_save(loaded.get(), again.path.c_str(), nullptr), GRAPH_LITE_OK);
    EXPECT_EQ(v2::read_file(again.path), small) << "the skipped section is not carried";
}
