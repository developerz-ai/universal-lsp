// The files the edit suites write, save over, and read back.
#ifndef ULSP_TESTS_ENGINE_EDIT_EDIT_FILES_HPP
#define ULSP_TESTS_ENGINE_EDIT_EDIT_FILES_HPP

#include "../core/temp_dir.hpp"
#include "engine/core/path_encoding.hpp"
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

/// What stopped an edit, whether everything could go back or not; null: nothing did.
inline const edit::ReplaceOutcome::Problem* stopped_by(const edit::ReplaceOutcome& out) {
    if (out.failed) {
        return &*out.failed;
    }
    return out.blocked.empty() ? nullptr : &out.blocked.front();
}

/// The file that `problem` says a copy is kept in; empty: it says so of none.
inline std::filesystem::path kept_copy(const std::string& problem) {
    const std::string named = "a copy is kept in ";
    const auto at = problem.find(named);
    return at == std::string::npos ? std::filesystem::path{}
                                   : core::path_from_utf8(problem.substr(at + named.size()));
}

/// Saves as most editors do: a new file renamed over the old one.
inline void save_by_rename(const std::filesystem::path& file, const std::string& text) {
    const std::filesystem::path fresh = file.string() + ".editor";
    std::ofstream(fresh, std::ios::binary) << text;
    std::filesystem::rename(fresh, file);
}

/// The directory `file` is staged in; empty: it is in none.
inline std::filesystem::path staged_beside(const std::filesystem::path& file) {
    for (const auto& entry : std::filesystem::directory_iterator(file.parent_path())) {
        if (entry.path().filename().string().starts_with(".ulsp-tmp-") &&
            std::filesystem::exists(entry.path() / file.filename())) {
            return entry.path();
        }
    }
    return {};
}

} // namespace ulsp::test

#endif // ULSP_TESTS_ENGINE_EDIT_EDIT_FILES_HPP
