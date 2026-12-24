// The container of a checkpoint's index: sections, each with its checksum.
#include "../core/temp_dir.hpp"
#include "engine/cache/ulix.hpp"

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>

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

fs::path two_sections(const TempDir& dir) {
    cache::UlixWriter w;
    w.add(1, "alpha");
    w.add(7, std::string(1000, 'z'));
    const fs::path p = dir.path() / "x.ulix";
    cache::write_atomic(p, w.bytes());
    return p;
}

TEST(UlixContainer, RoundTripsSectionsAligned) {
    const TempDir dir;
    const auto file = cache::UlixFile::open(two_sections(dir));
    EXPECT_EQ(file.section(1), std::optional<std::string_view>("alpha"));
    EXPECT_EQ(file.section(7).value_or("").size(), 1000U);
    EXPECT_FALSE(file.section(2).has_value());
    EXPECT_THROW(static_cast<void>(file.require(2, "TWO")), cache::CacheRejected);
    EXPECT_EQ(file.size() % 8, 0U);
}

TEST(UlixContainer, RejectsEveryKindOfDamage) {
    const TempDir dir;
    const fs::path p = two_sections(dir);
    const std::string good = read_all(p);
    const auto expect_rejected = [&](const std::string& bytes, std::string_view why) {
        write_all(p, bytes);
        try {
            static_cast<void>(cache::UlixFile::open(p));
            ADD_FAILURE() << "accepted: " << why;
        } catch (const cache::CacheRejected& e) {
            EXPECT_NE(std::string(e.what()).find(why), std::string::npos) << e.what();
        }
    };
    expect_rejected(good.substr(0, 40), "shorter than the header");
    expect_rejected(good.substr(0, good.size() - 8), "truncated");
    expect_rejected(good + "tail", "appended");
    std::string magic = good;
    magic[0] = 'X';
    expect_rejected(magic, "bad magic");
    std::string payload = good;
    payload[payload.size() - 3] ^= 1;
    expect_rejected(payload, "checksum mismatch");
    std::string header = good;
    header[12] ^= 1; // section count
    expect_rejected(header, "header checksum");
}

// Sections begin at every eighth byte. What is between two of them has no checksum, nor has
// what the header keeps free.
TEST(UlixContainer, ADamagedByteIsSeenOrIsOneNobodyReads) {
    const TempDir dir;
    const fs::path p = dir.path() / "x.ulix";
    cache::UlixWriter w;
    w.add(1, "alpha");
    w.add(7, "a name, a path");
    const std::string good = w.bytes();
    std::size_t unread = 0;
    for (std::size_t i = 0; i < good.size(); ++i) {
        SCOPED_TRACE(i);
        std::string bytes = good;
        bytes[i] = static_cast<char>(bytes[i] ^ 0x5a);
        write_all(p, bytes);
        try {
            const auto file = cache::UlixFile::open(p);
            ++unread;
            EXPECT_EQ(good[i], '\0');
            EXPECT_EQ(file.section(1), std::optional<std::string_view>("alpha"));
            EXPECT_EQ(file.section(7), std::optional<std::string_view>("a name, a path"));
        } catch (const cache::CacheRejected&) {
            continue; // seen
        }
    }
    EXPECT_EQ(unread, 24U + 3 + 2) << "the header's reserved bytes, and after each section";
}

} // namespace
} // namespace ulsp::test
