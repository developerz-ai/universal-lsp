// The marker directory where it is made at its final name and opened afterwards.
// Linux, and any system with O_PATH, has none of this to check: there the
// directory gets its name once it is ready (marker_directory_test).
#if !defined(_WIN32)
#include <fcntl.h>
#endif

#if !defined(_WIN32) && !defined(O_PATH)
#include "../core/temp_dir.hpp"
#include "cache/marker_files.hpp"
#include "engine/cache/marker.hpp"

#include <gtest/gtest.h>
#include <sys/stat.h>
#include <unistd.h>

#include <filesystem>

namespace ulsp::test {
namespace {

namespace fs = std::filesystem;

TEST(EngineMarker, MendsTheDirectoryItMadeAndNotOneSwappedInForIt) {
    const TempDir checkout;
    const auto directory = checkout.path() / ".ulsp";
    const auto aside = checkout.path() / "aside";
    int swaps = 0;
    const cache::detail::MarkerHooks hooks{
        .next_temp_name = {},
        .staged = {},
        .preparing_directory =
            [&] {
                ++swaps;
                fs::rename(directory, aside);
                fs::create_directory(directory);
                fs::permissions(directory, fs::perms::owner_read);
            },
    };
    const auto previous = ::umask(0177);
    EXPECT_NO_THROW(cache::detail::write_marker_files(checkout.path(), "{}\n", hooks));
    ::umask(previous);
    EXPECT_EQ(swaps, 1);
    EXPECT_EQ(fs::status(directory).permissions() & fs::perms::all, fs::perms::owner_read);
    EXPECT_EQ(fs::status(aside).permissions() & fs::perms::all, fs::perms::owner_all);
    EXPECT_TRUE(fs::is_regular_file(aside / "index.json"));
    fs::permissions(directory, fs::perms::owner_all);
    EXPECT_TRUE(fs::is_empty(directory));
}

// Nothing but its name leads to it, and a name may have come to mean another.
TEST(EngineMarker, RefusesADirectoryTheUmaskClosedToItsOwner) {
    if (::geteuid() == 0) {
        GTEST_SKIP() << "root can open the closed directory";
    }
    const TempDir checkout;
    const auto directory = checkout.path() / ".ulsp";
    const auto previous = ::umask(0777);
    EXPECT_THROW(cache::write_marker(checkout.path(), {}), core::IoError);
    ::umask(previous);
    EXPECT_EQ(fs::status(directory).permissions() & fs::perms::all, fs::perms::none);
    fs::permissions(directory, fs::perms::owner_all);
}

} // namespace
} // namespace ulsp::test
#endif
