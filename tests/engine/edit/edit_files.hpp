// What the edit suites read back from a directory.
#ifndef ULSP_TESTS_ENGINE_EDIT_EDIT_FILES_HPP
#define ULSP_TESTS_ENGINE_EDIT_EDIT_FILES_HPP

#include "../core/temp_dir.hpp"

#include <cstddef>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

namespace ulsp::test {

inline std::string slurp(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
}

inline std::ptrdiff_t entries(const TempDir& dir) {
    return std::distance(std::filesystem::directory_iterator(dir.path()),
                         std::filesystem::directory_iterator());
}

} // namespace ulsp::test

#endif // ULSP_TESTS_ENGINE_EDIT_EDIT_FILES_HPP
