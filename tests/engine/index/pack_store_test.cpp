// Packs (engine/cache/pack_store): the content-addressed chunk store that makes
// a checkpoint write only what changed. Pure units over a temp directory.
#include "../core/temp_dir.hpp"
#include "engine/cache/byte_codec.hpp"
#include "engine/cache/location.hpp"
#include "engine/cache/pack_store.hpp"

#include <gtest/gtest.h>

#include <chrono>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

namespace ulsp::test {
namespace {

namespace fs = std::filesystem;

std::string read_all(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    std::ostringstream out;
    out << in.rdbuf();
    return out.str();
}

void write_all(const fs::path& p, const std::string& s) {
    std::ofstream(p, std::ios::binary | std::ios::trunc) << s;
}

/// What write_checkpoint does around a PackWriter: index.ulix names the packs.
void publish(const fs::path& dir, const cache::PackIndex& packs) {
    cache::UlixWriter w;
    w.add(cache::packs_section, cache::encode_pack_index(packs));
    cache::write_atomic(dir / cache::index_file, w.bytes());
}

std::vector<std::string> chunk_strings(const cache::CheckpointFile& f, std::uint32_t id) {
    std::vector<std::string> out;
    for (const auto c : f.chunks(id, "test")) {
        out.emplace_back(c);
    }
    return out;
}

std::size_t packs_on_disk(const fs::path& dir) {
    std::size_t n = 0;
    for (const auto& e : fs::directory_iterator(dir)) {
        n += e.path().filename().string().starts_with("pack-") ? 1U : 0U;
    }
    return n;
}

const std::string big_a(5000, 'a');
const std::string big_b(5000, 'b');
const std::string big_c(5000, 'c');

TEST(EnginePackStore, RoundTripsWholeAndChunkedSectionsZeroCopy) {
    const TempDir dir;
    cache::PackWriter w(dir.path(), 1, {});
    w.add(20, "whole section");
    const std::vector<std::string_view> chunks{big_a, big_b, "tail"};
    w.add_chunks(21, chunks);
    const auto packs = w.finish({});
    EXPECT_GT(w.written(), big_a.size() + big_b.size());
    publish(dir.path(), packs);

    const auto f = cache::CheckpointFile::open(dir.path());
    f->verify_packs();
    EXPECT_EQ(f->section(20), std::optional<std::string_view>("whole section"));
    EXPECT_EQ(chunk_strings(*f, 21), (std::vector<std::string>{big_a, big_b, "tail"}));
    EXPECT_FALSE(f->section(22).has_value());
    EXPECT_THROW(static_cast<void>(f->section(21)), cache::CacheRejected); // chunked
    for (const auto c : f->chunks(21, "test")) {
        EXPECT_EQ(reinterpret_cast<std::uintptr_t>(c.data()) % 8, 0U); // aligned, mapped
    }
}

TEST(EnginePackStore, ASecondCheckpointWritesOnlyTheChunksNoPackHolds) {
    const TempDir dir;
    cache::PackWriter first(dir.path(), 1, {});
    const std::vector<std::string_view> before{big_a, big_b, big_c};
    first.add_chunks(21, before);
    first.add(22, big_a); // the same bytes twice are stored once
    const auto packs = first.finish({});
    EXPECT_LT(first.written(), 3 * big_a.size() + 100);

    cache::PackWriter second(dir.path(), 2, packs);
    const std::string changed(5000, 'x');
    const std::vector<std::string_view> after{big_a, changed, big_c, "appended"};
    second.add_chunks(21, after);
    second.keep(22);
    const auto next = second.finish({});
    EXPECT_LT(second.written(), changed.size() + 100); // the new chunk and the tail only
    ASSERT_EQ(next.packs.size(), 2U);
    EXPECT_EQ(next.packs[0].file, "pack-1.ulp");
    EXPECT_EQ(next.packs[1].file, "pack-2.ulp");
    publish(dir.path(), next);
    const auto f = cache::CheckpointFile::open(dir.path());
    f->verify_packs();
    EXPECT_EQ(chunk_strings(*f, 21), (std::vector<std::string>{big_a, changed, big_c, "appended"}));
    EXPECT_EQ(f->section(22), std::optional<std::string_view>(big_a));
}

TEST(EnginePackStore, NothingNewWritesNoPack) {
    const TempDir dir;
    cache::PackWriter first(dir.path(), 1, {});
    first.add(20, big_a);
    const auto packs = first.finish({});
    cache::PackWriter second(dir.path(), 2, packs);
    second.add(20, big_a);
    const auto next = second.finish(
        [](std::string_view step) { FAIL() << "no pack to write, yet step " << step; });
    EXPECT_EQ(second.written(), 0U);
    EXPECT_EQ(next, packs);
    EXPECT_EQ(packs_on_disk(dir.path()), 1U);
}

TEST(EnginePackStore, MostlyDeadPacksAreCompactedIntoOne) {
    const TempDir dir;
    cache::PackWriter first(dir.path(), 1, {});
    const std::vector<std::string_view> all{big_a, big_b, big_c};
    first.add_chunks(21, all);
    const auto packs = first.finish({});

    cache::PackWriter second(dir.path(), 2, packs);
    second.add(21, big_a); // b and c die: two thirds of pack-1
    const auto next = second.finish({});
    ASSERT_EQ(next.packs.size(), 1U);
    EXPECT_EQ(next.packs[0].file, "pack-2.ulp");
    publish(dir.path(), next);
    fs::remove(dir.path() / "pack-1.ulp"); // what the checkpoint's cleanup does
    const auto f = cache::CheckpointFile::open(dir.path());
    f->verify_packs();
    EXPECT_EQ(f->section(21), std::optional<std::string_view>(big_a));
}

// Nothing has no length: what was put in after it begins at the same byte of the pack.
TEST(EnginePackStore, CompactionKeepsAnEmptySectionAndTheOneBehindIt) {
    const TempDir dir;
    cache::PackWriter first(dir.path(), 1, {});
    first.add(20, "");
    first.add(21, big_a);
    first.add(22, big_b + big_c);
    const auto packs = first.finish({});

    cache::PackWriter second(dir.path(), 2, packs);
    second.add(20, "");
    second.add(21, big_a);
    const auto next = second.finish({});
    ASSERT_EQ(next.packs.size(), 1U);
    EXPECT_EQ(next.packs[0].file, "pack-2.ulp");
    publish(dir.path(), next);
    const auto f = cache::CheckpointFile::open(dir.path());
    f->verify_packs();
    EXPECT_EQ(f->section(20), std::optional<std::string_view>(""));
    EXPECT_EQ(f->section(21), std::optional<std::string_view>(big_a));
}

TEST(EnginePackStore, KeepCarriesASectionAndRefusesOneThatWasNeverStored) {
    const TempDir dir;
    cache::PackWriter first(dir.path(), 1, {});
    first.add(20, big_a);
    const auto packs = first.finish({});
    cache::PackWriter second(dir.path(), 2, packs);
    EXPECT_TRUE(second.had(20));
    EXPECT_FALSE(second.had(23));
    EXPECT_THROW(second.keep(23), core::InvariantError);
    fs::remove(dir.path() / "pack-1.ulp");
    cache::PackWriter third(dir.path(), 3, packs); // its pack is gone: nothing reusable
    EXPECT_THROW(third.keep(20), core::IoError);
}

// The numbers start over in a cache that was deleted, so another process's pack can have the name
// of one of ours, and be as long.
TEST(EnginePackStore, APackThatAnotherOneReplacedIsNotReused) {
    const TempDir dir;
    cache::PackWriter first(dir.path(), 1, {});
    first.add(20, big_a);
    const auto packs = first.finish({});
    const fs::path pack = dir.path() / "pack-1.ulp";
    std::string other = read_all(pack);
    other.back() = 'b';
    write_all(dir.path() / "other", other);
    // Its writer had an index to make first: Windows counts file times in ticks of up to 16 ms.
    fs::last_write_time(dir.path() / "other", fs::last_write_time(pack) + std::chrono::seconds(1));
    fs::rename(dir.path() / "other", pack);

    auto left = packs;
    cache::forget_lost(dir.path(), left);
    EXPECT_TRUE(left.sections.empty());
    cache::PackWriter second(dir.path(), 2, packs);
    EXPECT_THROW(second.keep(20), core::IoError);
    second.add(20, big_a);
    publish(dir.path(), second.finish({}));
    const auto f = cache::CheckpointFile::open(dir.path());
    f->verify_packs();
    EXPECT_EQ(f->section(20), std::optional<std::string_view>(big_a));
}

TEST(EnginePackStore, ACrashBeforeThePackIsPublishedLeavesNoPackBehind) {
    const TempDir dir;
    {
        cache::PackWriter w(dir.path(), 1, {});
        w.add(20, big_a);
        EXPECT_THROW(static_cast<void>(w.finish([](std::string_view step) {
                         if (step == "pack") {
                             throw std::runtime_error("crash");
                         }
                     })),
                     std::runtime_error);
    }
    EXPECT_EQ(packs_on_disk(dir.path()), 0U);
    EXPECT_FALSE(fs::exists(dir.path() / "pack-1.ulp.tmp")); // the temp file went too
}

TEST(EnginePackStore, RejectsEveryKindOfDamage) {
    const TempDir dir;
    cache::PackWriter w(dir.path(), 1, {});
    w.add(20, big_a);
    const auto packs = w.finish({});
    publish(dir.path(), packs);
    const fs::path pack = dir.path() / "pack-1.ulp";
    const std::string good = read_all(pack);

    std::string flipped = good;
    flipped[flipped.size() - 10] ^= 1;
    write_all(pack, flipped);
    const auto f = cache::CheckpointFile::open(dir.path());
    EXPECT_THROW(f->verify_packs(), cache::CacheRejected);

    write_all(pack, good + "tail");
    EXPECT_THROW(static_cast<void>(cache::CheckpointFile::open(dir.path())), cache::CacheRejected);
    fs::remove(pack);
    EXPECT_THROW(static_cast<void>(cache::CheckpointFile::open(dir.path())), cache::CacheRejected);

    auto outside = packs;
    outside.sections[0].chunks[0].length = good.size(); // past the end of its pack
    EXPECT_THROW(static_cast<void>(cache::decode_pack_index(cache::encode_pack_index(outside))),
                 cache::CacheRejected);
    auto escaping = packs;
    escaping.packs[0].file = "../pack-1.ulp";
    EXPECT_THROW(static_cast<void>(cache::decode_pack_index(cache::encode_pack_index(escaping))),
                 cache::CacheRejected);
}

TEST(EnginePackStore, AnUncommittedAtomicWriterLeavesTheOldFile) {
    const TempDir dir;
    const fs::path p = dir.path() / "f";
    write_all(p, "old");
    {
        cache::AtomicWriter w(p);
        w.write("new bytes");
        EXPECT_EQ(w.size(), 9U);
    }
    EXPECT_EQ(read_all(p), "old");
    EXPECT_FALSE(fs::exists(dir.path() / "f.tmp"));
    cache::AtomicWriter w(p);
    w.write("new");
    w.commit();
    EXPECT_EQ(read_all(p), "new");
}

} // namespace
} // namespace ulsp::test
