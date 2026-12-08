#include "engine/update/archive.hpp"
#include "release_builder.hpp"

#include <gtest/gtest.h>

namespace {

using ulsp::core::ErrorCode;
using ulsp::test::gzip_stored;
using ulsp::test::tar_of;
using ulsp::update::gunzip;
using ulsp::update::tar_member;

constexpr std::size_t kMax = std::size_t{1} << 24U;

TEST(EngineUpdateArchive, GunzipRoundTripsSmallAndMultiBlockData) {
    for (const std::size_t size : {std::size_t{0}, std::size_t{1}, std::size_t{70000}}) {
        std::string data(size, 'x');
        for (std::size_t i = 0; i < size; ++i) {
            data[i] = static_cast<char>(i * 31U);
        }
        const auto out = gunzip(gzip_stored(data), kMax);
        ASSERT_TRUE(out) << size;
        EXPECT_EQ(out.value(), data);
    }
}

TEST(EngineUpdateArchive, GunzipRefusesCorruptionAndOversize) {
    std::string gz = gzip_stored("hello world");
    gz[gz.size() - 5] ^= 1; // CRC
    const auto corrupt = gunzip(gz, kMax);
    ASSERT_FALSE(corrupt);
    EXPECT_EQ(corrupt.error().code(), ErrorCode::integrity);
    EXPECT_FALSE(gunzip("short", kMax));
    EXPECT_FALSE(gunzip(gzip_stored(std::string(100, 'a')), 99));
}

TEST(EngineUpdateArchive, ExtractsTheExactMember) {
    const std::string tar = tar_of({{"ulsp-linux-x64/LICENSE", "license"},
                                    {"ulsp-linux-x64/bin/ulsp", std::string(1000, 'B')},
                                    {"ulsp-linux-x64/bin/ulsp.debug", "nope"}});
    const auto binary = tar_member(tar, "ulsp-linux-x64/bin/ulsp");
    ASSERT_TRUE(binary);
    EXPECT_EQ(binary.value(), std::string(1000, 'B'));
}

TEST(EngineUpdateArchive, ToleratesALeadingDotSlash) {
    const std::string tar = tar_of({{"./ulsp-linux-x64/bin/ulsp", "B"}});
    EXPECT_EQ(tar_member(tar, "ulsp-linux-x64/bin/ulsp").value(), "B");
}

TEST(EngineUpdateArchive, HonoursAPaxPathRecord) {
    // bsdtar on macOS writes pax headers; the 'x' record's path wins.
    const std::string record = "35 path=ulsp-darwin-arm64/bin/ulsp\n";
    std::string tar = tar_of({{"PaxHeader/ulsp", record}}, 'x');
    tar.resize(tar.size() - 1024); // drop the end marker; the member follows
    tar += tar_of({{"truncated-name", "MACHO"}});
    EXPECT_EQ(tar_member(tar, "ulsp-darwin-arm64/bin/ulsp").value(), "MACHO");
}

TEST(EngineUpdateArchive, RefusesMissingDuplicatedOrNonRegularMembers) {
    EXPECT_FALSE(tar_member(tar_of({{"x/bin/other", "1"}}), "x/bin/ulsp"));
    EXPECT_FALSE(tar_member(tar_of({{"x/bin/ulsp", "1"}, {"x/bin/ulsp", "2"}}), "x/bin/ulsp"));
    EXPECT_FALSE(tar_member(tar_of({{"x/bin/ulsp", ""}}, '2'), "x/bin/ulsp")); // symlink
}

TEST(EngineUpdateArchive, RefusesAnEntryRunningPastTheEnd) {
    std::string tar = tar_of({{"x/bin/ulsp", std::string(2000, 'a')}});
    tar.resize(1024);
    const auto result = tar_member(tar, "x/bin/ulsp");
    ASSERT_FALSE(result);
    EXPECT_EQ(result.error().code(), ErrorCode::integrity);
}

} // namespace
