// A cache file whose bytes the disk does not give back: a bad sector, a file server that lost it.
// The files of a cache are mapped, and a page of a mapping that cannot be read is no error of a
// call but a SIGBUS. Every process that opened that cache ended so, the next one too: nothing got
// as far as to throw it away. Linux: elsewhere no page can be asked for before it is read.
#include "core/meddle_with_read.hpp"
#include "engine/cache/checkpoint.hpp"
#include "engine/cache/mapped_search.hpp"
#include "engine/core/hash.hpp"
#include "engine/core/mapped_file.hpp"
#include "index_fixture.hpp"

#include <gtest/gtest.h>
#include <sys/mman.h>
#include <unistd.h>

#include <cerrno>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <string>

namespace ulsp::test {
namespace {

using indexer::LoadReport;

/// No file below 64 KiB is mapped, and `index.ulix`, the smallest, has some 80 bytes for each.
constexpr int files = 1200;

/// Whether this kernel can be asked for a page before it is read (5.14).
bool pages_can_be_asked_for() {
    constexpr int populate_read = 22; // MADV_POPULATE_READ, which older C libraries do not name
    const auto page = static_cast<std::size_t>(::sysconf(_SC_PAGESIZE));
    void* const own = ::mmap(nullptr, page, PROT_READ, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    EXPECT_NE(own, MAP_FAILED);
    const bool unknown = ::madvise(own, page, populate_read) != 0 && errno == EINVAL;
    ::munmap(own, page);
    return !unknown;
}

/// Takes the pages of `lost` but for the first `kept` bytes away as soon as this process has it
/// mapped, and before it is read.
class LostPages {
public:
    explicit LostPages(const fs::path& lost, std::uintmax_t kept = 0) {
        lost_ = lost;
        kept_ = kept;
        core::meddle_with_read = &take;
    }

    ~LostPages() { core::meddle_with_read = nullptr; }

    LostPages(const LostPages&) = delete;
    LostPages& operator=(const LostPages&) = delete;

    static bool taken() {
        const std::scoped_lock lock(mutex_);
        return lost_.empty();
    }

private:
    static void take() {
        const std::scoped_lock lock(mutex_); // files of the workspace are read on several threads
        if (lost_.empty()) {
            return;
        }
        std::ifstream maps("/proc/self/maps");
        for (std::string line; std::getline(maps, line);) {
            if (line.ends_with(lost_.string())) {
                fs::resize_file(lost_, kept_);
                lost_.clear();
                return;
            }
        }
    }

    static inline std::mutex mutex_;
    static inline fs::path lost_;
    static inline std::uintmax_t kept_ = 0;
};

class UnreadableSearchTest : public IndexFixture {
protected:
    UnreadableSearchTest() {
        for (int i = 0; i < files; ++i) {
            std::string text;
            for (int k = 0; k < 3; ++k) {
                const auto name = core::hash64(std::to_string(i) + "." + std::to_string(k));
                text += "export function fn" + std::to_string(name) + "(): void {}\n";
            }
            spit(repo() / ("many/m" + std::to_string(i) + ".ts"), text);
        }
    }

    /// The largest file of the cache whose name starts so.
    fs::path part(const std::string& name) const {
        fs::path largest;
        for (const auto& entry : fs::directory_iterator(cache())) {
            if (entry.path().filename().string().starts_with(name) &&
                (largest.empty() || entry.file_size() > fs::file_size(largest))) {
                largest = entry.path();
            }
        }
        return largest;
    }
};

class UnreadableCacheTest : public UnreadableSearchTest,
                            public testing::WithParamInterface<const char*> {};

TEST_P(UnreadableCacheTest, IsThrownAwayAndBuiltAnew) {
    if (!pages_can_be_asked_for()) {
        GTEST_SKIP() << "before Linux 5.14 a lost page is a signal: no MADV_POPULATE_READ";
    }
    std::string before;
    {
        auto index = open();
        before = symbols(*index->settle().snapshot);
        ASSERT_TRUE(index->checkpoint().has_value());
    }
    const fs::path lost = part(GetParam());
    ASSERT_FALSE(lost.empty());
    ASSERT_GE(fs::file_size(lost), core::MappedFile::mmap_threshold) << "it is not mapped";
    {
        const LostPages pages(lost);
        auto index = open();
        index->load_answers();
        const auto report = index->settle();
        EXPECT_TRUE(LostPages::taken());
        EXPECT_EQ(index->load_report().source, LoadReport::Source::none);
        EXPECT_NE(index->load_report().discarded.find("cannot be read back"), std::string::npos)
            << index->load_report().discarded;
        EXPECT_EQ(symbols(*report.snapshot), before);
        EXPECT_TRUE(index->checkpoint().has_value());
    }
    auto again = open();
    again->load_answers();
    EXPECT_EQ(again->load_report().source, LoadReport::Source::own);
    EXPECT_EQ(again->load_report().discarded, "");
    EXPECT_EQ(symbols(*again->snapshot()), before);
}

// The search a process has just written it maps, to go on with. The header of the pack can be read.
TEST_F(UnreadableSearchTest, IsNotGoneOnWith) {
    if (!pages_can_be_asked_for()) {
        GTEST_SKIP() << "before Linux 5.14 a lost page is a signal: no MADV_POPULATE_READ";
    }
    open()->settle(); // checkpoints as it closes
    const auto fingerprint = cache::CheckpointReader(cache()).fingerprint();
    EXPECT_FALSE(cache::map_search(cache(), fingerprint).bytes.empty());
    const fs::path pack = part("pack");
    ASSERT_GE(fs::file_size(pack), core::MappedFile::mmap_threshold) << "it is not mapped";
    const LostPages pages(pack, static_cast<std::uintmax_t>(::sysconf(_SC_PAGESIZE)));
    EXPECT_TRUE(cache::map_search(cache(), fingerprint).bytes.empty());
    EXPECT_TRUE(LostPages::taken());
}

INSTANTIATE_TEST_SUITE_P(Files, UnreadableCacheTest, testing::Values("index", "facts", "pack"),
                         [](const auto& file) { return std::string(file.param); });

} // namespace
} // namespace ulsp::test
