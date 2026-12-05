#pragma once

#include <cerrno>
#include <cstdlib>
#include <filesystem>
#include <random>
#include <string>
#include <system_error>

namespace {
struct TempFile {
    explicit TempFile(const char* name) {
        const auto root = std::filesystem::temp_directory_path();
#ifdef _WIN32
        std::random_device random;
        for (unsigned attempt = 0; attempt < 128; ++attempt) {
            auto candidate = root / ("gl_persist_" + std::to_string(random()));
            std::error_code error;
            if (std::filesystem::create_directory(candidate, error)) {
                directory = candidate;
                break;
            }
            if (error && error != std::errc::file_exists)
                throw std::filesystem::filesystem_error("create test directory", candidate, error);
        }
        if (directory.empty())
            throw std::filesystem::filesystem_error("cannot create test directory", root,
                                                    std::make_error_code(std::errc::file_exists));
#else
        auto pattern = (root / "gl_persist_XXXXXX").string();
        if (!::mkdtemp(pattern.data()))
            throw std::system_error(errno, std::generic_category(), pattern);
        directory = pattern;
#endif
        path = (directory / name).string();
    }

    TempFile(const TempFile&) = delete;
    TempFile& operator=(const TempFile&) = delete;

    ~TempFile() {
        std::error_code ignored;
        std::filesystem::remove_all(directory, ignored);
    }

    std::filesystem::path directory;
    std::string path;
};
} // namespace
