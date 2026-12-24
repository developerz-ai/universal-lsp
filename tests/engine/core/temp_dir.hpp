// A per-test scratch directory, removed on destruction. Fake the outside, run
// the inside for real: these suites touch a real filesystem, each in its own dir.
#ifndef ULSP_TESTS_ENGINE_CORE_TEMP_DIR_HPP
#define ULSP_TESTS_ENGINE_CORE_TEMP_DIR_HPP

#include "engine/core/error.hpp"
#include "engine/core/private_dir.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <random>
#include <string>
#include <system_error>
#include <utility>

namespace ulsp::test {

class TempDir {
public:
    TempDir() : TempDir(std::filesystem::temp_directory_path()) {}

    explicit TempDir(const std::filesystem::path& parent) {
        const auto* info = testing::UnitTest::GetInstance()->current_test_info();
        // Random suffix: the dev and asan suites may run the same test at once.
        // `create_directory` claims the name — it reports false for one that
        // already exists — so two runs never share (and delete) a directory.
        // A parameterized test is named `Name/param`: one path component, please.
        std::string name = info->name();
        std::replace(name.begin(), name.end(), '/', '_');
        std::random_device random;
        for (int attempt = 0; attempt < 100; ++attempt) {
            auto candidate = parent / ("ulsp_test_" + name + "_" + std::to_string(random()));
            if (claim(candidate)) {
                path_ = std::move(candidate);
                return;
            }
        }
        throw core::IoError("test::TempDir", "100 random scratch directory names were all taken",
                            "clear stale ulsp_test_* directories from the temp directory");
    }

    ~TempDir() {
        std::error_code ec;
        std::filesystem::remove_all(path_, ec);
    }

    TempDir(const TempDir&) = delete;
    TempDir& operator=(const TempDir&) = delete;
    TempDir(TempDir&&) = delete;
    TempDir& operator=(TempDir&&) = delete;

    std::filesystem::path write(const std::string& name, const std::string& contents) const {
        const auto file = path_ / name;
        std::ofstream(file, std::ios::binary) << contents;
        return file;
    }

    const std::filesystem::path& path() const { return path_; }

private:
    /// Makes `dir`, which only this user may read or write; false when it is there. On Windows
    /// it would inherit the list of the temporary directory: on some machines every user may
    /// write there, and ulsp edits no file of which that is true.
    static bool claim(const std::filesystem::path& dir) {
#if defined(_WIN32)
        return !std::filesystem::exists(dir) && !core::create_private_directories(dir);
#else
        if (!std::filesystem::create_directory(dir)) {
            return false;
        }
        std::filesystem::permissions(dir, std::filesystem::perms::owner_all);
        return true;
#endif
    }

    std::filesystem::path path_;
};

} // namespace ulsp::test

#endif // ULSP_TESTS_ENGINE_CORE_TEMP_DIR_HPP
