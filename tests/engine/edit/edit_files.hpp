// The files the edit suites write, save over, and read back.
#ifndef ULSP_TESTS_ENGINE_EDIT_EDIT_FILES_HPP
#define ULSP_TESTS_ENGINE_EDIT_EDIT_FILES_HPP

#include "../core/temp_dir.hpp"
#include "engine/edit/text_edit.hpp"

#include <cstddef>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

namespace ulsp::test {

inline std::string slurp(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
}

inline std::ptrdiff_t entries(const TempDir& dir) {
    return std::distance(std::filesystem::directory_iterator(dir.path()),
                         std::filesystem::directory_iterator());
}

/// Three files holding "old" to be given "new".
inline std::vector<edit::Replacement> three_files(const TempDir& dir) {
    std::vector<edit::Replacement> files;
    for (const char* name : {"a.ts", "b.ts", "c.ts"}) {
        files.push_back({dir.write(name, "old"), "old", "new"});
    }
    return files;
}

/// Saves as most editors do: a new file renamed over the old one.
inline void save_by_rename(const std::filesystem::path& file, const std::string& text) {
    const std::filesystem::path fresh = file.string() + ".editor";
    std::ofstream(fresh, std::ios::binary) << text;
    std::filesystem::rename(fresh, file);
}

} // namespace ulsp::test

#endif // ULSP_TESTS_ENGINE_EDIT_EDIT_FILES_HPP
