// A per-test scratch directory, removed on destruction. Fake the outside, run
// the inside for real: these suites touch a real filesystem, each in its own dir.
#ifndef ULSP_TESTS_ENGINE_CORE_TEMP_DIR_HPP
#define ULSP_TESTS_ENGINE_CORE_TEMP_DIR_HPP

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <random>
#include <string>
#include <system_error>

namespace ulsp::test {

class TempDir {
public:
    TempDir() {
        const auto* info = testing::UnitTest::GetInstance()->current_test_info();
        // Random suffix: the dev and asan suites may run the same test at once.
        path_ =
            std::filesystem::temp_directory_path() / ("ulsp_test_" + std::string(info->name()) +
                                                      "_" + std::to_string(std::random_device{}()));
        std::filesystem::create_directories(path_);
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
    std::filesystem::path path_;
};

} // namespace ulsp::test

#endif // ULSP_TESTS_ENGINE_CORE_TEMP_DIR_HPP
